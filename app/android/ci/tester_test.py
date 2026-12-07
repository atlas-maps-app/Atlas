#!/usr/bin/env python3
"""tester.py's tests, against a stand-in adb that records what it is asked (tester_fakeadb.py): the flow's parsing,
each line's adb calls, a wait that fails, a stop, a crash, the timings table and the harness's own failures.

  python3 -I app/android/ci/tester_test.py

Python 3's standard library only; no device.
"""

import importlib.util
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
os.environ["ATLAS_TESTER_SCALE"] = "0"
os.environ["ATLAS_TESTER_POLL"] = "0.01"
os.environ["ATLAS_TESTER_LOOK"] = "0.3"
_spec = importlib.util.spec_from_file_location("tester", HERE / "tester.py")
tester = importlib.util.module_from_spec(_spec)
sys.modules["tester"] = tester
_spec.loader.exec_module(tester)


def ui(*nodes, pkg="app.atlas"):
    """A uiautomator dump: (text, desc, bounds) per node, or (text, desc, bounds, {attribute: value}) where a node's
    class, focus or package differ from a plain view of Atlas's; pkg is the package of the window that holds them."""
    def one(i, n):
        t, d, b = n[:3]
        a = {"class": "android.view.View", "package": pkg, "focused": "false", **(n[3] if len(n) > 3 else {})}
        return (f'<node index="{i}" text="{t}" resource-id="" class="{a["class"]}" package="{a["package"]}" '
                f'content-desc="{d}" clickable="true" enabled="true" focused="{a["focused"]}" bounds="{b}" />')
    body = "".join(one(i, n) for i, n in enumerate(nodes))
    return ("<?xml version='1.0' encoding='UTF-8' standalone='yes' ?><hierarchy rotation=\"0\">"
            f'<node index="0" text="" class="android.widget.FrameLayout" package="{pkg}" content-desc="" '
            f'bounds="[0,0][1080,2400]">{body}</node></hierarchy>')


HOME = ui(("Search or ask", "", "[40,2100][1040,2220]"), ("", "Zoom in", "[960,1000][1040,1080]"),
          ("Café de Jaren", "", "[40,400][1040,520]"), ("Café Hoppe", "", "[40,560][1040,680]"))

# The home with the search's field open over it and focused, as a type needs it.
TYPING = ui(("Search or ask", "", "[40,2100][1040,2220]"), ("", "Zoom in", "[960,1000][1040,1080]"),
            ("Café de Jaren", "", "[40,400][1040,520]"), ("Café Hoppe", "", "[40,560][1040,680]"),
            ("", "Search", "[40,200][1040,320]", {"class": "android.widget.EditText", "focused": "true"}))

GETEVENT = """add device 1: /dev/input/event1
  name:     "Power Button"
  events:
    KEY (0001): KEY_POWER
add device 2: /dev/input/event2
  name:     "virtio_input_multi_touch_0"
  events:
    KEY (0001): BTN_TOUCH
    ABS (0003): ABS_MT_SLOT           : value 0, min 0, max 9, fuzz 0, flat 0, resolution 0
                ABS_MT_POSITION_X     : value 0, min 0, max 32767, fuzz 0, flat 0, resolution 0
                ABS_MT_POSITION_Y     : value 0, min 0, max 32767, fuzz 0, flat 0, resolution 0
                ABS_MT_TRACKING_ID    : value 0, min 0, max 10, fuzz 0, flat 0, resolution 0
                ABS_MT_PRESSURE       : value 0, min 0, max 4095, fuzz 0, flat 0, resolution 0
  input props:
    INPUT_PROP_DIRECT
"""


class Parsing(unittest.TestCase):
    def one(self, line):
        steps = tester.parse(line)
        self.assertEqual(len(steps), 1)
        return steps[0].verb, steps[0].args

    def bad(self, text, words):
        with self.assertRaises(tester.FlowError) as e:
            tester.parse(text)
        self.assertIn(words, str(e.exception))
        return e.exception

    def test_each_line(self):
        cases = {
            "launch": ("launch", {}), "open": ("launch", {}), "close": ("close", {}), "fresh": ("fresh", {}),
            "background": ("background", {}), "back": ("back", {"times": 1}), "back 3": ("back", {"times": 3}),
            "grant location notifications": ("grant", {"what": ["location", "notifications"]}),
            "revoke microphone": ("revoke", {"what": ["microphone"]}),
            'tap "Search or ask"': ("tap", {"target": ("text", "Search or ask", 1)}),
            'tap "Café" 2': ("tap", {"target": ("text", "Café", 2)}),
            "tap 540 1200": ("tap", {"target": ("point", "540", "1200")}),
            "tap 50% 80%": ("tap", {"target": ("point", "50%", "80%")}),
            "longpress center": ("longpress", {"target": ("point", "50%", "50%"), "ms": 1000}),
            'longpress "Westerkerk" 2s': ("longpress", {"target": ("text", "Westerkerk", 1), "ms": 2000}),
            'type "cafe de jaren"': ("type", {"text": "cafe de jaren"}),
            "key enter": ("key", {"code": "KEYCODE_ENTER"}), "key KEYCODE_F1": ("key", {"code": "KEYCODE_F1"}),
            "swipe up": ("swipe", {"dir": "up", "ms": 300}),
            "swipe left from 90% 50% 800ms": ("swipe", {"dir": "left", "from": ("point", "90%", "50%"), "ms": 800}),
            "swipe 10% 50% 90% 50%": ("swipe", {"points": ["10%", "50%", "90%", "50%"], "ms": 300}),
            "zoom in": ("zoom", {"dir": "in"}), "zoom out at 30% 40%": ("zoom", {"dir": "out", "at": ("point", "30%", "40%")}),
            "turn -90": ("turn", {"degrees": -90.0}),
            "rotate landscape": ("rotate", {"rotation": 1}), "rotate portrait": ("rotate", {"rotation": 0}),
            "wait 5s": ("wait", {"seconds": 5.0}), "wait 500ms": ("wait", {"seconds": 0.5}),
            'wait "Café"': ("wait", {"text": "Café", "limit": 30.0}),
            'wait for "Café" up to 2m': ("wait", {"text": "Café", "limit": 120.0}),
            'wait gone "Loading" 45s': ("wait", {"gone": True, "text": "Loading", "limit": 45.0}),
            'expect "Nearest"': ("expect", {"text": "Nearest"}),
            'expect no "unreadable"': ("expect", {"gone": True, "text": "unreadable"}),
            "location amsterdam": ("location", {"lat": 52.37452, "lon": 4.88377, "name": "amsterdam"}),
            "location 52.3745, 4.8838": ("location", {"lat": 52.3745, "lon": 4.8838}),
            "location off": ("location", {"enabled": False}),
            "network off": ("network", {"mode": "off"}), "network slow": ("network", {"mode": "slow", "speed": "edge"}),
            "network slow gsm": ("network", {"mode": "slow", "speed": "gsm"}),
            "shot search-results": ("shot", {"name": "search-results"}),
            "settle 2s": ("settle", {"seconds": 2.0}),
            "TAP CENTER": ("tap", {"target": ("point", "50%", "50%")}),
        }
        for line, want in cases.items():
            with self.subTest(line=line):
                self.assertEqual(self.one(line), want)

    def test_flow_shape(self):
        steps = tester.parse('# a comment\n\nlaunch or stop\n  tap "A; B" ; back   # Back, twice\n'
                             'wait "What\u2019s here" 10s\ntap \u201cLater\u201d\n')
        self.assertEqual([(s.n, s.line, s.verb, s.stop) for s in steps],
                         [(1, 3, "launch", True), (2, 4, "tap", False), (3, 4, "back", False),
                          (4, 5, "wait", False), (5, 6, "tap", False)])
        self.assertEqual(steps[1].args["target"], ("text", "A; B", 1))
        self.assertEqual(steps[1].text, 'tap "A; B"')
        self.assertEqual(steps[4].args["target"], ("text", "Later", 1))

    def test_errors_name_the_line(self):
        self.assertEqual(self.bad("launch\n\nfly away\n", "no such line").line, 3)
        self.bad('tap "Search', "closing quote")
        self.bad('type "café"', "plain ASCII")
        self.bad("type cafe", "one text in quotes")
        self.bad('wait "x" soon', "the time limit")
        self.bad("tap", "needs a place")
        self.bad("tap 50%", "needs a place")
        self.bad("swipe sideways", "swipe takes")
        self.bad("grant camera", "grant knows")
        self.bad("network fast", "network takes")
        self.bad("network slow 5g", "network slow takes")
        self.bad("location 95 4", "location takes")
        self.bad("rotate upside", "rotate takes")
        self.bad("shot my shot", "shot takes")
        self.bad("launch now", "nothing more")
        self.bad("or stop", "after nothing")
        self.bad("# nothing but a comment\n", "no steps")
        # the job has 60 minutes for everything: no one line takes most of them
        self.bad('wait "x" 90m', "at most 10m")
        self.bad("wait 11m", "at most 10m")
        self.bad("settle 15m", "at most 1m")
        self.bad("longpress center 2m", "at most 1m")
        self.assertEqual(self.one('wait "x" 10m'), ("wait", {"text": "x", "limit": 600.0}))

    def test_example_flow_parses(self):
        steps = tester.parse((HERE / "tester-example.flow").read_text(encoding="utf-8"))
        verbs = {s.verb for s in steps}
        self.assertTrue({"location", "launch", "wait", "tap", "type", "longpress", "shot", "close"} <= verbs)
        # no Enter after the words (it opens the first row) and no counted backs (one too many leaves Atlas)
        self.assertFalse({"key", "back"} & verbs)
        self.assertTrue(steps[[s.verb for s in steps].index("launch")].stop)


class Device(unittest.TestCase):
    def test_matching(self):
        nodes = tester.ui_nodes(HOME)
        self.assertEqual([n.label for n in tester.find(nodes, "cafe")], ["Café de Jaren", "Café Hoppe"])
        self.assertEqual([n.label for n in tester.find(nodes, "café hoppe")], ["Café Hoppe"])
        self.assertEqual([n.label for n in tester.find(nodes, "ZOOM IN")], ["Zoom in"])
        self.assertEqual(tester.fold("What\u2019s  here"), "what's here")

    def test_touchscreen_and_turned_screen(self):
        t = tester.Touch.from_getevent(GETEVENT)
        self.assertEqual(t.path, "/dev/input/event2")
        self.assertIsNone(tester.Touch.from_getevent(GETEVENT.split("add device 2")[0]))
        self.assertEqual(tester.to_natural(0, 0, (1080, 2400), 0), (0, 0))
        # landscape (ROTATION_90): the screen's top left is the natural top right
        self.assertEqual(tester.to_natural(0, 0, (1080, 2400), 1), (1079, 0))
        self.assertEqual(tester.to_natural(2399, 1079, (1080, 2400), 1), (0, 2399))
        script = t.script([[(540, 1200), (540, 1200)]], (1080, 2400), 0)
        self.assertIn("sendevent /dev/input/event2 3 53 16384", script)
        self.assertIn("sendevent /dev/input/event2 3 58 2047", script)
        self.assertTrue(script.endswith("sendevent /dev/input/event2 0 0 0"))


class Runs(unittest.TestCase):
    """Whole runs against the stand-in adb."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        fake = HERE / "tester_fakeadb.py"
        adb = self.dir / "adb"
        adb.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{fake}" "$@"\n')
        adb.chmod(adb.stat().st_mode | stat.S_IEXEC)
        self.apk = self.dir / "atlas-v0.1.0-alpha.33.apk"
        self.apk.write_bytes(b"PK")
        os.environ["ATLAS_ADB"] = str(adb)
        os.environ["FAKE_ADB_DIR"] = str(self.dir)
        self.config({})

    def tearDown(self):
        self.tmp.cleanup()

    def config(self, c):
        c.setdefault("ui", [HOME])
        c.setdefault("getevent", GETEVENT)
        (self.dir / "config.json").write_text(json.dumps(c))
        (self.dir / "state.json").unlink(missing_ok=True)

    def run_flow(self, text):
        out = self.dir / "out"
        code = tester.Runner(out, self.apk, "v0.1.0-alpha.33", "test").run(tester.parse(text), text)
        calls = [json.loads(l) for l in (self.dir / "calls.jsonl").read_text().splitlines()]
        rows = [l.split("\t") for l in (out / "steps.tsv").read_text().splitlines()]
        return code, calls, rows, out

    def shells(self, calls):
        return [" ".join(c[1:]) for c in calls if c and c[0] == "shell"]

    def test_each_line_asks_adb(self):
        flow = "\n".join([
            "fresh", "grant location", "launch", 'tap "Search or ask"', 'type "cafe de jaren"', "key enter",
            'tap "Café" 2', "tap 50% 0%", "longpress center", "swipe up", "zoom in", "turn 90", "back 2", "background",
            "close", "location amsterdam", "network off", "network slow", "network on", "shot after",
            "location off", "location on",
        ])
        self.config({"ui": [TYPING], "ip": ["", "1: lo    inet 127.0.0.1/8 scope host lo\n17: wlan0    inet 10.0.2.16/24 scope global wlan0\n"]})
        code, calls, rows, out = self.run_flow(flow)
        self.assertEqual(code, 0)
        self.assertEqual(calls[0], ["get-state"])
        self.assertIn(["install", "-r", str(self.apk)], calls)
        shells = self.shells(calls)
        for want in [
            "pm clear app.atlas",
            "pm grant app.atlas android.permission.ACCESS_FINE_LOCATION",
            "pm grant app.atlas android.permission.ACCESS_COARSE_LOCATION",
            "am start -W -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -n app.atlas/.MainActivity",
            "input tap 540 2160",                       # "Search or ask": its middle
            "input text 'cafe%sde%sjaren'",
            "input keyevent KEYCODE_ENTER",
            "input tap 540 620",                        # the second "Café"
            "input tap 540 0",
            "input swipe 540 1200 540 1200 1000",
            "input swipe 540 1680 540 720 300",         # up: the finger goes from 70% to 30% of the screen
            "input keyevent KEYCODE_BACK KEYCODE_BACK",
            "input keyevent KEYCODE_HOME",
            "am force-stop app.atlas",
            "cmd location set-location-enabled true",
            "svc wifi disable; svc data disable",
            "svc wifi enable; svc data enable",
        ]:
            self.assertIn(want, shells, want)
        sendevents = [s for s in shells if s.startswith("sendevent")]
        self.assertEqual(len(sendevents), 2)            # the pinch and the turn, one script each
        self.assertIn(["emu", "geo", "fix", "4.88377", "52.37452"], calls)
        self.assertIn(["emu", "network", "speed", "edge"], calls)
        self.assertIn(["emu", "network", "delay", "edge"], calls)
        self.assertIn(["emu", "network", "speed", "full"], calls)
        self.assertIn(["emu", "network", "delay", "none"], calls)
        # location off and on, as sent (round 1e's C10)
        self.assertEqual(["cmd location set-location-enabled false", "cmd location set-location-enabled true"],
                         [s for s in shells if s.startswith("cmd location")][-2:])
        self.assertEqual([r[4] for r in rows[1:]], ["ok"] * 23, rows)
        self.assertEqual(rows[2][5], "Success")
        self.assertIn("LaunchState COLD, TotalTime 812", rows[4][5])
        self.assertTrue((out / "shots" / "20-after.png").is_file())
        self.assertTrue((out / "shots" / "04-tap-search-or-ask.png").is_file())
        self.assertTrue((out / "device.txt").read_text().count("virtio_input_multi_touch_0"))

    def test_a_wait_that_fails_and_the_run_goes_on(self):
        code, calls, rows, out = self.run_flow('wait "Nearest" 0.3s\nwait gone "Café" 0.2s\nwait "café hoppe" 1s\n')
        self.assertEqual(code, 0)
        self.assertEqual([r[4] for r in rows[2:]], ["failed", "failed", "ok"])
        self.assertIn('"Nearest" not within 0.3 s; saw: "Search or ask", "Zoom in", "Café de Jaren"', rows[2][5])
        self.assertTrue((out / "shots" / "01-wait-nearest.ui.xml").is_file())
        self.assertGreaterEqual(int(rows[2][3]), 300)
        self.assertIn('"café hoppe" after', rows[4][5])
        self.assertIn("**failed**", (out / "summary.md").read_text())

    def test_a_wait_that_sees_its_text_later(self):
        self.config({"ui": [ui(), None, ui(("Nearest", "", "[0,0][10,10]"))]})
        code, calls, rows, out = self.run_flow('wait "Nearest" 5s')
        self.assertEqual(rows[2][4], "ok")
        self.assertEqual(sum("uiautomator dump" in s for s in self.shells(calls)), 3)

    def test_a_field_s_own_text_is_no_answer(self):
        # The search field shows what was typed, and has the focus: a wait or an expect for those words must not pass
        # on the field itself (the reviewer, 18 November, finding 10), though a tap still finds the field.
        field = ("cafe", "Search", "[40,2100][1040,2220]", {"class": "android.widget.EditText", "focused": "true"})
        focused = ("Bars near", "", "[40,200][1040,300]", {"focused": "true"})
        self.config({"ui": [ui(field, focused, ("Search or ask", "", "[40,400][1040,520]"))]})
        code, calls, rows, out = self.run_flow('wait "cafe" 0.3s\nexpect "cafe"\nwait "Bars near" 0.3s\n'
                                               'expect "Search or ask"\ntap "cafe"\n')
        # a focused node that is no field answers (round 1d's point 5): "Bars near" is the app's
        self.assertEqual([r[4] for r in rows[2:]], ["failed", "failed", "ok", "ok", "ok"], rows)
        self.assertIn("input tap 540 2160", self.shells(calls))
        # and the result's own row, once it comes, is what the wait sees
        self.config({"ui": [ui(field), ui(field, ("Café de Jaren", "", "[40,400][1040,520]"))]})
        code, calls, rows, out = self.run_flow('wait "cafe" 5s')
        self.assertEqual(rows[-1][4], "ok", rows)
        self.assertIn('"Café de Jaren"', rows[-1][5])

    def test_a_field_without_the_focus_is_no_answer(self):
        # The app maintainer, 19 November (A4): a field holds its words without the focus too (the query's page), and
        # every class the runner names as a field is one.
        for cls in ("android.widget.EditText", "android.widget.AutoCompleteTextView", "android.widget.SearchView$SearchAutoComplete"):
            field = ("cafe", "Search", "[40,2100][1040,2220]", {"class": cls, "focused": "false"})
            self.config({"ui": [ui(field, ("Search or ask", "", "[40,400][1040,520]"))]})
            code, calls, rows, out = self.run_flow('wait "cafe" 0.3s\nexpect "cafe"\n')
            self.assertEqual(["failed", "failed"], [r[4] for r in rows[-2:]], (cls, rows))
            # and the failed step says which text was a field's, not looked at
            self.assertIn('"cafe" (a field\'s, not looked at)', rows[-2][5])
            shutil.rmtree(out)

    def test_a_type_with_no_focused_field_types_nothing_and_fails(self):
        # The app maintainer, 19 November (A2): the home's bar opens the search without focusing its field, and adb's
        # input text then types into nothing and says nothing.
        unfocused = ("", "Search", "[40,200][1040,320]", {"class": "android.widget.EditText", "focused": "false"})
        for screen in (HOME, ui(unfocused, ("Search or ask", "", "[40,2100][1040,2220]"))):
            self.config({"ui": [screen]})
            code, calls, rows, out = self.run_flow('type "cafe"\n')
            self.assertEqual("failed", rows[-1][4], rows)
            self.assertIn("no field has the focus: tap a field first", rows[-1][5])
            self.assertFalse([c for c in self.shells(calls) if c.startswith("input text")])
            shutil.rmtree(out)
        # a field that takes the focus a moment after the tap is waited for
        self.config({"ui": [HOME, TYPING]})
        code, calls, rows, out = self.run_flow('type "cafe"\n')
        self.assertEqual("ok", rows[-1][4], rows)
        self.assertIn("input text 'cafe'", self.shells(calls))

    def test_a_wait_gone_does_not_look_at_a_field(self):
        # By the guide's own sentence a field never counts: the words only a field holds are gone.
        field = ("Café", "Search", "[40,2100][1040,2220]", {"class": "android.widget.EditText", "focused": "true"})
        self.config({"ui": [ui(field, ("Search or ask", "", "[40,400][1040,520]"))]})
        code, calls, rows, out = self.run_flow('wait gone "Café" 0.3s\nexpect no "Café"\n')
        self.assertEqual(["ok", "ok"], [r[4] for r in rows[-2:]], rows)

    def test_the_counts_are_asked_three_times_before_they_are_unread(self):
        self.config({"counts": ["0\n0", "error", "error", "0\n0"]})
        code, calls, rows, out = self.run_flow("launch\ntap center\n")
        asks = [s for s in self.shells(calls) if "logcat -d -b crash" in s]
        self.assertEqual(5, len(asks), "one after step 1, three after step 2, one at the end (T2)")
        self.assertNotIn("could not be read", rows[-1][5])
        self.assertEqual(0, code)

    def test_an_anr_names_the_steps_since_the_counts_were_read(self):
        self.config({"counts": ["0\n0", "error", "error", "error", "0\n1"]})
        code, calls, rows, out = self.run_flow("launch\ntap center\nback\n")
        self.assertEqual("anr", rows[-1][4], rows)
        self.assertIn("in this step or since step 2", rows[-1][5])

    def test_a_press_or_a_swipe_of_over_a_minute_does_not_parse(self):
        for line in ("swipe up 61s", "longpress center 61s"):
            with self.assertRaises(tester.FlowError, msg=line):
                tester.parse(line)
        self.assertEqual(60_000, tester.parse("swipe up 60s")[0].args["ms"])

    def test_the_example_s_and_the_guide_s_texts_are_atlas_s(self):
        # The app maintainer, 19 November (A2): every text the example taps or waits for, and every text the guide quotes,
        # is one of Atlas's strings (folded as the runner folds, within it as the runner finds it), or one below.
        others = {
            "While using the app": "Android's own question",
            "Netherlands": "a place's data: the country at the end of Photon's label (Photon.kt), not a string of Atlas's",
            "Café ·": "a row's line: its kind (the categories' label, not a string) and the dot between the line's parts "
                      "(TesterExampleTest holds it)",
            "text": "the guide's stand-in for any text",
            "The run had not ended": "the tester's own words, in summary.md",
            "$(cat search.flow)": "the shell's, in the guide's command",
        }
        res = HERE.parent / "app" / "src" / "main" / "res" / "values"
        strings = []
        for f in sorted(res.glob("strings*.xml")):
            for v in re.findall(r"<(?:string|item)\b[^>]*>(.*?)</(?:string|item)>", f.read_text(encoding="utf-8"), re.S):
                v = re.sub(r"%(\d+\$)?[sd]", "\x00", v.replace("\\'", "'").replace('\\"', '"').replace("&amp;", "&"))
                strings.extend(p for p in v.split("\x00") if p.strip())
        folded = [tester.fold(v) for v in strings]
        steps = tester.parse((HERE / "tester-example.flow").read_text(encoding="utf-8"))
        texts = [s.args["text"] for s in steps if "text" in s.args and s.verb != "type"]
        texts += [s.args["target"][1] for s in steps if s.args.get("target", ("point",))[0] == "text"]
        guide = (HERE / "tester-flows.md").read_text(encoding="utf-8")
        texts += re.findall(r'["\u201c]([^"\u201c\u201d\n]+)["\u201d]', guide)
        self.assertIn("Netherlands", texts)
        missing = sorted({t for t in texts if t not in others and not any(tester.fold(t) in v for v in folded)})
        self.assertEqual([], missing, "texts that are no string of Atlas's and not listed with what they are")
        # and none listed that Atlas does say, nor one that is no longer quoted
        self.assertEqual([], [t for t in others if any(tester.fold(t) == v for v in folded)])
        self.assertEqual([], sorted(set(others) - set(texts)))

    def test_an_absence_counts_only_where_atlas_is_on_the_screen(self):
        # One back too many leaves the launcher; a crash leaves Android's dialog; a permission sheet is the system's.
        # "Café" is absent from each, and an absence there says nothing of Atlas.
        launcher = ui(("Phone", "", "[40,2100][200,2220]"), ("Chrome", "", "[240,2100][400,2220]"),
                      pkg="com.google.android.apps.nexuslauncher")
        crash = ui(("Atlas keeps stopping", "", "[40,1000][1040,1100]"), ("Close app", "", "[40,1200][1040,1300]"), pkg="android")
        for screen in (launcher, crash):
            self.config({"ui": [screen]})
            code, calls, rows, out = self.run_flow('wait gone "Café" 0.3s\nexpect no "Café"\n')
            self.assertEqual([r[4] for r in rows[-2:]], ["failed", "failed"], rows)
            self.assertIn("Atlas is not on the screen", rows[-2][5])
            self.assertIn("Atlas is not on the screen", rows[-1][5])
        # Atlas's own screen without the text: the absence holds, also once Atlas comes back after another screen
        self.config({"ui": [launcher, ui(("Search or ask", "", "[40,2100][1040,2220]"))]})
        code, calls, rows, out = self.run_flow('wait gone "Café" 5s\nexpect no "Café"\n')
        self.assertEqual([r[4] for r in rows[-2:]], ["ok", "ok"], rows)

    def test_a_screen_that_cannot_be_read(self):
        self.config({"ui": [None]})
        code, calls, rows, out = self.run_flow('expect "Nearest"\ntap "Later"')
        self.assertEqual([r[4] for r in rows[2:]], ["failed", "failed"])
        self.assertIn("could not get idle state", rows[2][5])
        self.assertIn("could not get idle state", rows[3][5])

    def test_stop(self):
        code, calls, rows, out = self.run_flow('launch\ntap "Nowhere" or stop\nback\nshot end\n')
        self.assertEqual(code, 0)
        self.assertEqual([r[4] for r in rows[2:]], ["ok", "failed", "skipped", "skipped"])
        self.assertIn("after step 2's stop", rows[4][5])
        self.assertNotIn("input keyevent KEYCODE_BACK", self.shells(calls))

    def test_a_crash_marks_its_step(self):
        self.config({"counts": ["0\n0", "1\n0", "1\n1"], "crashlog": "FATAL EXCEPTION: main\nProcess: app.atlas\n"})
        code, calls, rows, out = self.run_flow("launch\ntap center\nback\n")
        self.assertEqual([r[4] for r in rows[2:]], ["ok", "crash", "anr"])
        self.assertIn("Atlas crashed (1)", rows[3][5])
        self.assertIn("FATAL EXCEPTION", (out / "crash.txt").read_text())
        self.assertTrue((out / "anr" / "anr_2026-11-17-06-50-01-000").is_file())

    def test_a_crash_count_that_cannot_be_read(self):
        # The shell's answer for the counts does not parse once: the runner asks again, and the crash is its step's.
        self.config({"counts": ["0\n0", "error: logcat read failure", "1\n0", "1\n0"],
                     "crashlog": "FATAL EXCEPTION: main\nProcess: app.atlas\n"})
        code, calls, rows, out = self.run_flow("launch\ntap center\nback\n")
        self.assertEqual([r[4] for r in rows[2:]], ["ok", "crash", "ok"], rows)
        # It never parses after step 2: the step says so, the crash seen later names the steps it may have been in,
        # and the run's end still keeps the crash buffer.
        self.config({"counts": ["0\n0"] + ["error"] * 3 + ["1\n0"], "crashlog": "FATAL EXCEPTION: main\nProcess: app.atlas\n"})
        code, calls, rows, out = self.run_flow("launch\ntap center\nback\n")
        self.assertEqual([r[4] for r in rows[-3:]], ["ok", "failed", "crash"], rows)
        self.assertIn("crash and ANR counts could not be read", rows[-2][5])
        self.assertIn("in this step or since step 2", rows[-1][5])
        shutil.rmtree(out)
        self.config({"counts": ["0\n0"] + ["error"] * 3 + ["1\n0"], "crashlog": "FATAL EXCEPTION: main\nProcess: app.atlas\n"})
        code, calls, rows, out = self.run_flow("launch\ntap center\n")
        self.assertIn("FATAL EXCEPTION", (out / "crash.txt").read_text())

    def test_a_crash_only_the_end_finds_is_not_a_green_run(self):
        # The app maintainer, 19 November (A1): the counts cannot be read after the last step, and only the end's read
        # finds the crash: a closing row says so, with the steps it may have been in, and the head counts it.
        self.config({"counts": ["0\n0"] + ["error"] * 3 + ["1\n0"], "crashlog": "FATAL EXCEPTION: main\nProcess: app.atlas\n"})
        code, calls, rows, out = self.run_flow("launch\ntap center\n")
        self.assertIn("FATAL EXCEPTION", (out / "crash.txt").read_text())
        self.assertEqual(["end", "crash"], rows[-1][0:1] + rows[-1][4:5], rows)
        self.assertIn("in step 2 or after it, whose counts could not be read", rows[-1][5])
        head = (out / "summary.md").read_text().split("| step |")[0]
        self.assertIn("1 crash, 1 failed, 1 ok", head)
        self.assertEqual(0, code)

    def test_a_crash_and_an_anr_the_end_finds_are_a_row_each(self):
        self.config({"counts": ["0\n0"] + ["error"] * 3 + ["1\n1"], "crashlog": "FATAL EXCEPTION: main\nProcess: app.atlas\n"})
        code, calls, rows, out = self.run_flow("launch\ntap center\n")
        self.assertEqual([("end", "crash"), ("end", "anr")], [(r[0], r[4]) for r in rows[-2:]], rows)
        self.assertIn("1 anr, 1 crash, 1 failed, 1 ok", (out / "summary.md").read_text())

    def test_counts_read_again_with_nothing_new_add_no_row(self):
        self.config({"counts": ["0\n0"] + ["error"] * 3 + ["0\n0"]})
        code, calls, rows, out = self.run_flow("launch\ntap center\n")
        self.assertEqual(["1", "2"], [r[0] for r in rows[2:]], rows)
        self.assertEqual(0, code)

    def test_counts_that_never_parse_are_not_a_green_run(self):
        # The counts never parse to the end: nothing says there was no crash, so the harness failed, from step 2 on (step 1's were read).
        self.config({"counts": ["0\n0", "error"], "crashlog": ""})
        code, calls, rows, out = self.run_flow("launch\ntap center\nback\n")
        self.assertEqual(3, code)
        head = (out / "summary.md").read_text().split("| step |")[0]
        self.assertIn("The harness failed:", head)
        self.assertIn("could not be read from step 2 on", head)
        # and so for a run ended by "or stop"
        shutil.rmtree(out)
        self.config({"counts": ["0\n0", "error"], "crashlog": ""})
        code, calls, rows, out = self.run_flow("launch\nwait \"Nowhere\" 0.2s or stop\nback\n")
        self.assertEqual(3, code)
        self.assertEqual("skipped", rows[-1][4], rows)

    def test_rotate_checks_the_screen(self):
        self.config({"screen": [[2400, 1080], [2400, 1080], [2400, 1080]]})
        code, calls, rows, out = self.run_flow("rotate landscape\ntap 10% 50%\n")
        self.assertEqual(rows[2][4], "ok", rows[2])
        self.assertEqual(rows[2][5], "the screen is 2400x1080")
        self.assertIn("settings put system accelerometer_rotation 0; settings put system user_rotation 1", self.shells(calls))
        self.assertIn("input tap 240 540", self.shells(calls))   # 10% of 2400 wide, 50% of 1080 high

    def test_the_timings_table(self):
        code, calls, rows, out = self.run_flow("launch\nwait 0.2s\nshot home\n")
        self.assertEqual(rows[0], ["step", "line", "start", "ms", "result", "detail", "shot"])
        self.assertEqual([r[0] for r in rows[1:]], ["0", "1", "2", "3"])
        self.assertEqual(rows[1][1], "install atlas-v0.1.0-alpha.33.apk")
        for r in rows[1:]:
            self.assertEqual(len(r), 7)
            # a whole UTC timestamp (the app maintainer, 19 November, A3): a sum across midnight holds
            self.assertRegex(r[2], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z$")
            self.assertTrue(r[3].isdigit())
        self.assertGreaterEqual(int(rows[3][3]), 200)
        self.assertEqual(rows[4][6], "03-home.png")
        summary = (out / "summary.md").read_text()
        self.assertIn("### Tester: v0.1.0-alpha.33, flow test", summary)
        self.assertIn("3 ok", summary)
        self.assertIn("| 2 | `wait 0.2s` |", summary)
        self.assertTrue((out / "logcat.txt").read_text().startswith("11-17"))
        self.assertEqual((out / "flow.txt").read_text(), "launch\nwait 0.2s\nshot home\n")

    def test_the_harness_fails(self):
        self.config({"state": "offline"})
        self.assertEqual(tester.Runner(self.dir / "o1", self.apk).run(tester.parse("launch")), 3)
        self.config({"install": "Failure [INSTALL_FAILED_INSUFFICIENT_STORAGE]"})
        out = self.dir / "o2"
        self.assertEqual(tester.Runner(out, self.apk).run(tester.parse("launch")), 3)
        summary = (out / "summary.md").read_text()
        self.assertIn("The harness failed:** the install failed", summary)
        self.assertIn("INSTALL_FAILED_INSUFFICIENT_STORAGE", summary)      # the reason, which adb writes to stderr
        self.assertIn("INSTALL_FAILED_INSUFFICIENT_STORAGE", (out / "steps.tsv").read_text())
        self.config({})
        self.assertEqual(tester.Runner(self.dir / "o3", self.dir / "none.apk").run(tester.parse("launch")), 3)

    def test_a_run_killed_midway_leaves_its_table(self):
        # The job is killed at its time limit with steps done: the summary holds them, and says the run had not ended.
        flow = self.dir / "long.flow"
        flow.write_text("launch\nwait 60s\n")
        out = self.dir / "killed"
        p = subprocess.Popen([sys.executable, "-I", str(HERE / "tester.py"), "run", str(flow), "--apk", str(self.apk),
                              "--out", str(out)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.monotonic() + 30
            # the summary is what the job shows: polled itself, not the rows written before it
            while time.monotonic() < deadline and "| 1 | `launch` |" not in ((out / "summary.md").read_text() if (out / "summary.md").exists() else ""):
                time.sleep(0.05)
        finally:
            p.kill()
            p.wait()
        summary = (out / "summary.md").read_text()
        self.assertIn("| 1 | `launch` |", summary)
        self.assertIn("had not ended", summary)
        self.assertNotIn("no steps ran", summary)

    def test_a_swipe_or_a_press_of_a_minute_has_adb_s_time_for_it_and_a_timeout_says_so(self):
        # The app maintainer, 19 November (T1): a swipe of a minute was given adb's default 60 s and read as a failed
        # swipe; it has 60 s more than it lasts, as a long press has, and a call that timed out says so in its row.
        seen, real = [], tester.Adb._call
        def call(adb, args, timeout):
            seen.append((" ".join(args), timeout))
            return real(adb, args, timeout)
        with mock.patch.object(tester.Adb, "_call", call):
            code, calls, rows, out = self.run_flow("swipe up 60s\nlongpress center 60s\n")
        given = [t for a, t in seen if "input swipe" in a]
        self.assertEqual([120, 120], given, seen)
        def late(adb, args, timeout):
            if "input swipe" in " ".join(args):
                return tester.Result(124, b"", f"adb {' '.join(args)} timed out after {timeout} s")
            return real(adb, args, timeout)
        shutil.rmtree(out)
        (self.dir / "calls.jsonl").unlink()
        with mock.patch.object(tester.Adb, "_call", late):
            code, calls, rows, out = self.run_flow("swipe up 60s\nlongpress center 60s\n")
        self.assertEqual(["failed", "failed"], [r[4] for r in rows[2:4]], rows)
        for r in rows[2:4]:
            self.assertIn("timed out after 120 s", r[5])

    def test_a_hang_at_the_last_step_is_found_at_the_end(self):
        # The app maintainer, 19 November (T2): an ANR's line comes five seconds or more after the input, so the last
        # step's counts can be read in time and miss it; the end reads them always, after a settle long enough.
        # the hang shows in the counts only once the end's settle has passed (round 1d's point 7: an answer given
        # whenever asked held no order, and the settle moved after the read passed)
        self.config({"counts": "0\n0"})
        pauses, real = [], tester.Runner.pause
        def pause(runner, seconds):
            pauses.append(seconds)
            real(runner, seconds)
            if seconds >= tester.END_SETTLE:
                self.config({"counts": "0\n1"})
        with mock.patch.object(tester.Runner, "pause", pause):
            code, calls, rows, out = self.run_flow("launch\ntap center\n")
        self.assertEqual(["end", "anr"], [rows[-1][0], rows[-1][4]], rows)
        self.assertIn("in the last step or after it", rows[-1][5])
        self.assertTrue(any(p >= 10 for p in pauses), pauses)
        self.assertIn("1 anr, 2 ok", (out / "summary.md").read_text())

    def test_a_failed_tap_s_detail_does_not_call_a_field_unlooked_at(self):
        # The app maintainer, 19 November (T4): a tap looks at every node, fields too; only a wait's or an expect's
        # detail marks a field's text as not looked at.
        self.config({"ui": [TYPING]})
        code, calls, rows, out = self.run_flow('tap "Nowhere"\nwait "Nowhere" 1s\n')
        self.assertIn('"Search"', rows[2][5])
        self.assertNotIn("not looked at", rows[2][5])
        self.assertIn('"Search" (a field\'s, not looked at)', rows[3][5])

    def test_a_type_where_the_focus_is_on_no_field_types_nothing(self):
        # The app maintainer, 19 November (T5): the focused node is a view, the field has no focus: no typing, a
        # failed step (one field and one focused node, not one focused field, would type into nothing)
        self.config({"ui": [ui(("Search or ask", "", "[40,2100][1040,2220]"),
                               ("Café de Jaren", "", "[40,400][1040,520]", {"focused": "true"}),
                               ("", "Search", "[40,200][1040,320]", {"class": "android.widget.EditText"}))]})
        code, calls, rows, out = self.run_flow('type "cafe"\n')
        self.assertEqual("failed", rows[-1][4], rows)
        self.assertFalse([s for s in self.shells(calls) if s.startswith("input text")])

    def test_a_summary_whose_write_fails_midway_leaves_the_last_whole_one(self):
        # The app maintainer, 19 November (T5): the summary is written whole or not at all.
        r = tester.Runner(self.dir / "half", self.apk, "v0.1.0-alpha.33", "test")
        r.record(1, "launch", "12:00:00", 800, "ok", "", "")
        whole = (r.out / "summary.md").read_text()
        real = Path.write_text
        def half(path, data, *a, **k):
            if path.name.startswith("summary.md"):
                real(path, data[: len(data) // 2], *a, **k)
                raise OSError("no space left on the device")
            return real(path, data, *a, **k)
        r.rows.append(["2", "tap center", "12:00:01", "40", "ok", "", ""])
        with mock.patch.object(Path, "write_text", half):
            with self.assertRaises(OSError):
                r.summary()
        self.assertEqual(whole, (r.out / "summary.md").read_text())
        r.logfile.close()

    def test_the_command_line(self):
        bad = self.dir / "bad.flow"
        bad.write_text("launch\nfly\n")
        self.assertEqual(tester.main(["check", str(bad)]), 2)
        self.assertEqual(tester.main(["run", str(bad), "--apk", str(self.apk), "--out", str(self.dir / "o")]), 2)
        self.assertFalse((self.dir / "calls.jsonl").exists())        # a flow that does not parse asks the device nothing
        self.assertEqual(tester.main(["check", str(HERE / "tester-example.flow")]), 0)



class Looks(unittest.TestCase):
    """A step that could not look says so and fails (round 1d's points 5, 6 and 8), against the stand-in adb as Runs."""
    setUp, tearDown, config, run_flow, shells = Runs.setUp, Runs.tearDown, Runs.config, Runs.run_flow, Runs.shells

    def test_a_focused_button_answers(self):
        retry = ("Retry", "", "[40,400][1040,520]", {"class": "android.widget.Button", "focused": "true"})
        self.config({"ui": [ui(retry, ("Search or ask", "", "[40,2100][1040,2220]"))]})
        code, calls, rows, out = self.run_flow('expect no "Retry"\nwait gone "Retry" 0.3s\nexpect "Retry"\n')
        self.assertEqual(["failed", "failed", "ok"], [r[4] for r in rows[-3:]], rows)

    def test_a_close_that_could_not_look_fails(self):
        for answer in ({"out": "", "rc": 124}, {"out": "", "rc": 255}):
            self.config({"pidof": answer})
            code, calls, rows, out = self.run_flow("close\n")
            self.assertEqual("failed", rows[-1][4], (answer, rows))
            self.assertIn("could not look whether Atlas still runs: pidof app.atlas failed", rows[-1][5])
            shutil.rmtree(out)
        self.config({"pidof": "4321\n"})
        code, calls, rows, out = self.run_flow("close\n")
        self.assertEqual(("failed", "still running as 4321"), (rows[-1][4], rows[-1][5]), rows)

    def test_a_network_that_could_not_be_looked_at_fails(self):
        for mode in ("off", "on"):
            self.config({"ip": {"out": "", "rc": 1}})
            code, calls, rows, out = self.run_flow(f"network {mode}\n")
            self.assertEqual("failed", rows[-1][4], (mode, rows))
            self.assertIn(f"could not look whether it is {mode}: ip -o -4 addr show failed", rows[-1][5])
            shutil.rmtree(out)

    def test_a_shot_without_its_picture_fails(self):
        self.config({"screencap": "fail"})
        code, calls, rows, out = self.run_flow("shot after\n")
        self.assertEqual("failed", rows[-1][4], rows)
        self.assertIn("no picture: exec-out screencap -p failed: screencap failed", rows[-1][5])

    def test_a_type_or_a_key_that_failed_says_so(self):
        self.config({"ui": [TYPING], "input": {"out": "java.lang.SecurityException: Injecting to another application", "rc": 0}})
        code, calls, rows, out = self.run_flow('type "cafe"\nkey enter\n')
        self.assertEqual(["failed", "failed"], [r[4] for r in rows[-2:]], rows)
        self.assertTrue(rows[-2][5].startswith('could not type "cafe": '), rows[-2])
        self.assertTrue(rows[-1][5].startswith("could not press KEYCODE_ENTER: "), rows[-1])

    def test_the_other_steps_that_failed_say_so(self):
        # back and background read the exception an older input printed with exit 0, as key does; tap and location
        # say what failed where they said they did it (round 1e's point 7, the reader S2's finding 5)
        self.config({"input": {"out": "java.lang.SecurityException: Injecting to another application", "rc": 0}})
        code, calls, rows, out = self.run_flow("back\nbackground\n")
        self.assertEqual(["failed", "failed"], [r[4] for r in rows[-2:]], rows)
        self.assertTrue(rows[-2][5].startswith("could not press Back: java.lang.SecurityException"), rows[-2])
        self.assertTrue(rows[-1][5].startswith("could not press Home: java.lang.SecurityException"), rows[-1])
        shutil.rmtree(out)
        self.config({"tap": {"out": "Error: no such display", "rc": 1}, "location": {"out": "Unknown command", "rc": 255}})
        code, calls, rows, out = self.run_flow("tap center\nlocation off\n")
        self.assertEqual(["failed", "failed"], [r[4] for r in rows[-2:]], rows)
        self.assertTrue(rows[-2][5].startswith("could not tap "), rows[-2])
        self.assertIn("Error: no such display", rows[-2][5])
        self.assertEqual("could not turn the location off: Unknown command", rows[-1][5])

    def test_a_press_that_input_refused_with_its_exit_status_fails(self):
        # on today's Android input is cmd input: a refused press writes its exception to stderr, not here, and exits
        # 255. The exit status alone fails each of the four steps that press, and the detail names it (round 1e's C9)
        self.config({"ui": [TYPING], "input": {"out": "", "rc": 255}})
        code, calls, rows, out = self.run_flow('back\nbackground\nkey enter\ntype "cafe"\n')
        self.assertEqual(["failed"] * 4, [r[4] for r in rows[-4:]], rows)
        self.assertEqual(["could not press Back: exit 255", "could not press Home: exit 255",
                          "could not press KEYCODE_ENTER: exit 255", 'could not type "cafe": exit 255'],
                         [r[5] for r in rows[-4:]])

    def test_a_place_where_the_location_could_not_be_turned_on_fails(self):
        # the place's step turns the location on first: where that fails, the phone is not there for Atlas (C8)
        self.config({"location": {"out": "Unknown command", "rc": 255}})
        code, calls, rows, out = self.run_flow("location amsterdam\n")
        self.assertEqual("failed", rows[-1][4], rows)
        self.assertEqual("could not turn the location on: Unknown command", rows[-1][5])
        self.assertNotIn(["emu", "geo", "fix", "4.88377", "52.37452"], calls)

    def counts_line(self, script, shell=("/bin/sh", "-c"), line=None):
        """The line the runner sends, run by a shell over a logcat of [script]'s, its files in a folder of the test's."""
        bin_ = self.dir / "bin"
        bin_.mkdir(exist_ok=True)
        tmp = self.dir / "devtmp"
        tmp.mkdir(exist_ok=True)
        logcat = bin_ / "logcat"
        logcat.write_text("#!/bin/sh\n" + script)
        logcat.chmod(0o755)
        p = subprocess.run([*shell, line or tester.counts_command("app.atlas", tmp=str(tmp))], capture_output=True, text=True,
                           env={"PATH": f"{bin_}:/usr/bin:/bin"})
        return [int(v) for v in re.findall(r"^\d+$", p.stdout, re.M)], p.stdout + p.stderr

    def test_the_counts_line_says_where_a_logcat_failed(self):
        # the crash log fails, the main log answers
        nums, said = self.counts_line('case "$*" in *crash*) echo "error: logcat read failure" >&2; exit 1;; esac\n'
                                      'echo "ANR in app.atlas (app.atlas/.MainActivity)"\n')
        self.assertNotEqual(2, len(nums), said)
        self.assertIn("the crash log could not be read", said)
        # the main log fails, the crash log answers (round 1e's point 3: this half was never run)
        nums, said = self.counts_line('case "$*" in *crash*) echo ">>> app.atlas <<<"; exit 0;; esac\n'
                                      'echo "ANR in app.atlas (app.atlas/.MainActivity)"; echo "error: logcat read failure" >&2; exit 1\n')
        self.assertEqual([1], nums, said)
        self.assertIn("the log could not be read", said)
        self.assertEqual([], list((self.dir / "devtmp").iterdir()), "no file left after a failed main log")
        nums, said = self.counts_line('case "$*" in *crash*) echo "--------- beginning of crash"; echo ">>> app.atlas <<<";; '
                                      '*) echo "ANR in app.atlas (app.atlas/.MainActivity)"; echo "ANR in app.atlas again";; esac\n')
        self.assertEqual([1, 2], nums, said)
        nums, said = self.counts_line('exit 0\n')
        self.assertEqual([0, 0], nums, said)
        # and it leaves no file behind
        self.assertEqual([], list((self.dir / "devtmp").iterdir()))

    def test_a_log_of_more_than_a_mebibyte_counts_its_anr(self):
        # a log far past what one argument may hold (128 KiB on Linux, 1 MiB in all on macOS), with one ANR line in it,
        # counted by bash and the host's grep, with and without bash's builtin printf (round 1e's point 3): it holds
        # that no log goes into an argument, as round 1d's line put it into printf's, which Android's mksh does not
        # have built in; it runs neither mksh nor toybox's grep
        bash = shutil.which("bash")
        if not bash:
            self.skipTest("no bash to take printf's builtin from")
        filler = self.dir / "filler.txt"
        filler.write_text(("11-30 20:00:00.000  1000  1000 I ActivityManager: a line of the log that is no ANR at all\n") * 16_000)
        self.assertGreater(filler.stat().st_size, 1 << 20)
        script = (f'case "$*" in *crash*) echo ">>> app.atlas <<<"; exit 0;; esac\n'
                  f'cat {filler}; echo "ANR in app.atlas (app.atlas/.MainActivity)"; cat {filler}\n')
        no_printf = (bash, "-c", "enable -n printf; eval \"$0\"")
        nums, said = self.counts_line(script, shell=(bash, "-c"))
        self.assertEqual([1, 1], nums, said[-300:])
        nums, said = self.counts_line(script, shell=(*no_printf,))
        self.assertEqual([1, 1], nums, said[-300:])

    def test_a_step_whose_counts_could_not_be_read_failed(self):
        # the look that could not be made is a failed step, not "ok" (round 1e's point 3, the reader's finding 6)
        self.config({"counts": ["0\n0"] + ["error"] * 3 + ["0\n0"]})
        code, calls, rows, out = self.run_flow("launch\ntap center\n")
        self.assertEqual(["ok", "failed"], [r[4] for r in rows[-2:]], rows)
        self.assertIn("crash and ANR counts could not be read after this step", rows[-1][5])

    def test_an_unread_look_does_not_stop_the_flow(self):
        # `or stop` acts on what the step did, not on the look after it: a launch that worked and whose counts could
        # not be read fails, and the flow goes on (the app maintainer's verdict on round 1e, A1; reader T's finding 1)
        self.config({"counts": ["error"] * 3 + ["0\n0"]})
        code, calls, rows, out = self.run_flow("launch or stop\ntap center\n")
        self.assertEqual(["failed", "ok"], [r[4] for r in rows[-2:]], rows)
        self.assertTrue(any(s.startswith("input tap") for s in self.shells(calls)), self.shells(calls))
        # a step that did not do what it said still stops it
        self.config({"counts": ["0\n0"], "start": {"out": "Error: Activity not started", "rc": 1}})
        code, calls, rows, out = self.run_flow("launch or stop\ntap center\n")
        self.assertEqual(["failed", "skipped"], [r[4] for r in rows[-2:]], rows)

    def test_the_counts_line_is_the_one_the_runner_sends(self):
        # the device's folder and the runner's call are held (A2; reader T's finding 2, wrong version A)
        code, calls, rows, out = self.run_flow("launch\n")
        asks = [s for s in self.shells(calls) if "logcat -d -b crash" in s]
        self.assertTrue(asks)
        self.assertEqual(tester.counts_command("app.atlas"), asks[0])
        for f in ("/data/local/tmp/atlas-tester-crash.txt", "/data/local/tmp/atlas-tester-log.txt"):
            self.assertIn(f"> {f};", asks[0])
            self.assertIn(f"rm -f", asks[0])

    def test_every_unread_step_in_a_row_failed(self):
        # not only the first of them (A3; reader T's finding 3, wrong version B)
        self.config({"counts": ["0\n0"] + ["error"] * 6 + ["0\n0"]})
        code, calls, rows, out = self.run_flow("launch\ntap center\nback\n")
        self.assertEqual(["ok", "failed", "failed"], [r[4] for r in rows[-3:]], rows)

    def test_a_shot_without_its_picture_and_its_counts_says_both(self):
        # (A4; reader T's finding 6)
        self.config({"screencap": "fail", "counts": ["error"] * 3 + ["0\n0"]})
        code, calls, rows, out = self.run_flow("shot after\n")
        self.assertEqual("failed", rows[-1][4], rows)
        self.assertIn("no picture: exec-out screencap -p failed: screencap failed", rows[-1][5])
        self.assertIn("crash and ANR counts could not be read after this step", rows[-1][5])

if __name__ == "__main__":
    unittest.main(verbosity=2)
