#!/usr/bin/env python3
"""The packer's checks: python3 -I app/android/transit/pack/test_ttpack.py

- the hand-written feeds (planner/tests/data/tiny, edges, autumn, waits, keten and weeks) pack to the very bytes
  kept beside them (tiny.tt, edges.tt, autumn.tt, waits.tt, keten.tt, weeks.tt), twice over: the planner's tests
  read those files, so they can't drift from the packer, and the same feed gives the same bytes;
- the days the clock changes are found from the feed's timezone and written into the file (edges has the night it
  goes forward, autumn the night it goes back);
- the cosine table is the planner's (planner/src/geo.rs), number for number, so both measure alike;
- a table or a column the packer does not read is said, and with --strict refused with nothing written;
- the rules that name a trip or a line and give a least time under what holds without them are counted in the summary;
- so are the rules by which a vehicle waits where a rule of the same two rides bars the change, and where else the
  rules are not read as GTFS has them: a bar over a change that a rule allows, a change recommended where no walk
  leads, type 1 with the stops alone, type 5, and a vehicle that waits over a more specific rule that only allows
  the change;
- two stops of one station further apart than the most get no walk, and the summary names the station; a walk
  that a rule of the feed's gives two such stops is in the file, and is not counted as left out;
- a file is held to a phone's bound, the app's own number (Query.kt's Bounds.PHONE, read here), unless the run
  says another, and the summary says the bound beside what a planner takes at the least;
- a feed whose days pass what the planner reads rightly (a day more than two hours off, or more than two hours
  together within 32 days) is refused, the days named;
- ttlist.py writes the list of published files, and says when only a changed feed is wanted.

Python 3's standard library only.
"""

import datetime
import os
import re
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "..", "planner", "tests", "data")
sys.path.insert(0, HERE)
import ttpack  # noqa: E402


class Packer(unittest.TestCase):
    def pack(self, out, feed="tiny"):
        r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), os.path.join(DATA, feed), out], check=True, capture_output=True, text=True)
        self.said = r.stdout
        with open(out, "rb") as f:
            return f.read()

    def test_the_tiny_feed_packs_to_the_kept_bytes(self):
        with open(os.path.join(DATA, "tiny.tt"), "rb") as f:
            kept = f.read()
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self.pack(os.path.join(tmp, "a.tt")), kept, "tiny.tt is stale: pack planner/tests/data/tiny again")
            self.assertEqual(self.pack(os.path.join(tmp, "b.tt")), kept)
            self.assertNotIn("the clock changes", self.said)
        self.assertNotIn(b"odd_days", kept)

    def test_the_edges_feed_packs_to_the_kept_bytes(self):
        # (planner/tests/edges.rs: its days span the night the clock goes forward, which the file must say)
        with open(os.path.join(DATA, "edges.tt"), "rb") as f:
            kept = f.read()
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self.pack(os.path.join(tmp, "a.tt"), "edges"), kept, "edges.tt is stale: pack planner/tests/data/edges again")
            self.assertEqual(self.pack(os.path.join(tmp, "b.tt"), "edges"), kept)
            self.assertIn("the clock changes: the day after 2027-03-27 begins 82800 s after it", self.said)
            # (its one least time under the walk, 120 s where the walk takes 271: planner/tests/edges.rs, Tijd)
            self.assertIn(ttpack.UNDER + ": 1\n", self.said)
            self.assertIn(ttpack.NOT_OFFERED + ": 0\n", self.said)
        self.assertIn(b"odd_days=20270327:82800", kept.replace(b"\0", b"="))

    def test_the_autumn_feed_packs_to_the_kept_bytes(self):
        # (planner/tests/autumn.rs: the night the clock goes back, Saturday 30 October 2027 lasts 25 hours)
        with open(os.path.join(DATA, "autumn.tt"), "rb") as f:
            kept = f.read()
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self.pack(os.path.join(tmp, "a.tt"), "autumn"), kept, "autumn.tt is stale: pack planner/tests/data/autumn again")
            self.assertEqual(self.pack(os.path.join(tmp, "b.tt"), "autumn"), kept)
            self.assertIn("the clock changes: the day after 2027-10-30 begins 90000 s after it", self.said)
        self.assertIn(b"odd_days=20271030:90000", kept.replace(b"\0", b"="))

    def test_the_waits_feed_packs_to_the_kept_bytes(self):
        # (planner/tests/many.rs: 45 buses in a row before one that waits for them, by a rule that names its line)
        with open(os.path.join(DATA, "waits.tt"), "rb") as f:
            kept = f.read()
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self.pack(os.path.join(tmp, "a.tt"), "waits"), kept, "waits.tt is stale: pack planner/tests/data/waits again")
            self.assertEqual(self.pack(os.path.join(tmp, "b.tt"), "waits"), kept)
            self.assertIn("47 trips, 0 walks, 1 transfer rules", self.said)

    def test_the_keten_feed_packs_to_the_kept_bytes(self):
        # (planner/tests/chains.rs: nine islands on which one rule of the feed meets another)
        with open(os.path.join(DATA, "keten.tt"), "rb") as f:
            kept = f.read()
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self.pack(os.path.join(tmp, "a.tt"), "keten"), kept, "keten.tt is stale: pack planner/tests/data/keten again")
            self.assertEqual(self.pack(os.path.join(tmp, "b.tt"), "keten"), kept)
            self.assertIn("52 trips, 27 walks, 21 transfer rules", self.said)

    def test_the_weeks_feed_packs_to_the_kept_bytes(self):
        # (planner/tests/weeks.rs: a bus under way for weeks, its first departure and its time under way each
        # just under the 2^20 s the format has room for; at its last stop it arrives and leaves at two times.
        # And a night line whose service days overlap, with a second line that waits for it; and a line of
        # three stops, to be boarded at its middle one.)
        with open(os.path.join(DATA, "weeks.tt"), "rb") as f:
            kept = f.read()
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self.pack(os.path.join(tmp, "a.tt"), "weeks"), kept, "weeks.tt is stale: pack planner/tests/data/weeks again")
            self.assertEqual(self.pack(os.path.join(tmp, "b.tt"), "weeks"), kept)
            self.assertIn("35 days from 2027-01-04, 12 stops", self.said)
            self.assertIn("10 trips, 0 walks, 1 transfer rules", self.said)

    def test_the_summary_says_what_a_planners_index_takes(self):
        # and what a planner takes at the least: its index, the lists a search sizes by the file and the fewest
        # labels a plan may be held to. (The planner says the same twelve numbers of the same six files, and holds
        # what it asks for to them: planner/tests/memory.rs, an_index_takes_what_was_said_before_it_was_made)
        with tempfile.TemporaryDirectory() as tmp:
            for feed, takes, least in (("tiny", 352, 36084), ("edges", 1704, 51168), ("autumn", 152, 34720), ("waits", 160, 34112),
                                       ("keten", 2660, 54106), ("weeks", 292, 36600)):
                self.pack(os.path.join(tmp, feed + ".tt"), feed)
                self.assertIn("a planner's index: %d bytes\n" % takes, self.said, feed)
                self.assertIn("a planner at the least: %d bytes (its index, a search's lists and the fewest labels); allowed: 67108864 "
                              "(a phone's bound, with which the app opens a timetable)\n" % least, self.said, feed)
        # by hand, of a file with 100 stops, 9 routes and 4 patterns: a cell of 16 bytes a stop for each of the 16
        # rides a query may ask and one more, 18 bytes a stop in six small lists, two numbers a route, one a
        # pattern; and the fewest labels are 1,024 of 32 bytes
        self.assertEqual(ttpack.work_bytes(100, 9, 4), 16 * 100 * 17 + 18 * 100 + 8 * 9 + 4 * 4)
        self.assertEqual(ttpack.work_bytes(100, 9, 4), 29088)
        self.assertEqual((ttpack.work_bytes(1, 0, 0), ttpack.work_bytes(0, 1, 0), ttpack.work_bytes(0, 0, 1)), (290, 8, 4))
        self.assertEqual((ttpack.LABELS_LEAST, ttpack.LABEL_BYTES), (1024, 32))
        # by hand, of a file with 100 stops, 7 walks, 30 stops along patterns, 5 profiles and a day the clock changes:
        # the stops by latitude and where each one's walks back begin, the walks back, a bit a stop for the rules
        # from and to, a number a stop along a pattern, a number a profile, and the day
        bare = 4 * 100 + 4 * 101 + 8 * 7 + 2 * 8 * 2 + 4 * 30 + 4 * 5 + 8
        index = lambda *rules: ttpack.index_bytes(100, 7, 30, 5, rules, 1) - bare
        N = ttpack.NONE
        self.assertEqual(index(), 0)
        # rules for everyone: nothing, but where one gives a stop its own time to change, a number a stop
        self.assertEqual(index((1, 2, N, N, N, N, 2, 90), (3, 3, N, N, N, N, 0, N), (3, 3, N, N, N, N, 2, N), (4, 5, N, N, N, N, 3, N)), 0)
        self.assertEqual(index((3, 3, N, N, N, N, 2, 90)), 400)
        self.assertEqual(index((3, 3, N, N, N, N, 3, N), (4, 4, N, N, N, N, 2, 0)), 400)
        # a rule that names a line or a trip: its number; one that binds (types 1 to 4), each side by what it names
        self.assertEqual(index((1, 2, 7, N, N, N, 0, N)), 4)
        self.assertEqual(index((1, 2, 7, N, N, N, 5, N)), 4)
        self.assertEqual(index((1, 2, 7, N, N, N, 3, N)), 4 + 8 + 4)
        self.assertEqual(index((1, 2, N, 7, N, 9, 2, 60)), 4 + 4 + 8)
        self.assertEqual(index((1, 2, 7, 7, 9, 9, 2, 60)), 4 + 8 + 8)
        # one by which a vehicle waits (types 1 and 4): that again, what the change takes at each end, and between
        # two stops the pair each way and, once, a bit a stop each way
        self.assertEqual(index((2, 2, 7, 8, N, N, 1, N)), 4 + 2 * 16 + 24)
        self.assertEqual(index((1, 2, 7, N, N, N, 4, N)), 4 + 2 * 12 + 24 + 16 + 32)
        self.assertEqual(index((1, 2, 7, N, N, N, 4, N), (5, 6, N, N, 9, 9, 1, N)), 4 + 2 * 12 + 24 + 16 + 4 + 2 * 16 + 24 + 16 + 32)
        # no more than 64 days the clock changes are kept
        self.assertEqual(ttpack.index_bytes(100, 7, 30, 5, (), 400) - bare, 8 * 63)

    def test_a_file_whose_planner_would_pass_the_planners_bound_is_not_written(self):
        # The planner holds its bound to what it takes at the least (its index, a search's lists, the fewest
        # labels) and makes no planner for a file over it: so the packer holds the same sum, and not the index
        # alone as it did (room for the tiny file's index, 352 bytes, or for index and lists, 3,316, is not enough).
        self.assertEqual(ttpack.MEMORY_MOST, 256 << 20)
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "out.tt")
            run = lambda *more: subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), os.path.join(DATA, "tiny"), out, *more], capture_output=True, text=True)
            for most in ("36083", "3316", "352", "0"):
                r = run("--memory-most", most)
                self.assertNotEqual(r.returncode, 0, most)
                self.assertIn("a planner for this file would take 36084 bytes of memory at the least (its index 352, a search's lists 2964, "
                              "the fewest labels 32768), and %s are allowed (--memory-most; a phone's bound is 67108864). Nothing was written." % most, r.stderr)
                self.assertIn("Nothing was written.", r.stderr)
                self.assertEqual(os.listdir(tmp), [])
            r = run("--memory-most", "36084")
            self.assertEqual(r.returncode, 0, r.stderr)
            with open(out, "rb") as f, open(os.path.join(DATA, "tiny.tt"), "rb") as kept:
                self.assertEqual(f.read(), kept.read())
            # and without a word it is a phone's bound (the test below), which the usage says with the planner's own
            usage = " ".join(subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), "--help"], capture_output=True, text=True).stdout.split())
            self.assertIn("(default: a phone's bound, %d, with which the app opens a timetable; the planner's own is %d)" % (64 << 20, 256 << 20), usage)

    def test_a_file_is_held_to_the_phones_bound_unless_the_run_says_another(self):
        # The app opens a timetable with a phone's bound (Query.kt, Bounds.PHONE: 64 MiB), a quarter of the
        # planner's own: a file whose planner takes more than that at the least and less than the planner's own
        # would be written, published every week, and refused by every phone (the reader's finding 6 on f42e491e).
        # So the packer's bound is the phone's, unless the run says another, and the summary says the file's
        # least memory beside the bound it was held to.
        with open(os.path.join(HERE, "..", "src", "main", "kotlin", "app", "atlas", "transit", "Query.kt"), encoding="utf-8") as f:
            # (the line itself, from its start: the same words kept in a comment are not the app's number)
            phone = re.findall(r"^\s*val PHONE = Bounds\(labels = [\d_]+, stepsK = -?\d+, memoryMost = (\d+) shl (\d+)\)", f.read(), re.M)
        self.assertEqual(len(phone), 1)
        self.assertEqual(ttpack.PHONE_MEMORY_MOST, int(phone[0][0]) << int(phone[0][1]))
        self.assertEqual((ttpack.PHONE_MEMORY_MOST, ttpack.MEMORY_MOST), (64 << 20, 256 << 20))
        # the words for the bound: a phone's by itself; another, and whether a phone would open the file
        self.assertEqual(ttpack.bound_said(36084, 64 << 20), "a phone's bound, with which the app opens a timetable")
        self.assertEqual(ttpack.bound_said((64 << 20) + 1, 64 << 20), "a phone's bound, with which the app opens a timetable")
        self.assertEqual(ttpack.bound_said(36084, 256 << 20), "--memory-most; a phone's bound is 67108864")
        self.assertEqual(ttpack.bound_said(64 << 20, 256 << 20), "--memory-most; a phone's bound is 67108864")
        self.assertEqual(ttpack.bound_said((64 << 20) + 1, 256 << 20), "--memory-most; over a phone's bound, 67108864: the app does not open this file on a phone")
        self.assertEqual(ttpack.bound_said(36084, 36084), "--memory-most; a phone's bound is 67108864")
        least = "a planner at the least: 36084 bytes (its index, a search's lists and the fewest labels); allowed: "
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "out.tt")
            run = lambda feed, *more: subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, out, *more], capture_output=True, text=True)
            # the tiny feed, without a word and with one
            r = run(os.path.join(DATA, "tiny"))
            self.assertIn(least + "67108864 (a phone's bound, with which the app opens a timetable)\n", r.stdout)
            r = run(os.path.join(DATA, "tiny"), "--memory-most", str(256 << 20))
            self.assertIn(least + "268435456 (--memory-most; a phone's bound is 67108864)\n", r.stdout)
            os.remove(out)
            # A feed between the two bounds: 223,000 stops, 500 along each of 446 trips, none near another. Its
            # lists alone take 290 bytes a stop, 64.7 MB, and with its index 67,439,888 bytes: 331,024 over a
            # phone's bound. Without a word it is refused, in the bound's own words, and nothing is written.
            feed = os.path.join(tmp, "wide")
            os.mkdir(feed)
            for name, text in (
                ("agency.txt", "agency_id,agency_name,agency_url,agency_timezone\nAA,Aan Zee Vervoer,https://example.org/aa,Europe/Amsterdam\n"),
                ("routes.txt", "route_id,agency_id,route_short_name,route_long_name,route_type\nR,AA,1,,3\n"),
                ("calendar.txt", "service_id,monday,tuesday,wednesday,thursday,friday,saturday,sunday,start_date,end_date\nWK,1,1,1,1,1,1,1,20260105,20260105\n"),
                ("trips.txt", "route_id,service_id,trip_id\n" + "".join("R,WK,%d\n" % t for t in range(446))),
                ("stops.txt", "stop_id,stop_name,stop_lat,stop_lon\n" + "".join(
                    "%d,,%d.%02d,%d.%02d\n" % (500 * t + i, 50 + t // 100, t % 100, 4 + i // 100, i % 100) for t in range(446) for i in range(500))),
                ("stop_times.txt", "trip_id,stop_sequence,stop_id,arrival_time,departure_time\n" + "".join(
                    "%d,%d,%d,%02d:%02d:00,%02d:%02d:00\n" % (t, i, 500 * t + i, 6 + i // 60, i % 60, 6 + i // 60, i % 60) for t in range(446) for i in range(500))),
            ):
                with open(os.path.join(feed, name), "w") as f:
                    f.write(text)
            r = run(feed)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("refused: a planner for this file would take 67439888 bytes of memory at the least (its index 2731768, a search's lists "
                          "64675352, the fewest labels 32768), and 67108864 are allowed (a phone's bound, with which the app opens a timetable). "
                          "Nothing was written.", r.stderr)
            self.assertEqual(os.listdir(tmp), ["wide"])
            self.assertEqual(67439888 - (64 << 20), 331024)
            self.assertEqual(ttpack.work_bytes(223000, 446, 446), 64675352)

    def test_a_least_time_under_what_holds_without_it_is_counted(self):
        # A rule that names a trip or a line and gives a least time is held to the longer of that and what holds
        # without it (the stop's own time to change, the walk between the two stops), and where nobody changes or no
        # walk leads the change is not offered: GTFS has the more specific rule count. The summary says how many of
        # each a feed has, 0 too. The edges feed has one; here it gets seven more, of which five count.
        import shutil

        more = [
            "SS,SS,S1,S2,,,2,120",  # the stop's own time is 300 s: under
            "SS,SS,S1,S2,,,2,300",  # the same: not under
            "MS,MS,M1,M2,,,2,30",  # no time of its own, so the file's 60 s: under
            "MS,MS,M1,M2,,,2,60",  # the same: not under
            "TB,TC,T1,T2,,,2,270",  # the walk takes 271 s: under
            "TB,TC,T1,T2,,,2,271",  # the same: not under
            "ZB,ZC,Z1,Z2,,,2,90",  # no walk leads from ZB to ZC: not offered
            "HS,HS,,,,,3,",  # nobody changes at HS,
            "HS,HS,H1,H2,,,2,600",  # so this change is not offered
        ]
        with tempfile.TemporaryDirectory() as tmp:
            feed = os.path.join(tmp, "edges")
            shutil.copytree(os.path.join(DATA, "edges"), feed)
            with open(os.path.join(feed, "transfers.txt"), "a") as f:
                f.write("\n".join(more) + "\n")
            r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, os.path.join(tmp, "out.tt")], check=True, capture_output=True, text=True)
            self.assertIn("8 walks, 20 transfer rules", r.stdout)
            self.assertIn(ttpack.UNDER + ": 4\n", r.stdout)
            self.assertIn(ttpack.NOT_OFFERED + ": 2\n", r.stdout)
        # the feeds without such a rule say 0 of each
        for feed in ("tiny", "autumn", "waits"):
            with tempfile.TemporaryDirectory() as tmp:
                self.pack(os.path.join(tmp, "a.tt"), feed)
                self.assertIn(ttpack.UNDER + ": 0\n", self.said)
                self.assertIn(ttpack.NOT_OFFERED + ": 0\n", self.said)

    def test_a_vehicle_that_waits_under_a_bar_is_counted(self):
        # Where a rule says a vehicle waits and a rule that names a ride says no change is possible, of the same two
        # rides, the planner lets the bar hold. GTFS has the more specific of the two count, so where the bar is
        # the less specific that is a departure, and where the two are as specific the feed contradicts itself: the
        # summary counts the waiting rules of each kind, 0 too. The keten feed has neither; here it gets nine rules
        # more, by which three of its waiting rules are under a bar and two beside one.
        import shutil

        more = [
            "QA,QB,Q1,Q2,,,3,",  # line to line, over the wait from Q1a to Q2a: under
            "TA,TB,,,T1a,,3,",  # one trip, over the wait from T1a to T2a: under
            "TS,TT,T2,,,T3a,3,",  # a line and a trip, over the wait from T2b (of line T2) to T3a: under
            "QC,QD,,,Q2b,Q3a,3,",  # both trips, as the wait from Q2b to Q3a: beside
            "WX,WX,,,W6a,W2b,4,",  # one stays seated from W6a to W2b, where the feed has a bar of the same two: beside
            "VC,VD,,,V2a,V3a,3,",  # both trips, where line V3 waits for line V2: the bar is the more specific, GTFS's way
            "WA,WB,W4,W2,,,3,",  # from line W4, which W1a is not of: another ride than the wait from W1a to W2a
            "WS,WT,,,,,3,",  # between the stops for everyone: no bar to the vehicle that waits there
            "RC,RD,R1,,,,3,",  # from line R1, where the wait is from R2b
        ]
        with tempfile.TemporaryDirectory() as tmp:
            feed = os.path.join(tmp, "keten")
            shutil.copytree(os.path.join(DATA, "keten"), feed)
            with open(os.path.join(feed, "transfers.txt"), "a") as f:
                f.write("\n".join(more) + "\n")
            r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, os.path.join(tmp, "out.tt")], check=True, capture_output=True, text=True)
            self.assertIn("30 transfer rules", r.stdout)
            self.assertIn(ttpack.BAR_OVER_WAIT + ": 3\n", r.stdout)
            self.assertIn(ttpack.BAR_AND_WAIT + ": 2\n", r.stdout)
        # every feed written by hand says 0 of each
        for feed in ("tiny", "edges", "autumn", "waits", "keten", "weeks"):
            with tempfile.TemporaryDirectory() as tmp:
                self.pack(os.path.join(tmp, "a.tt"), feed)
                self.assertIn(ttpack.BAR_OVER_WAIT + ": 0\n", self.said)
                self.assertIn(ttpack.BAR_AND_WAIT + ": 0\n", self.said)
        # and the ranks by themselves: a bar counts once for a rule, however many fit it
        none = ttpack.NONE
        line_of = {"a": "L", "b": "L", "x": "M"}
        wait = lambda *names: ("A", "B") + names + (1, none)  # noqa: E731
        bar = lambda *names: ("A", "B") + names + (3, none)  # noqa: E731
        for rules, said in [
            ([wait("L", "M", none, none), bar("L", none, none, none), bar(none, "M", none, none)], (1, 0)),
            ([wait("L", "M", none, none), bar("L", "M", none, none)], (0, 1)),
            ([wait(none, none, "a", none), bar("L", "M", none, none), bar("L", none, none, none)], (1, 0)),
            ([wait(none, "M", "a", none), bar(none, none, "a", none)], (1, 0)),
            ([wait(none, "M", "a", none), bar("L", none, none, "x")], (0, 1)),
            ([wait(none, none, "a", "x"), bar(none, none, "b", "x")], (0, 0)),
            ([wait("L", none, none, none), bar(none, none, "x", none)], (0, 0)),
            ([wait(none, none, none, none), bar("L", "M", none, none)], (0, 0)),
            ([("A", "B", "L", "M", none, none, 4, none), ("A", "C", "L", "M", none, none, 3, none), ("A", "B", "L", "M", none, none, 2, 60)], (0, 0)),
        ]:
            self.assertEqual(ttpack.bars_and_waits(rules, line_of), said, rules)

    def test_where_else_the_rules_are_not_read_as_gtfs_has_them_is_counted(self):
        # Against a rule that recommends a change or gives it a least time, a bar that names a ride holds as it does
        # against a vehicle that waits: whichever of the two is the more specific. A change a rule recommends for a
        # ride is not offered where nobody changes at the stop or no walk leads. A rule of type 1 that names the
        # stops alone holds no vehicle, and type 5 is not read. The summary counts each, 0 too, so that the first
        # feed with one is seen (README, "A vehicle that waits is one vehicle"). The keten feed has none; here it
        # gets seventeen rules more.
        import shutil

        more = [
            "QO,QO,Q1,Q2,,,3,",  # a bar from line to line,
            "QO,QO,,,Q1a,Q2a,0,",  # over a change recommended for two trips of them: under
            "QO,QO,,,Q1a,Q2b,2,90",  # and over a least time for two more: under
            "QZ,QZ,,,Q2a,Q3a,3,",  # a bar for two trips
            "QZ,QZ,,,Q2a,Q3a,0,",  # and the change recommended for the same two: beside
            "RO,RO,,,R1a,R2a,3,",  # a bar for two trips, where their lines' change is recommended:
            "RO,RO,R1,R2,,,0,",  # the bar is the more specific, GTFS's way
            "RZ,RZ,R1,,,,3,",  # a bar from line R1
            "RZ,RZ,R3,R2,,,0,",  # and a change recommended from line R3: another ride
            "WO,WO,,,,,3,",  # nobody changes at WO,
            "WO,WO,W1,W2,,,0,",  # so this change is not offered,
            "WO,WO,,,W1a,W2a,2,",  # nor this one, a least time that gives none
            "WO,WO,,,,,0,",  # (recommended there for everyone: it names no ride, and is not counted)
            "DA,DB,D1,D2,,,0,",  # nor this one: the feed's own bar between DA and DB for everyone took the walk
            "VO,VY,,,,,1,",  # type 1 with the stops alone: no vehicle waits
            "VZ,VZ,,,V1a,V2a,5,",  # staying seated is not possible: not read,
            "VZ,VZ,,,,,5,",  # whatever it names
        ]
        counts = (ttpack.ALLOWED_UNDER_BAR, ttpack.ALLOWED_AND_BAR, ttpack.RECOMMENDED_NOT_OFFERED, ttpack.WAIT_FOR_ALL, ttpack.NOT_SEATED)
        with tempfile.TemporaryDirectory() as tmp:
            feed = os.path.join(tmp, "keten")
            shutil.copytree(os.path.join(DATA, "keten"), feed)
            with open(os.path.join(feed, "transfers.txt"), "a") as f:
                f.write("\n".join(more) + "\n")
            r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, os.path.join(tmp, "out.tt")], check=True, capture_output=True, text=True)
            self.assertIn("38 transfer rules", r.stdout)
            for name, n in zip(counts, (2, 1, 3, 1, 2)):
                self.assertIn(name + ": %d\n" % n, r.stdout)
            # (and what was counted before stays as it was: the least time at WO gives none, so it is not "under")
            for name in (ttpack.UNDER, ttpack.NOT_OFFERED, ttpack.BAR_OVER_WAIT, ttpack.BAR_AND_WAIT):
                self.assertIn(name + ": 0\n", r.stdout)
        # every feed written by hand says 0 of each
        for feed in ("tiny", "edges", "autumn", "waits", "keten", "weeks"):
            with tempfile.TemporaryDirectory() as tmp:
                self.pack(os.path.join(tmp, "a.tt"), feed)
                for name in counts:
                    self.assertIn(name + ": 0\n", self.said, feed)
        # and the ranks by themselves, as for a vehicle that waits
        none = ttpack.NONE
        line_of = {"a": "L", "b": "L", "x": "M"}
        allowed = lambda kind, *names: ("A", "B") + names + (kind, none)  # noqa: E731
        bar = lambda *names: ("A", "B") + names + (3, none)  # noqa: E731
        for rules, said in [
            ([allowed(0, none, none, "a", "x"), bar("L", "M", none, none), bar("L", none, none, none)], (1, 0)),
            ([allowed(2, none, "M", "a", none), bar("L", none, none, "x")], (0, 1)),
            ([allowed(0, "L", "M", none, none), bar(none, none, "a", "x")], (0, 0)),
            ([allowed(0, none, none, none, none), bar("L", "M", none, none)], (0, 0)),
            ([allowed(0, "L", "M", none, none), bar(none, none, none, none)], (0, 0)),
            ([allowed(1, "L", "M", none, none), allowed(4, "L", "M", none, none), allowed(5, "L", "M", none, none), bar("L", none, none, none)], (0, 0)),
            ([allowed(0, "L", "M", none, none), ("A", "C") + ("L", none, none, none, 3, none)], (0, 0)),
        ]:
            self.assertEqual(ttpack.allowed_and_bars(rules, line_of), said, rules)

    def test_a_vehicle_that_waits_over_a_more_specific_rule_is_counted(self):
        # A rule by which a vehicle waits makes it wait though a rule that names more of the same two rides only
        # recommends the change or gives it a least time (types 0 and 2): GTFS has the more specific rule count, and
        # there nothing would wait. The summary counts those waiting rules, and apart the ones beside such a rule
        # as specific, where the feed says two things of one pair; 0 too. The keten feed has neither; here it gets
        # fourteen rules more, by which two wait over a more specific rule and one beside one.
        import shutil

        more = [
            "TO,TO,T1,T2,,,1,",  # line T2 waits for line T1,
            "TO,TO,,,T1a,T2a,0,",  # where the change of two of their trips is only recommended: over
            "TM,TM,T2,,,,4,",  # one stays seated off line T2,
            "TM,TM,T2,T3,,,2,120",  # where into line T3 a least time is given: over
            "TP,TP,,,T2a,T3a,1,",  # T3a waits for T2a
            "TP,TP,,,T2a,T3a,0,",  # and the same two trips' change is recommended: beside
            "TZ,TZ,,,T2b,T3a,1,",  # T3a waits for T2b, and their lines' change is recommended:
            "TZ,TZ,T2,T3,,,0,",  # the waiting rule is the more specific, GTFS's way
            "TQ,TQ,T4,,,,1,",  # whatever leaves waits for line T4,
            "TQ,TQ,,,T5a,T2a,0,",  # and a change from T5a, of another line, is recommended: another ride
            "WN,WN,T1,T2,,,1,",  # line T2 waits for line T1
            "WN,WN,,,,,0,",  # where a change is recommended for everyone: that names no ride
            "LN,LN,L1,L2,,,1,",  # line L2 waits for line L1
            "LN,LN,,,L1a,L2a,3,",  # where two of their trips are barred: a bar, GTFS's way, and counted with the bars
        ]
        counts = (ttpack.WAIT_OVER_PLAIN, ttpack.WAIT_AND_PLAIN)
        with tempfile.TemporaryDirectory() as tmp:
            feed = os.path.join(tmp, "keten")
            shutil.copytree(os.path.join(DATA, "keten"), feed)
            with open(os.path.join(feed, "transfers.txt"), "a") as f:
                f.write("\n".join(more) + "\n")
            r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, os.path.join(tmp, "out.tt")], check=True, capture_output=True, text=True)
            self.assertIn("35 transfer rules", r.stdout)
            self.assertIn(ttpack.WAIT_OVER_PLAIN + ": 2\n", r.stdout)
            self.assertIn(ttpack.WAIT_AND_PLAIN + ": 1\n", r.stdout)
            for name in (ttpack.BAR_OVER_WAIT, ttpack.BAR_AND_WAIT, ttpack.ALLOWED_UNDER_BAR, ttpack.ALLOWED_AND_BAR):
                self.assertIn(name + ": 0\n", r.stdout)
        # every feed written by hand says 0 of each
        for feed in ("tiny", "edges", "autumn", "waits", "keten", "weeks"):
            with tempfile.TemporaryDirectory() as tmp:
                self.pack(os.path.join(tmp, "a.tt"), feed)
                for name in counts:
                    self.assertIn(name + ": 0\n", self.said, feed)
        # and the ranks by themselves: a waiting rule counts once, however many fit it
        none = ttpack.NONE
        line_of = {"a": "L", "b": "L", "x": "M"}
        rule = lambda kind, *names: ("A", "B") + names + (kind, none)  # noqa: E731
        for rules, said in [
            ([rule(1, "L", "M", none, none), rule(0, none, none, "a", "x"), rule(2, none, "M", "b", none)], (1, 0)),
            ([rule(4, "L", none, none, none), rule(2, "L", "M", none, none)], (1, 0)),
            ([rule(1, none, "M", "a", none), rule(0, "L", none, none, "x")], (0, 1)),
            ([rule(1, none, none, "a", "x"), rule(0, "L", "M", none, none)], (0, 0)),
            ([rule(1, "L", "M", none, none), rule(0, none, none, none, none)], (0, 0)),
            ([rule(1, none, none, none, none), rule(0, none, none, "a", "x")], (0, 0)),
            ([rule(1, "L", "M", none, none), rule(3, none, none, "a", "x"), rule(5, none, none, "a", "x"), rule(4, none, none, "a", "x")], (0, 0)),
            ([rule(1, "L", "M", none, none), ("A", "C", none, none, "a", "x", 0, none)], (0, 0)),
        ]:
            self.assertEqual(ttpack.waits_and_plain(rules, line_of), said, rules)

    def test_two_stops_of_one_station_too_far_apart_get_no_walk(self):
        # Two stops of one station are a walk apart for being of one station, but no further apart than the most
        # (1,300 m by the line): a feed's stations are sometimes two places under one name, and a walk of hours
        # "inside the station" then beats the real journey for having fewer rides. The tiny feed's station gets
        # three stops more. A distance's differences round down, so a pair can measure more from one end than from
        # the other, here by a millimetre: the stop to the north is 1,300,000 mm from the station's own place at
        # most (no further apart than the most, so it has its walk, both ways), the one to the south 1,300,000 mm
        # from its own end and 1,300,001 mm from the other (further apart, so it has none, either way: a pair is
        # asked once). The third,
        # to the north-east, is one that the packer's cells of stops near one another reach from the station's
        # place though it is 1,460 m off (so the most is asked wherever a pair is found); and it lies 975,000 mm
        # from the northern stop and 975,002 mm back, a second's difference in the walk, which each way keeps as
        # its own. Each pair of the station's six stops has a walk each way where the two are no further apart
        # than the most, and none where they are; the summary counts the walks left out and names the station
        # with how far apart.
        import shutil
        import struct

        self.assertEqual(ttpack.WALK_STATION_MOST_M, 1300)
        places = {"C1": (520000000, 40999000), "C2": (520001000, 41001000), "X": (520000000, 41000000),
                  "N": (520116911, 41000660), "S": (519883089, 41000700), "O": (520099002, 41140080)}
        mm = lambda a, b: ttpack.metres_mm(*places[a], *places[b])  # noqa: E731
        self.assertEqual((mm("X", "N"), mm("N", "X"), mm("X", "S"), mm("S", "X"), mm("X", "O")), (1299999, 1300000, 1300001, 1300000, 1459963))
        cells = lambda k: (places[k][0] // 50000, places[k][1] // 50000)  # noqa: E731
        self.assertEqual((cells("O")[0] - cells("X")[0], cells("O")[1] - cells("X")[1]), (1, 2))
        near = {(a, b) for a in places for b in places if a != b and max(mm(a, b), mm(b, a)) <= 1300 * 1000}
        self.assertEqual(near, {(a, b) for a, b in [("C1", "C2"), ("C1", "X"), ("C2", "X"), ("X", "N"), ("C2", "N"), ("N", "O")]
                                for a, b in ((a, b), (b, a))})
        with tempfile.TemporaryDirectory() as tmp:
            feed, out = os.path.join(tmp, "tiny"), os.path.join(tmp, "out.tt")
            shutil.copytree(os.path.join(DATA, "tiny"), feed)
            with open(os.path.join(feed, "stops.txt"), "a") as f:
                f.write("N,,Centrum noord,52.0116911,4.1000660,0,ST,,,,\nS,,Centrum zuid,51.9883089,4.1000700,0,ST,,,,\n"
                        "O,,Centrum oost,52.0099002,4.1140080,0,ST,,,,\n")
            r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, out], check=True, capture_output=True, text=True)
            with open(out, "rb") as f:
                b = f.read()
        # the file's stops by their place (X has none of its own and stands at its station's), and its walks
        sections = {b[o:o + 4]: struct.unpack_from("<III", b, o + 4) for o in range(16, 16 + 16 * struct.unpack_from("<I", b, 12)[0], 16)}
        words = lambda tag: struct.unpack_from("<%dI" % (sections[tag][1] // 4), b, sections[tag][0])  # noqa: E731
        stop, first, walk = words(b"STOP"), words(b"XFRI"), words(b"XFER")
        at = {}
        for i in range(len(stop) // 12):
            lat, lon, _, flags = struct.unpack_from("<iiII", b, sections[b"STOP"][0] + 48 * i)
            if flags & 7 == 0:
                at[i] = [k for k, v in places.items() if v == (lat, lon)]
        named = {i: ks[0] for i, ks in at.items() if len(ks) == 1}
        self.assertEqual(sorted(named.values()), sorted(places))
        walks = {(named[i], named[walk[2 * k]]): walk[2 * k + 1] for i in named for k in range(first[i], first[i + 1]) if walk[2 * k] in named}
        self.assertEqual(set(walks), near)
        self.assertEqual((walks[("X", "N")], walks[("N", "X")]), (ttpack.walk_s(1299999), ttpack.walk_s(1300000)))
        self.assertEqual((mm("N", "O"), mm("O", "N")), (975000, 975002))
        self.assertEqual((walks[("N", "O")], walks[("O", "N")]), (1074, 1075))
        self.assertEqual(walks[("C1", "C2")], ttpack.WALK_SAME_STATION_MIN_S)
        # the tiny feed's 8 walks, and six more (N's to C2, to X and to O); the eighteen left out, counted, and
        # their station named with the nearest and the furthest of them
        self.assertIn("14 walks, 2 transfer rules", r.stdout)
        self.assertIn(ttpack.STATION_TOO_FAR + ": 18\n", r.stdout)
        self.assertIn('  left out in the station ST "Centrum": 18 walks, between stops 1301 to 2600 m apart\n', r.stdout)
        self.assertIn("1300 m", ttpack.STATION_TOO_FAR)
        # META says the most beside the radius
        self.assertIn(b"walks=line radius_m=400 station_most_m=1300 same_station_min_s=120 ", b.replace(b"\0", b"="))
        # every feed written by hand says 0, and names no station
        for feed in ("tiny", "edges", "autumn", "waits", "keten", "weeks"):
            with tempfile.TemporaryDirectory() as tmp:
                self.pack(os.path.join(tmp, "a.tt"), feed)
                self.assertIn(ttpack.STATION_TOO_FAR + ": 0\n", self.said, feed)
                self.assertNotIn("left out in the station", self.said, feed)
        # A stop that is nowhere (at 0, 0, and its station too) has no place to measure from: it keeps its two
        # minutes to the station's other stops and back, and is not counted as left out.
        with tempfile.TemporaryDirectory() as tmp:
            feed, out = os.path.join(tmp, "tiny"), os.path.join(tmp, "out.tt")
            shutil.copytree(os.path.join(DATA, "tiny"), feed)
            with open(os.path.join(feed, "stops.txt")) as f:
                text = f.read()
            self.assertEqual(text.count("ST,,Centrum,52.0000,4.1000,1,"), 1)
            with open(os.path.join(feed, "stops.txt"), "w") as f:
                f.write(text.replace("ST,,Centrum,52.0000,4.1000,1,", "ST,,Centrum,0,0,1,"))
            r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, out], check=True, capture_output=True, text=True)
            with open(out, "rb") as f:
                b = f.read()
        sections = {b[o:o + 4]: struct.unpack_from("<III", b, o + 4) for o in range(16, 16 + 16 * struct.unpack_from("<I", b, 12)[0], 16)}
        first, walk = words(b"XFRI"), words(b"XFER")
        named = {}
        for i in range(sections[b"STOP"][1] // 48):
            lat, lon, _, flags = struct.unpack_from("<iiII", b, sections[b"STOP"][0] + 48 * i)
            if flags & 7 == 0 and (flags >> 5 & 3 == 2 or (lat, lon) in (places["C1"], places["C2"])):
                named[i] = "X" if flags >> 5 & 3 == 2 else "C1" if (lat, lon) == places["C1"] else "C2"
                self.assertEqual((lat, lon) == (0, 0), named[i] == "X")
        self.assertEqual(sorted(named.values()), ["C1", "C2", "X"])
        walks = {(named[i], named[walk[2 * k]]): walk[2 * k + 1] for i in named for k in range(first[i], first[i + 1]) if walk[2 * k] in named}
        self.assertEqual(walks, {(a, c): 120 for a in ("C1", "C2", "X") for c in ("C1", "C2", "X") if a != c})
        self.assertIn("8 walks, 2 transfer rules", r.stdout)
        self.assertIn(ttpack.STATION_TOO_FAR + ": 0\n", r.stdout)
        self.assertNotIn("left out in the station", r.stdout)

    def test_a_walk_the_feeds_own_rule_gives_is_not_counted_as_left_out(self):
        # A rule of the feed's for everyone between two stops gives them their walk, also where the two are stops
        # of one station further apart than the most: the feed's word beats a distance. Such a walk is in the
        # file, so the summary does not count it as left out, nor name its station for it. (It did both: the
        # count was taken at the cut, before the rules were read.) The station of the test above, with its three
        # stops more and its eighteen walks left out, and six rules between stops too far apart:
        #   N to S, recommended (type 0): the walk, in the line's seconds (2,764);
        #   S to N, a least time (type 2) of 2,400 s: the walk, in those seconds;
        #   X to O, timed (type 1): the walk (1,579 s);
        #   C1 to S, not possible (type 3): none, as without the rule;
        #   O to S, type 2 with no time: none;
        #   C2 to S, recommended between two trips: none, a rule that names a trip changes no walk.
        # Fifteen walks are left out, and the furthest of them is O to S (2,585 m; N to S was, 2,600 m).
        import shutil
        import struct

        def packed(more_stops, rules):
            with tempfile.TemporaryDirectory() as tmp:
                feed, out = os.path.join(tmp, "tiny"), os.path.join(tmp, "out.tt")
                shutil.copytree(os.path.join(DATA, "tiny"), feed)
                with open(os.path.join(feed, "stops.txt"), "a") as f:
                    f.write(more_stops)
                with open(os.path.join(feed, "transfers.txt"), "a") as f:
                    f.write(rules)
                r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, out], check=True, capture_output=True, text=True)
                with open(out, "rb") as f:
                    b = f.read()
            # the walks between the station's stops, by the stops' places (X stands at its station's)
            sections = {b[o:o + 4]: struct.unpack_from("<III", b, o + 4) for o in range(16, 16 + 16 * struct.unpack_from("<I", b, 12)[0], 16)}
            words = lambda tag: struct.unpack_from("<%dI" % (sections[tag][1] // 4), b, sections[tag][0])  # noqa: E731
            first, walk = words(b"XFRI"), words(b"XFER")
            named = {}
            for i in range(sections[b"STOP"][1] // 48):
                lat, lon, _, flags = struct.unpack_from("<iiII", b, sections[b"STOP"][0] + 48 * i)
                if flags & 7 == 0:
                    named.update({i: k for k, v in places.items() if v == (lat, lon)})
            return r.stdout, {(named[i], named[walk[2 * k]]): walk[2 * k + 1] for i in named for k in range(first[i], first[i + 1]) if walk[2 * k] in named}

        places = {"C1": (520000000, 40999000), "C2": (520001000, 41001000), "X": (520000000, 41000000),
                  "N": (520116911, 41000660), "S": (519883089, 41000700), "O": (520099002, 41140080)}
        mm = lambda a, b: ttpack.metres_mm(*places[a], *places[b])  # noqa: E731
        near = {(a, b) for a in places for b in places if a != b and max(mm(a, b), mm(b, a)) <= 1300 * 1000}
        three = ("N,,Centrum noord,52.0116911,4.1000660,0,ST,,,,\nS,,Centrum zuid,51.9883089,4.1000700,0,ST,,,,\n"
                 "O,,Centrum oost,52.0099002,4.1140080,0,ST,,,,\n")
        said, walks = packed(three, "N,S,,,,,0,\nS,N,,,,,2,2400\nX,O,,,,,1,\nC1,S,,,,,3,\nO,S,,,,,2,\nC2,S,,,T1,U1,0,\n")
        self.assertEqual(len(near), 12)
        self.assertEqual(set(walks), near | {("N", "S"), ("S", "N"), ("X", "O")})
        self.assertEqual((walks[("N", "S")], walks[("S", "N")], walks[("X", "O")]), (2764, 2400, 1579))
        self.assertEqual((ttpack.walk_s(mm("N", "S")), ttpack.walk_s(mm("X", "O"))), (2764, 1579))
        self.assertIn("17 walks, 8 transfer rules", said)
        self.assertIn(ttpack.STATION_TOO_FAR + ": 15\n", said)
        self.assertIn('  left out in the station ST "Centrum": 15 walks, between stops 1301 to 2585 m apart\n', said)
        self.assertEqual(said.count("left out in the station"), 1)
        # (and the change that rule recommends between the two trips is one no walk leads to: counted as that)
        self.assertIn(ttpack.RECOMMENDED_NOT_OFFERED + ": 1\n", said)
        # Where the feed's rules give every such walk, none is left out and no station is named: the southern stop
        # alone, further than the most from each of the station's three, and a rule each way for each.
        said, walks = packed("S,,Centrum zuid,51.9883089,4.1000700,0,ST,,,,\n",
                             "C1,S,,,,,0,\nS,C1,,,,,0,\nC2,S,,,,,2,1500\nS,C2,,,,,2,1500\nX,S,,,,,1,\nS,X,,,,,1,\n")
        self.assertEqual({k: v for k, v in walks.items() if "S" in k},
                         {("C1", "S"): 1413, ("S", "C1"): 1413, ("C2", "S"): 1500, ("S", "C2"): 1500, ("X", "S"): 1413, ("S", "X"): 1412})
        self.assertIn("14 walks, 8 transfer rules", said)
        self.assertIn(ttpack.STATION_TOO_FAR + ": 0\n", said)
        self.assertNotIn("left out in the station", said)
        # and without those rules the six are left out, and the station named
        said, walks = packed("S,,Centrum zuid,51.9883089,4.1000700,0,ST,,,,\n", "")
        self.assertEqual([k for k in walks if "S" in k], [])
        self.assertIn(ttpack.STATION_TOO_FAR + ": 6\n", said)
        self.assertIn('  left out in the station ST "Centrum": 6 walks, between stops 1301 to 1312 m apart\n', said)
        # What is counted is what the file lacks after every rule, in the feed's order, and a walk is in the file
        # whatever its seconds. With the three stops again: a least time of 0 s gives S to N its walk, of 0 s; X
        # to O is given and then barred by a later rule, and is not there; O to X is barred and then given, and
        # is. Sixteen are left out. (Two wrong counts that every test let through: a walk of 0 s taken for none
        # says seventeen, and a pair struck off where a rule gives its walk, whatever follows, fifteen.)
        said, walks = packed(three, "S,N,,,,,2,0\nX,O,,,,,0,\nX,O,,,,,3,\nO,X,,,,,3,\nO,X,,,,,1,\n")
        self.assertEqual(set(walks), near | {("S", "N"), ("O", "X")})
        self.assertEqual((walks[("S", "N")], walks[("O", "X")], ttpack.walk_s(mm("O", "X"))), (0, 1579, 1579))
        self.assertIn("16 walks, 7 transfer rules", said)
        self.assertIn(ttpack.STATION_TOO_FAR + ": 16\n", said)
        self.assertIn('  left out in the station ST "Centrum": 16 walks, between stops 1301 to 2600 m apart\n', said)

    def test_the_days_the_clock_changes(self):
        day = datetime.date
        self.assertEqual(ttpack.odd_days("Europe/Amsterdam", day(2027, 3, 26), 4), [(day(2027, 3, 27), 82800)])
        self.assertEqual(ttpack.odd_days("Europe/Amsterdam", day(2027, 10, 29), 4), [(day(2027, 10, 30), 90000)])
        self.assertEqual(ttpack.odd_days("Europe/Amsterdam", day(2026, 11, 16), 400), [(day(2027, 3, 27), 82800), (day(2027, 10, 30), 90000)])
        self.assertEqual(ttpack.odd_days("UTC", day(2027, 3, 26), 4), [])
        self.assertIsNone(ttpack.odd_days("No/Such_Zone", day(2027, 3, 26), 4))

    def test_a_feed_whose_days_pass_the_planners_two_hours_is_refused(self):
        # The planner reads a day the clock changes on where it is two hours off its 86,400 s at the most, and takes
        # a day further off for a day like any other: every change over that night is then off by the whole
        # difference. And it allows a search two hours for the days it reads, 32 at the most: where they are more
        # than that short together a search can leave out a day that matters, and where they are that long, in one
        # case only (plan.rs, `offsets`: the sentence and its two tests); the packer refuses either way. Either
        # file would open as any other and answer with nothing said, so neither is written,
        # and the refusal names the days. (Of the tz database's 598 timezones, none has had the second since 1970,
        # and twelve the first, three of them since 2000.)
        day = datetime.date
        why = ttpack.days_refused
        self.assertEqual((ttpack.SHIFT_MOST_S, ttpack.DAYS_READ_MOST), (7200, 32))
        # nothing to say: no day; a year's two; two hours either way, to the second; two of an hour the same way;
        # an hour there and back, any number of times
        self.assertIsNone(why([]))
        self.assertIsNone(why([(day(2027, 3, 27), 82800), (day(2027, 10, 30), 90000)]))
        self.assertIsNone(why([(day(2010, 4, 3), 79200)]))
        self.assertIsNone(why([(day(2010, 4, 3), 93600)]))
        self.assertIsNone(why([(day(2027, 3, 1), 82800), (day(2027, 3, 2), 82800)]))
        self.assertIsNone(why([(day(2027, 3, 1), 90000), (day(2027, 3, 31), 90000)]))
        self.assertIsNone(why([(day(2027, 3, 1) + datetime.timedelta(days=i), (82800, 90000)[i % 2]) for i in range(40)]))
        self.assertIsNone(why([(day(2027, 3, 1), 79200), (day(2027, 3, 2), 93600), (day(2027, 3, 3), 79200)]))
        # a day more than two hours off, by a second, by an hour, and a day left out (Apia's 30 December 2011): each named
        self.assertEqual(why([(day(2027, 3, 27), 79199)]),
                         "a day more than two hours off its 86,400 s to the next: 2027-03-27 (79199 s). The planner reads a day the clock "
                         "changes on at two hours off at the most, and would take this for a day like any other, every change over "
                         "that night off by the difference.")
        self.assertIn("to the next: 2027-10-30 (93601 s). The planner", why([(day(2027, 3, 27), 82800), (day(2027, 10, 30), 93601)]))
        self.assertIn("to the next: 2018-10-06 (75600 s), 2019-03-16 (97200 s). The planner",
                      why([(day(2018, 10, 6), 75600), (day(2018, 11, 1), 82800), (day(2019, 3, 16), 97200)]))
        self.assertIn("to the next: 2011-12-30 (0 s). The planner", why([(day(2011, 9, 23), 82800), (day(2011, 12, 30), 0)]))
        # more than two hours together within 32 days in a row: three of an hour the same way, the third on the 32nd
        # day (and not on the 33rd); two that make two hours and a second; an hour and a half twice. The first such
        # days are named, with what they come to.
        self.assertEqual(why([(day(2027, 3, 1), 82800), (day(2027, 3, 16), 82800), (day(2027, 4, 1), 82800)]),
                         "the clock changes by more than two hours together within 32 days in a row: 2027-03-01 (82800 s), 2027-03-16 "
                         "(82800 s), 2027-04-01 (82800 s), 10800 s fewer together. The planner allows a search two hours for the days it "
                         "reads, and one over these days could leave out a day that matters.")
        self.assertIsNone(why([(day(2027, 3, 1), 82800), (day(2027, 3, 16), 82800), (day(2027, 4, 2), 82800)]))
        self.assertIn("in a row: 2027-03-16 (90000 s), 2027-03-17 (90000 s), 2027-04-02 (90000 s), 10800 s more together. The planner",
                      why([(day(2027, 2, 12), 90000), (day(2027, 3, 16), 90000), (day(2027, 3, 17), 90000), (day(2027, 4, 2), 90000)]))
        self.assertIn("in a row: 2027-03-01 (82800 s), 2027-03-02 (82799 s), 7201 s fewer together.", why([(day(2027, 3, 1), 82800), (day(2027, 3, 2), 82799)]))
        self.assertIn("in a row: 2027-03-01 (91800 s), 2027-03-20 (91800 s), 10800 s more together.", why([(day(2027, 3, 1), 91800), (day(2027, 3, 20), 91800)]))
        # (an hour back between two forward is not a run that passes: the three come to an hour)
        self.assertIsNone(why([(day(2027, 3, 1), 82800), (day(2027, 3, 5), 90000), (day(2027, 3, 9), 82800), (day(2027, 3, 13), 90000), (day(2027, 3, 17), 82800)]))
        # What is asked is every run of days from a first one: not what a window's days come to in all, nor the
        # days that go one way alone. Three hours short and then an hour back is refused for the three (a search
        # that ends among them never reads the fourth); an hour back between two pairs of an hour forward is
        # three hours short at the fifth. (Each was written by a wrong version that every test let through.)
        refused = lambda days: why(days) or "written"  # noqa: E731
        self.assertIn("in a row: 2027-03-01 (82800 s), 2027-03-03 (82800 s), 2027-03-05 (82800 s), 10800 s fewer together.",
                      refused([(day(2027, 3, 1), 82800), (day(2027, 3, 3), 82800), (day(2027, 3, 5), 82800), (day(2027, 3, 7), 90000)]))
        self.assertIn("in a row: 2027-03-01 (82800 s), 2027-03-03 (82800 s), 2027-03-05 (90000 s), 2027-03-07 (82800 s), 2027-03-09 (82800 s), "
                      "10800 s fewer together.",
                      refused([(day(2027, 3, 1), 82800), (day(2027, 3, 3), 82800), (day(2027, 3, 5), 90000), (day(2027, 3, 7), 82800), (day(2027, 3, 9), 82800)]))
        # (the same the other way: three hours long, then an hour forward)
        self.assertIn("in a row: 2027-03-01 (90000 s), 2027-03-03 (90000 s), 2027-03-05 (90000 s), 10800 s more together.",
                      refused([(day(2027, 3, 1), 90000), (day(2027, 3, 3), 90000), (day(2027, 3, 5), 90000), (day(2027, 3, 7), 82800)]))
        # (and a day further off than two hours is said first, whatever the days come to together)
        self.assertIn("a day more than two hours off", why([(day(2027, 3, 1), 82800), (day(2027, 3, 2), 82800), (day(2027, 3, 3), 75600)]))

        # A feed of a real such timezone is refused, and nothing is written: Samoa left out 30 December 2011, so the
        # day after the 29th is the 31st, and the service day of the 30th has not a second. With and without --strict.
        def feed(folder, zone, first, last):
            os.mkdir(folder)
            for name, text in (
                ("agency.txt", "agency_id,agency_name,agency_url,agency_timezone\nAA,Aan Zee Vervoer,https://example.org/aa,%s\n" % zone),
                ("routes.txt", "route_id,agency_id,route_short_name,route_long_name,route_type\nR,AA,1,,3\n"),
                ("calendar.txt", "service_id,monday,tuesday,wednesday,thursday,friday,saturday,sunday,start_date,end_date\nWK,1,1,1,1,1,1,1,%s,%s\n" % (first, last)),
                ("trips.txt", "route_id,service_id,trip_id\nR,WK,T\n"),
                ("stops.txt", "stop_id,stop_name,stop_lat,stop_lon\nA,Aan Zee,52.0000,4.0000\nB,Bos,52.0000,4.0500\n"),
                ("stop_times.txt", "trip_id,stop_sequence,stop_id,arrival_time,departure_time\nT,1,A,08:00:00,08:00:00\nT,2,B,08:10:00,08:10:00\n"),
            ):
                with open(os.path.join(folder, name), "w") as f:
                    f.write(text)

        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "out.tt")
            run = lambda name, *more: subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), os.path.join(tmp, name), out, *more], capture_output=True, text=True)
            feed(os.path.join(tmp, "apia"), "Pacific/Apia", "20111226", "20120101")
            for more in ((), ("--strict",)):
                r = run("apia", *more)
                self.assertNotEqual(r.returncode, 0, more)
                self.assertIn("refused: in the feed's timezone Pacific/Apia, a day more than two hours off its 86,400 s to the next: 2011-12-30 (0 s). "
                              "The planner reads", r.stderr)
                self.assertIn("off by the difference. Nothing was written.", r.stderr)
                self.assertEqual(sorted(os.listdir(tmp)), ["apia"])
            # the days before that one are a feed like any other
            r = run("apia", "--days", "4", "--strict")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("kept: 4 days from 2011-12-26", r.stdout)
            self.assertNotIn("the clock changes", r.stdout)
            os.remove(out)
            # and a day two hours off is written as the timezone has it: Bahía de Banderas went from Mountain to Central
            # time on the day its summer time began, 4 April 2010
            feed(os.path.join(tmp, "bahia"), "America/Bahia_Banderas", "20100401", "20100407")
            r = run("bahia", "--strict")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("the clock changes: the day after 2010-04-03 begins 79200 s after it", r.stdout)
            with open(out, "rb") as f:
                self.assertIn(b"odd_days=20100403:79200", f.read().replace(b"\0", b"="))
        # the six feeds written by hand are refused nothing (their kept bytes, above)

    def test_the_cosine_table_is_the_planners(self):
        with open(os.path.join(HERE, "..", "planner", "src", "geo.rs"), encoding="utf-8") as f:
            src = f.read()
        body = re.search(r"COS_TABLE: \[u32; 901\] = \[(.*?)\];", src, re.S).group(1)
        self.assertEqual([int(v) for v in re.findall(r"\d+", body)], ttpack.COS_TABLE)

    def test_what_is_not_read_is_said_and_strictly_refused(self):
        import shutil

        with tempfile.TemporaryDirectory() as tmp:
            feed = os.path.join(tmp, "tiny")  # (the file names its feed by this)
            shutil.copytree(os.path.join(DATA, "tiny"), feed)
            out = os.path.join(tmp, "out.tt")
            run = lambda *more: subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, out, *more], capture_output=True, text=True)
            # an empty table and an empty column lose nothing: said, and no refusal
            with open(os.path.join(feed, "pathways.txt"), "w") as f:
                f.write("pathway_id,from_stop_id,to_stop_id\n")
            with open(os.path.join(feed, "routes.txt")) as f:
                rows = f.read().splitlines()
            with open(os.path.join(feed, "routes.txt"), "w") as f:
                f.write("\n".join([rows[0] + ",network_id"] + [r + "," for r in rows[1:]]) + "\n")
            r = run("--strict")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("empty, so nothing is lost: pathways.txt", r.stdout)
            self.assertIn("empty, so nothing is lost: routes.txt column network_id", r.stdout)
            with open(os.path.join(DATA, "tiny.tt"), "rb") as f, open(out, "rb") as g:
                self.assertEqual(f.read(), g.read())
            os.remove(out)
            # a table with rows, a column with values, a column of stop_times with values: said; strictly, refused
            with open(os.path.join(feed, "pathways.txt"), "a") as f:
                f.write("P1,C1,C2\n")
            with open(os.path.join(feed, "routes.txt"), "w") as f:
                f.write("\n".join([rows[0] + ",network_id"] + [r + ",N" for r in rows[1:]]) + "\n")
            with open(os.path.join(feed, "stop_times.txt")) as f:
                rows = f.read().splitlines()
            with open(os.path.join(feed, "stop_times.txt"), "w") as f:
                f.write("\n".join([rows[0] + ",continuous_pickup"] + [r + ",1" for r in rows[1:3]] + [r + "," for r in rows[3:]]) + "\n")
            r = run()
            self.assertEqual(r.returncode, 0, r.stderr)
            for said in ("NOT READ: pathways.txt (1 rows)", "NOT READ: routes.txt column network_id (3 values)", "NOT READ: stop_times.txt column continuous_pickup (2 values)"):
                self.assertIn(said, r.stdout)
            os.remove(out)
            r = run("--strict")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("refused (--strict)", r.stderr)
            self.assertIn("pathways.txt; routes.txt column network_id; stop_times.txt column continuous_pickup", r.stderr)
            self.assertFalse(os.path.exists(out))
            # trips by headway are refused whatever the mode
            os.remove(os.path.join(feed, "pathways.txt"))
            with open(os.path.join(feed, "frequencies.txt"), "w") as f:
                f.write("trip_id,start_time,end_time,headway_secs\nT1,06:00:00,07:00:00,600\n")
            r = run()
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("frequencies.txt has rows", r.stderr)

    def test_a_feed_of_more_days_than_a_file_holds(self):
        import shutil

        with tempfile.TemporaryDirectory() as tmp:
            feed = os.path.join(tmp, "tiny")
            shutil.copytree(os.path.join(DATA, "tiny"), feed)
            out = os.path.join(tmp, "out.tt")
            run = lambda *more: subprocess.run([sys.executable, "-I", os.path.join(HERE, "ttpack.py"), feed, out, *more], capture_output=True, text=True)
            # the weekdays' service runs on to 1 March 2027: 421 days from the feed's first
            with open(os.path.join(feed, "calendar.txt")) as f:
                text = f.read()
            with open(os.path.join(feed, "calendar.txt"), "w") as f:
                f.write(text.replace("WK,1,1,1,1,1,0,0,20260105,20260111", "WK,1,1,1,1,1,0,0,20260105,20270301"))
            r = run("--strict")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("left out: the feed's days after 2027-02-08 (it has 421 from 2026-01-05; a file holds 400)", r.stdout)
            self.assertIn("kept: 400 days from 2026-01-05", r.stdout)
            # asked for by hand, more days than a file holds is a mistake
            r = run("--days", "401")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("1 to 400 are allowed", r.stderr)

    def test_the_list_of_published_files(self):
        import gzip
        import json

        with tempfile.TemporaryDirectory() as tmp:
            tt, gz, out = os.path.join(DATA, "tiny.tt"), os.path.join(tmp, "tiny.tt.gz"), os.path.join(tmp, "timetable.json")
            with open(tt, "rb") as f, open(gz, "wb") as g:
                g.write(gzip.compress(f.read(), 9, mtime=0))
            lister = [sys.executable, "-I", os.path.join(HERE, "ttlist.py")]
            # nothing published yet: the feed is wanted whole
            self.assertEqual(subprocess.run(lister + ["since", out, "tiny"], capture_output=True, text=True, check=True).stdout, "")
            with open(os.path.join(tmp, "old.json"), "w") as f:
                json.dump({"list": 1, "timetables": [{"id": "zz", "name": "Elsewhere"}, {"id": "tiny", "name": "to be replaced"}]}, f)
            subprocess.run(lister + ["entry", "--id", "tiny", "--name", "Tiny", "--file", tt, "--gz", gz, "--url", "https://example.org/tiny.tt.gz",
                                     "--release", "timetable-20260105", "--feed-url", "https://example.org/gtfs.zip", "--last-modified",
                                     "Mon, 05 Jan 2026 03:00:00 GMT", "--fetched", "2026-01-05T04:00:00Z", "--commit", "abc", "--previous",
                                     os.path.join(tmp, "old.json"), "--out", out], check=True, capture_output=True)
            with open(out) as f:
                data = json.load(f)
            self.assertEqual([e["id"] for e in data["timetables"]], ["tiny", "zz"])
            e = data["timetables"][0]
            self.assertEqual((e["format"], e["first_day"], e["days"], e["last_day"], e["timezone"]), (ttpack.VERSION, "20260105", 7, "20260111", "Europe/Amsterdam"))
            self.assertEqual((e["feed"]["publisher"], e["feed"]["version"], e["feed"]["last_modified"]), ("Atlas tests", "1", "Mon, 05 Jan 2026 03:00:00 GMT"))
            self.assertEqual((e["file"]["name"], e["file"]["bytes"], e["file"]["unpacked"]["bytes"]), ("tiny.tt.gz", os.path.getsize(gz), os.path.getsize(tt)))
            self.assertEqual(len(e["file"]["sha256"]), 64)
            self.assertEqual((e["holds"]["stops"], e["holds"]["trips"], e["holds"]["transfer_rules"]), (10, 10, 2))
            # published by this packer in this format: only a changed feed is wanted
            ask = lambda: subprocess.run(lister + ["since", out, "tiny"], capture_output=True, text=True, check=True).stdout.strip()
            self.assertEqual(ask(), "Mon, 05 Jan 2026 03:00:00 GMT")
            self.assertEqual(subprocess.run(lister + ["since", out, "nl"], capture_output=True, text=True, check=True).stdout, "")
            # by another packer, or with a moment no server would say: whole again
            for change in (lambda e: e["packer"].update(sha256="0" * 64), lambda e: e.update(format=e["format"] + 1),
                           lambda e: e["feed"].update(last_modified='x"; rm -rf /'), lambda e: e.update(packer="none")):
                with open(out) as f:
                    data = json.load(f)
                change(data["timetables"][0])
                with open(os.path.join(tmp, "changed.json"), "w") as f:
                    json.dump(data, f)
                got = subprocess.run(lister + ["since", os.path.join(tmp, "changed.json"), "tiny"], capture_output=True, text=True, check=True).stdout
                self.assertEqual(got, "")
            # a list that is no list: nothing, and no error
            with open(os.path.join(tmp, "bad.json"), "w") as f:
                f.write("<html>not found</html>")
            self.assertEqual(subprocess.run(lister + ["since", os.path.join(tmp, "bad.json"), "tiny"], capture_output=True, text=True, check=True).stdout, "")

    def test_distances_and_walks(self):
        # a tenth of a degree of latitude; the same along the equator; nothing at all
        self.assertEqual(ttpack.metres_mm(520000000, 0, 521000000, 0), 11119500)
        self.assertEqual(ttpack.metres_mm(0, 0, 0, 1000000), 11119500)
        self.assertEqual(ttpack.metres_mm(1, 2, 1, 2), 0)
        # From its other end a pair can measure up to three millimetres more or fewer. The difference north to south
        # rounds down, and the one east to west twice (to millimetres, then by the cosine), so the two sides are up
        # to 1 and 2 mm longer from the end they are negative from: under 2.24 mm on the line, and each distance is
        # rounded to the nearest. (Of three million pairs tried, a fortieth differ by three and none by more.)
        self.assertEqual((ttpack.metres_mm(599560816, 68106871, 599473379, 67746188), ttpack.metres_mm(599473379, 67746188, 599560816, 68106871)),
                         (2234028, 2234025))
        # 100 m on foot: 60 s and 104 s (130 m at 1.25 m/s)
        self.assertEqual(ttpack.walk_s(100000), 164)
        self.assertEqual(ttpack.e7("52.3791283"), 523791283)
        self.assertEqual(ttpack.e7("-0.00000005"), -1)
        self.assertEqual(ttpack.secs("25:10:05"), 90605)
        self.assertIsNone(ttpack.secs(""))


if __name__ == "__main__":
    unittest.main()
