#!/usr/bin/env bash
# smoke.sh <apk dir> <out dir> [<bench apk dir>]: installs the APK on the running emulator, opens Atlas on each screen the
# app lists for CI (MainActivity's "atlas.screen" extra), and keeps a screenshot, the frame timings and any crash per screen.
#
# With the bench APK (the non-debuggable, profileable build with the timings overlay, see app/build.gradle.kts) it then
# measures the engine the way a phone runs it, and keeps what the plan's stage S0 asks for:
#   home.atlasmap.txt                        a table of each run's first frame (the core's first complete picture; the
#                                            time to the frame on screen; CPU at rest; memory peaks), then every run's AtlasMap lines.
#                                            Runs: the debug build at its first launch, then debug and bench, each as
#                                            installed and after `cmd package compile -m speed -f app.atlas`
#   <screen>.<run>.mem.txt                   that run's memory (polled dumpsys meminfo, ART's GC lines, the kernel's
#                                            VmHWM) and, for the home, what the app does at rest after its first frame
#   home.simpleperf.txt                      a simpleperf profile of the bench build's first home frame (ci/perfsplit.py's
#                                            split; Skia's filters and Turbulence were today's map's, which left the phone on 5 November)
#   glcaps.txt                               the device's facts and OpenGL ES capabilities (the glcaps screen)
#   pills-*.png, pills*.txt                  the core's frosted pills (K11b): VK bench's still pills with the core's glass
#                                            and with their tint alone, judged by ci/pillcheck.py; the home on both hosts
#                                            (still pills only: the moving check is the phone's)
#   fade.txt                                 whether this API level's SurfaceView follows the alpha of a layer over it (a
#                                            screen's fade, NavDisplay's): VK bench's fade probe, ci/pillcheck.py fade
#   vkfacts.txt, vkbench.txt, vkguard.txt    the Vulkan core (plan-vector K1, Appendix C): VK facts through the guest's
#                                            Vulkan, VK bench in CI's length (the stand-in in every configuration the
#                                            guest has, both hosts, the app's map at its real views, the pills, the
#                                            colour stage with the app sent to the background and brought back in it;
#                                            then the crash guard's marker gone and VK facts' guard clear), and the
#                                            crash guard's planted crash ending in the honest state on the next launch;
#                                            pymath.txt, the core's numerics on Bionic (K3b), which must read `pymath
#                                            $ATLAS_PYMATH_HASH ok`; sun.txt, the core's sun bits on Bionic (K8), which
#                                            must read `sun $ATLAS_SUN_HASH ok`; fields.txt, the core's noise fields at
#                                            S1 on Bionic (K17a), which must end `hash <h> ok` (each field equal to the
#                                            port's); ground.txt, the ground's stage T on Bionic (K9), which must read
#                                            `ground $ATLAS_GROUND_HASH ok`; twin.txt, the core's twin on Bionic, which
#                                            must read `twin $ATLAS_TWIN_HASH ok`; and in vkfacts.txt the core's shaping held
#                                            to the guest's own (K13), `text.glyphs: <n> runs, <m> glyphs equal
#                                            Android's (rule <rule>)`
#   map.txt, map-away.txt, map-*.png         the map drawn by the core (K11): its first frame from a cleared state and
#                                            warm, a swipe and the rest after it, the Java heap at the canal ring, a jump
#                                            away from the core's tiles (its own cover and the map's line) and back, and
#                                            the honest state under atlas.vk.off
# Each measured run starts from the installed state (`pm clear`, the install's permissions granted again), so earlier
# screens' downloads and kept scenes do not change what the home draws. `run-as` needs a debuggable APK, so the bench
# phase never uses it: the screen list comes from the debug run and the timings from logcat (tag AtlasMap).
#
# Fails (exit 1) on a crash (a native one symbolised with ndk-stack from the APK's own unstripped libraries), "a frame
# failed", "out of memory", "device lost", the emulator gone for 5 minutes ("DEVICE GONE"), a log a check reads not had
# whole ("DUMP FAILED"), a `vk guard` line outside the planted-crash case (a marker the guard
# discarded because its process was stopped, not crashed, `vk guard: … not counted`, is reported, not failed), a guest
# without a Vulkan device, a VK bench that does not finish within 900 s, exceeds configuration C's graphics ceiling,
# lacks a line for a path of the map or the triangle governor's bias 0 on one (world72's bias, whatever it is), loses its
# window in the colour stage for good, leaves the guard's marker behind, has a colour stage that ended early
# (its window or the app not back), a host's window that never came, a colour stage that drew no frames, or one that
# drew none once it went on after the app came back, an app that did not come back to the foreground after the colour
# stage's background step, a pymath line other than `pymath $ATLAS_PYMATH_HASH ok`, a sun line other than
# `sun $ATLAS_SUN_HASH ok`, a fields line other than `fields 1080x2400 cpu <ms> gpu <ms>|off (<why>) hash <h> ok`, a ground line
# other than `ground $ATLAS_GROUND_HASH ok`, a twin line other than `twin $ATLAS_TWIN_HASH ok`, VK facts without
# `text.rounding: floor|round (probe …)` or with a `text.glyphs:` line that is not every glyph equal, a composite check
# apart off the diagonal or not run, VK bench's still pills failing ci/pillcheck.py with the core's glass or passing it
# with their tint alone, (once the map's core draws the home) the home's frosted pills failing
# it or further than MAD 2 from HWUI's on the TextureView, the core's first map frame above §3's emulator limits (3 s
# first, 1.5 s warm), a home that does not rest within 60 s of its first frame, a swipe after which it does not rest
# as the home does or draws again once it has, a Java heap above 96 MB at the canal ring, a jump away from the
# core's tiles and back without its lines, a script of the eight scripts' names without its glyphs, its eight sprites
# handed or six of them drawn, no honest state under atlas.vk.off, or a world that does not come from
# world-latest or draw whole at 25 and 100 km ("WORLD FAILED", world_phase). A frame that never comes is "NO FRAME", a
# warning; a background step the bench ended before is skipped, saying so.
# Environment: ATLAS_SCREENS (the debug loop's screens, default: all), ATLAS_MAP_WAIT (seconds to wait for the home's map),
# ATLAS_IDLE (seconds the home is watched at rest, default 20), ATLAS_BENCH=0 (skip the bench phase), ATLAS_PROFILE=0
# (skip simpleperf), ATLAS_PYMATH_HASH (the numerics hash the host build and the port compute), ATLAS_SUN_HASH (the sun
# bits' hash the host build computes), ATLAS_GROUND_HASH (the ground's stage T hash the host build computes),
# ATLAS_TWIN_HASH (the twin check's hash the host build computes): each as ci/hashes.env holds it, unless the
# environment sets another; ATLAS_PACKS (a folder of render packs put on the device for the debug and bench builds to
# draw: the canal ring, android.yml's apk job's :app:benchTiles, as no APK carries a map), ATLAS_SYMBOLS (a folder that
# holds, at any depth, the builds' unstripped libraries, for native_trace).
# A run in parts, each on an emulator of its own (android.yml's emulator jobs): ATLAS_PHASES, the phases this part runs,
# of "screens vk pills map world truth" (the default, all of them: the debug loop over the screens; VK facts, bench and
# the crash guard; the frosted pills; the map drawn by the core; the world beyond the countries from world-latest; the
# truth phase, which ATLAS_BENCH=0 skips too);
# ATLAS_SCREENS_SKIP, screens another part opens; ATLAS_SCREENS_PART=<k>/<n>, every n-th of the screens left from the
# k-th, in the app's order. The part writes the app's whole list (screens-all.txt), its own screens (screens.txt) and
# its phases (phases.txt), which android.yml's emulator-coverage holds the parts to: each screen and phase once.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
# The hashes the emulator must reproduce, each the host build's: ci/hashes.env's (outside the workflows, so a change of
# the engine's that moves one edits no workflow file), where the environment sets none.
for key in ATLAS_PYMATH_HASH ATLAS_SUN_HASH ATLAS_GROUND_HASH ATLAS_TWIN_HASH; do
  [ -n "${!key:-}" ] || export "$key=$(sed -n "s/^$key=\([0-9a-f]\{16\}\)\$/\1/p" "$HERE/hashes.env")"
done
APK=$(ls "$1"/*.apk | head -1); OUT=$2; mkdir -p "$OUT"
BENCH_APK=""
[ -n "${3:-}" ] && BENCH_APK=$(ls "$3"/*.apk 2>/dev/null | head -1)
PKG=app.atlas
WAIT=${ATLAS_MAP_WAIT:-180}
IDLE=${ATLAS_IDLE:-20}
# `timeout` is coreutils (the CI runner has it); a Mac may not.
LIMIT=""; command -v timeout >/dev/null 2>&1 && LIMIT="timeout 900"
FAIL=0
PHASES=${ATLAS_PHASES:-screens vk pills map world truth}
# Whether this part runs phase $1 (ATLAS_PHASES).
has_phase() { case " $PHASES " in *" $1 "*) return 0 ;; esac; return 1; }

# The device's watchdog. An emulator that dies leaves every later adb call waiting for it ("- waiting for device -") until
# the job's own timeout: on 28 Oct (7f28e5d) it went offline at the walk screen and the job waited 110 minutes. Gone for
# 5 minutes (adbd's own restarts take seconds), the run ends here, failed. Where `timeout` is missing, there is none.
if [ -n "$LIMIT" ]; then
  (
    nap=""; trap 'kill $nap 2>/dev/null; exit 0' TERM
    seen=$SECONDS
    while :; do
      sleep 30 & nap=$!; wait $nap
      # into a file, not a pipe: a process an adb that timed out left behind would hold the pipe open
      timeout 20 adb get-state > "$OUT/.device" 2>/dev/null
      [ "$(cat "$OUT/.device")" = device ] && seen=$SECONDS
      if [ $((SECONDS - seen)) -ge 300 ]; then
        echo "DEVICE GONE: no device for $((SECONDS - seen)) s"; timeout 20 adb devices -l > "$OUT/.device" 2>&1; sed 's/^/  /' "$OUT/.device"
        kill -TERM $$; exit 0
      fi
    done
  ) &
  WATCHDOG=$!
  trap 'kill $WATCHDOG 2>/dev/null' EXIT
fi

# The device dropping off for a moment. On 4 November the emulator's device went offline for a few seconds in the vk
# part of two runs (41746278806 and 41752266121): the commands of those seconds failed at once ("adb: device offline")
# and the run went on without them, so the map's phase failed on lines the app was never launched to log, or read a log
# the drop cut short. adb refuses a command for a device not there before the command reaches it, so such a command is
# run again once the device is back (`adb reconnect offline`, then up to 120 s for it, where `timeout` is there), which
# runs it once; the job's log says so. A device still not there fails the command as before (and the watchdog ends the
# run after 5 minutes). The watchdog's own calls and `$LIMIT adb` run adb itself.
exec 3>&2
adb() {
  local err rc gone
  err=$(mktemp)
  command adb "$@" 2> "$err"; rc=$?
  if [ "$rc" -ne 0 ] && grep -q -E "^(adb|error): (device offline|no devices/emulators found|device '.*' not found|device still connecting)\$" "$err"; then
    gone=$SECONDS
    command adb reconnect offline > /dev/null 2>&1
    if { if [ -n "$LIMIT" ]; then timeout 120 adb wait-for-device 2> /dev/null; else command adb wait-for-device; fi; }; then
      echo "::warning::smoke.sh: adb $* met '$(tail -n 1 "$err")': the device was back $((SECONDS - gone)) s later, and the command ran then" >&3
      command adb "$@" 2> "$err"; rc=$?
    else
      echo "::warning::smoke.sh: adb $* met '$(tail -n 1 "$err")', and the device was not back in $((SECONDS - gone)) s" >&3
    fi
  fi
  cat "$err" >&2; rm -f "$err"
  return $rc
}

# The device's log (`logcat -d` with the arguments $@), whole: on the device the dump ends with a line of its own once
# logcat is done, so one the device's dropping off cut short (run 41752266121's map-transition.txt came empty) is told
# from a whole one and taken again. One not had whole in three tries fails the run ("DUMP FAILED", at the end: this runs
# in the checks' pipelines), since a check of a log cut short could pass for want of the lines it looks for.
logcat_dump() {
  local file try
  file=$(mktemp)
  for try in 1 2 3; do
    adb shell "logcat -d $* && echo atlas-dump-end" | tr -d '\r' > "$file"
    if [ "$(tail -n 1 "$file")" = atlas-dump-end ]; then
      sed '$d' "$file"; rm -f "$file"; return 0
    fi
    echo "::warning::smoke.sh: logcat -d $* came cut short (try $try of 3)" >&3
    sleep 2
  done
  rm -f "$file"
  echo "DUMP FAILED: logcat -d $* not had whole in 3 tries" >&3
  echo "logcat -d $*" >> "$OUT/.dumps-failed"
  return 1
}

# --- helpers ---------------------------------------------------------------------------------------------------------

# Installs APK $1 over what is there, or, signed with another key, in its place.
install_apk() { adb install -r -g "$1" || { adb uninstall $PKG >/dev/null 2>&1; adb install -g "$1"; }; }

# The runtime permissions the install granted (-g); `pm clear` takes them back, and a fresh run grants them again.
PERMS=""
read_perms() { PERMS=$(adb shell dumpsys package $PKG 2>/dev/null | tr -d '\r' | grep -o 'android\.permission\.[A-Z_]*: granted=true' | sed 's/: granted=true//' | sort -u); }
fresh_state() {
  adb shell pm clear $PKG >/dev/null 2>&1
  local p; for p in $PERMS; do adb shell pm grant $PKG "$p" >/dev/null 2>&1; done
}

# The AtlasMap lines logged since marker $1 (threadtime format: date, time, pid, tid, level, tag, message).
since_marker() { logcat_dump -v threadtime -s AtlasMap:I | sed -n "/run-marker $1\$/,\$p"; }
# every tag since the marker (the system's ANR lines are not under AtlasMap)
since_marker_all() { logcat_dump -v threadtime | sed -n "/run-marker $1\$/,\$p"; }

# How many of the core's first complete pictures are logged since marker $1 (one, once it has drawn).
frames_since() { since_marker "$1" | grep -c -e "vk first frame"; }

# Seconds from marker $1 (logged just before the app is started) to the core's first complete picture on screen.
drawn_after() {
  since_marker "$1" | awk 'function t(s,  a) { split(s, a, ":"); return a[1] * 3600 + a[2] * 60 + a[3] }
    NR == 1 { t0 = t($2) } /vk first frame/ { d = t($2) - t0; if (d < 0) d += 86400; printf "%.1f", d; exit }'
}

# The larger of two numbers; a non-number counts as 0.
maxnum() { local a=$1 b=$2; [[ $a =~ ^[0-9]+$ ]] || a=0; [[ $b =~ ^[0-9]+$ ]] || b=0; echo $(( a > b ? a : b )); }

PEAK_PSS=0; PEAK_JAVA=0; PEAK_ALLOC=0; PEAK_NATIVE=0; PEAK_GFX=0
# One look at the app's memory (KB), keeping the peaks. The Dalvik Heap row's Heap Alloc column (next to last) is the
# Java objects alive: what the plan's 384 MB heap budget is about.
mem_poll() {
  local out; out=$(adb shell dumpsys meminfo $PKG 2>/dev/null | tr -d '\r')
  PEAK_PSS=$(maxnum "$PEAK_PSS" "$(echo "$out" | awk '/TOTAL PSS:/ {print $3; exit}')")
  PEAK_JAVA=$(maxnum "$PEAK_JAVA" "$(echo "$out" | awk '/Java Heap:/ {print $3; exit}')")
  PEAK_ALLOC=$(maxnum "$PEAK_ALLOC" "$(echo "$out" | awk '$1 == "Dalvik" && $2 == "Heap" {print $(NF-1); exit}')")
  PEAK_NATIVE=$(maxnum "$PEAK_NATIVE" "$(echo "$out" | awk '/Native Heap:/ {print $3; exit}')")
  PEAK_GFX=$(maxnum "$PEAK_GFX" "$(echo "$out" | awk '/Graphics:/ {print $2; exit}')")
}

# Waits (up to $WAIT seconds) until a frame is drawn since marker $1, polling the memory unless $2 is "quiet" (the
# profile's run, where dumpsys would show up in the samples). Sets FRAME_DONE.
wait_frame() {
  FRAME_DONE=0
  local i
  for i in $(seq 1 $((WAIT / 2))); do
    if [ "$(frames_since "$1")" -gt 0 ]; then FRAME_DONE=1; break; fi
    [ "${2:-}" != quiet ] && [ $((i % 3)) -eq 0 ] && mem_poll
    sleep 2
  done
  [ "${2:-}" != quiet ] && mem_poll
}

# ART's GC lines of process $1: how many, and the largest heap in use after one ("287MB/383MB").
gc_summary() {
  adb logcat -d --pid="$1" 2>/dev/null | tr -d '\r' | grep "GC freed" | grep -o '[0-9]*MB/[0-9]*MB' |
    awk -F'[M/]' '{ n++; if ($1 + 0 > u) { u = $1 + 0; t = $3 + 0 } }
      END { if (n) printf "%d logged GCs; the largest heap in use after one: %d MB of %d MB", n, u, t; else printf "no GC logged" }'
}

# The CPU clock ticks process $1 has used (utime + stime), and each live thread's ("tid|name|ticks").
cpu_ticks() { adb shell cat /proc/"$1"/stat 2>/dev/null | tr -d '\r' | sed 's/.*) //' | awk '{print $12 + $13}'; }
thread_ticks() {
  adb shell "cat /proc/$1/task/*/stat" 2>/dev/null | tr -d '\r' | sed -E 's/^([0-9]+) \((.*)\) (.*)$/\1|\2|\3/' |
    awk -F'|' '{ n = split($3, f, " "); if (n >= 13) print $1 "|" $2 "|" f[12] + f[13] }'
}
CLK_TCK=100

# What the app does with the map at rest: CPU over $IDLE seconds after its first frame (of one core; a map at rest should
# cost next to nothing, and a busy one heats a phone), how many more frames it made, and the busiest threads.
# $1 pid, $2 marker. Sets REST_CPU, REST_FRAMES and REST_LINE.
rest_check() {
  local pid=$1 label=$2 a b f0 f1 busy
  REST_CPU="?"; REST_FRAMES="?"; REST_LINE="at rest: no process"
  [ -n "$pid" ] || return
  f0=$(since_marker "$label" | grep -c 'AtlasMap: vk frame ')
  a=$(cpu_ticks "$pid"); thread_ticks "$pid" > "$OUT/.threads0"
  sleep "$IDLE"
  b=$(cpu_ticks "$pid"); thread_ticks "$pid" > "$OUT/.threads1"
  f1=$(since_marker "$label" | grep -c 'AtlasMap: vk frame ')
  [[ $a =~ ^[0-9]+$ && $b =~ ^[0-9]+$ ]] || { REST_LINE="at rest: the process's CPU time could not be read"; return; }
  REST_CPU=$(awk -v d=$((b - a)) -v hz=$CLK_TCK -v s="$IDLE" 'BEGIN { printf "%.1f%%", 100 * d / hz / s }')
  REST_FRAMES=$((f1 - f0))
  busy=$(awk -F'|' -v hz=$CLK_TCK 'NR == FNR { a[$1] = $3; next } { d = $3 - (($1 in a) ? a[$1] : 0); if (d > 0) printf "%d|%s\n", d * 1000 / hz, $2 }' \
    "$OUT/.threads0" "$OUT/.threads1" | sort -t'|' -k1,1nr | head -5 | awk -F'|' '{ printf "%s%s %d ms", (NR > 1 ? ", " : ""), $2, $1 }')
  REST_LINE="at rest for ${IDLE} s after the first frame: CPU $REST_CPU of one core, $REST_FRAMES more frames made; busiest threads: ${busy:-none}"
  rm -f "$OUT/.threads0" "$OUT/.threads1"
}

# Opens screen $1 as run $2 (such as "bench-speed"), waits for it, and keeps its logcat lines, screenshot and memory: files
# <screen>.<run>.atlasmap.txt, .png, .gfxinfo.txt and (home) .mem.txt. $3 = "fresh" starts from the installed state.
# The home's map is the Westerkerk, drawn by the core from the canal ring put on the device (ATLAS_PACKS): it waits
# until the core's first picture is complete. The logcat marker is "<run>-<screen>", which must be unique to this call.
measure() {
  local s=$1 run=$2 label="$2-$1" pid drawn
  adb shell am force-stop $PKG
  [ "${3:-}" = fresh ] && fresh_state
  adb shell dumpsys gfxinfo $PKG reset >/dev/null 2>&1
  adb shell log -t AtlasMap "run-marker $label"
  PEAK_PSS=0; PEAK_JAVA=0; PEAK_ALLOC=0; PEAK_NATIVE=0; PEAK_GFX=0
  adb shell am start -W -n $PKG/.MainActivity --es atlas.screen "$s" --ez atlas.ci true > "$OUT/$s.start.txt"
  sleep 12
  if [ "$s" = "home" ]; then
    wait_frame "$label"
    [ "$FRAME_DONE" = 1 ] || echo "NO FRAME on $s ($run) within ${WAIT}s"
    sleep 2
    pid=$(adb shell pidof $PKG | tr -d '\r' | awk '{print $1}')
    REST_CPU="-"; REST_FRAMES="-"; REST_LINE=""
    [ "$FRAME_DONE" = 1 ] && rest_check "$pid" "$label"
    drawn=$(drawn_after "$label")
    {
      echo "run: $run, screen: $s, pid: ${pid:-none}"
      echo "summary: drawn_s=${drawn:-none} rest_cpu=$REST_CPU rest_frames=$REST_FRAMES heap_mb=$((PEAK_ALLOC / 1024)) pss_mb=$((PEAK_PSS / 1024)) hwm_mb=$(adb shell cat /proc/${pid:-0}/status 2>/dev/null | awk '/^VmHWM/ {printf "%d", $2 / 1024}')"
      echo "first frame on screen ${drawn:-never} s after the start"
      [ -n "$REST_LINE" ] && echo "$REST_LINE"
      echo "polled peaks (KB, every ~6 s): dalvik heap alloc $PEAK_ALLOC, java heap pss $PEAK_JAVA, native heap pss $PEAK_NATIVE, graphics $PEAK_GFX, total pss $PEAK_PSS"
      [ -n "$pid" ] && echo "ART: $(gc_summary "$pid")"
      [ -n "$pid" ] && adb shell cat /proc/"$pid"/status 2>/dev/null | tr -d '\r' | grep -e '^VmHWM' -e '^VmRSS' -e '^VmSwap' -e '^Threads'
      echo "device heap: heapgrowthlimit $(adb shell getprop dalvik.vm.heapgrowthlimit | tr -d '\r'), heapsize (largeHeap) $(adb shell getprop dalvik.vm.heapsize | tr -d '\r')"
      echo "--- dumpsys meminfo after the frame ---"
      adb shell dumpsys meminfo $PKG 2>/dev/null | tr -d '\r'
    } > "$OUT/$s.$run.mem.txt"
  fi
  since_marker "$label" > "$OUT/$s.$run.atlasmap.txt"
  adb shell am broadcast -a android.intent.action.CLOSE_SYSTEM_DIALOGS >/dev/null 2>&1
  sleep 1
  adb exec-out screencap -p > "$OUT/$s.$run.png"
  adb shell dumpsys gfxinfo $PKG > "$OUT/$s.$run.gfxinfo.txt"
  # The stage fails on a failed frame, an out-of-memory or a crash.
  if grep -q -e "a frame failed" -e "out of memory" -e "device lost" "$OUT/$s.$run.atlasmap.txt"; then
    echo "FRAME FAILED on $s ($run)"; grep -e "a frame failed" -e "out of memory" -e "device lost" "$OUT/$s.$run.atlasmap.txt" | head -3; FAIL=1
  fi
  # The crash guard speaks only when a driver crashed (Appendix C): outside the planted case, a failure. A marker it
  # discarded because its process was stopped (`vk guard: … not counted`; a force-stop between runs) is reported only.
  if grep "AtlasMap: vk guard" "$OUT/$s.$run.atlasmap.txt" | grep -q -v ' not counted$'; then
    echo "VK GUARD on $s ($run)"; grep "AtlasMap: vk guard" "$OUT/$s.$run.atlasmap.txt" | head -3; FAIL=1
  elif grep -q "AtlasMap: vk guard" "$OUT/$s.$run.atlasmap.txt"; then
    echo "vk guard on $s ($run): $(grep -m1 -o 'vk guard: .*' "$OUT/$s.$run.atlasmap.txt")"
  fi
  if logcat_dump -b crash | grep -q "$PKG"; then
    echo "CRASH on $s ($run)"; logcat_dump -b crash > "$OUT/$s.$run.crash.txt"; FAIL=1
    native_trace "$OUT/$s.$run.crash.txt" "$OUT/$s.$run.native.txt"
    adb logcat -c
  fi
  # An ANR (the main thread held for 5 s) fails the stage too, with the main thread's stack from /data/anr (root on the
  # Google APIs image), so the cause is in the artifacts.
  if since_marker_all "$label" | grep -q "ANR in $PKG"; then
    echo "ANR on $s ($run)"; FAIL=1
    adb root >/dev/null 2>&1; adb wait-for-device
    adb shell 'ls -t /data/anr/ 2>/dev/null | head -1' | tr -d '\r' | while read f; do
      [ -n "$f" ] && adb shell "cat /data/anr/$f" > "$OUT/$s.$run.anr.txt" 2>/dev/null
    done
    [ -s "$OUT/$s.$run.anr.txt" ] && sed -n '/"main"/,/^$/p' "$OUT/$s.$run.anr.txt" | head -40
  fi
}

# A native crash's trace (a tombstone in the crash buffer, $1), symbolised by the NDK's ndk-stack into $2; nothing when
# the crash was Java's. The symbols are the unstripped libraries' in ATLAS_SYMBOLS (the APKs' own are stripped), in a
# folder of the trace's own: those whose build ID a frame names (debug's or bench's), each under its own name, as not
# every ndk-stack looks for another. NDK 30's goes by the build ID whatever a file is called; the one run here is the
# runner image's newest, whose version no log of ours says (ubuntu-26.04, 20261129.15.1). Where the trace names none of
# them, or there is no readelf, every one of them, numbered; without any, the debug APK's, which name little.
native_trace() {
  grep -q -e "Fatal signal" -e "backtrace:" "$1" 2>/dev/null || return 0
  echo "NATIVE CRASH: $(grep -m1 -o 'Fatal signal [^,]*' "$1")"
  local ndk=${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}} abi dir kept="" readelf so id n=0
  abi=$(adb shell getprop ro.product.cpu.abi | tr -d '\r')
  dir="$OUT/.symbols/$(basename "$2" .txt)"
  mkdir -p "$dir"
  [ ! -d "${ATLAS_SYMBOLS:-}" ] || kept=$(find "$(cd "$ATLAS_SYMBOLS" && pwd)" -path "*/$abi/*.so")
  readelf=$(ls "$ndk"/toolchains/llvm/prebuilt/*/bin/llvm-readelf 2>/dev/null | head -1)
  [ -n "$readelf" ] || readelf=$(command -v readelf)
  if [ -n "$kept" ] && [ -n "$readelf" ]; then
    while read -r so; do
      id=$("$readelf" -n "$so" 2>/dev/null | sed -n 's/^ *Build ID: //p')
      [ -n "$id" ] && grep -q "BuildId: $id" "$1" && ln -sf "$so" "$dir/${so##*/}"
    done <<< "$kept"
  fi
  if [ -n "$kept" ] && [ -z "$(ls "$dir")" ]; then
    while read -r so; do n=$((n + 1)); ln -sf "$so" "$dir/$n-${so##*/}"; done <<< "$kept"
  fi
  [ -n "$(ls "$dir")" ] || unzip -q -o -j "$APK" "lib/$abi/*.so" -d "$dir" 2>/dev/null
  if [ -n "$ndk" ] && [ -x "$ndk/ndk-stack" ]; then
    "$ndk/ndk-stack" -sym "$dir" -i "$1" > "$2" 2>&1 && sed -n '1,40p' "$2"
  else
    echo "  (no ndk-stack: the raw backtrace is in $1)"
  fi
}

# Waits up to $2 seconds for a line matching $3 among the AtlasMap lines since marker $1; 0 when it came.
wait_line() {
  local i
  for i in $(seq 1 "$2"); do since_marker "$1" | grep -q -e "$3" && return 0; sleep 1; done
  return 1
}

# Whether the core's map rests since marker $1 (its `vk frame` lines, under atlas.vk.ci): no frame for $2 s, waiting at
# most $3 s.
vk_rest() {
  local n m waited=0
  n=$(since_marker "$1" | grep -c 'AtlasMap: vk frame ')
  while [ "$waited" -lt "$3" ]; do
    sleep "$2"
    waited=$((waited + $2))
    m=$(since_marker "$1" | grep -c 'AtlasMap: vk frame ')
    [ "$m" -eq "$n" ] && return 0
    n=$m
  done
  return 1
}

# The time of the core's last three frames since marker $1, the median, ms: each `vk frame` line's CPU or GPU time, the
# longer (the emulator's frame is lavapipe's GPU time, on the CPU; the frames before a complete picture draw less).
vk_frame_ms() {
  since_marker "$1" | grep 'AtlasMap: vk frame ' | tail -3 | awk '{ c = $(NF - 2) + 0; g = $NF + 0; print (g > c ? g : c) }' |
    sort -n | awk '{ v[NR] = $1 } END { printf "%d", NR ? v[int((NR + 1) / 2)] : 0 }'
}

# Seconds from the AtlasMap line that ends in $2 (since marker $1) to the core's last frame after it; 0.0 where none came.
vk_last_after() {
  since_marker "$1" | awk -v mark="$2" 'function t(s,  a) { split(s, a, ":"); return a[1] * 3600 + a[2] * 60 + a[3] }
    !on && index($0, "AtlasMap: " mark) && substr($0, length($0) - length(mark) + 1) == mark { t0 = t($2); on = 1; next }
    on && /AtlasMap: vk frame / { last = t($2) - t0; if (last < 0) last += 86400 }
    END { printf "%.1f", last + 0 }'
}

# --- the debug loop: every screen, at the debug build's first launch ---------------------------------------------------

adb wait-for-device
# The emulator's own launcher sometimes stalls under the software GPU; its "isn't responding" dialog is not Atlas's.
adb shell settings put global hide_error_dialogs 1 >/dev/null 2>&1
adb shell settings put global anr_show_background 0 >/dev/null 2>&1
# A long run writes more than the default log buffer holds.
adb logcat -G 16M >/dev/null 2>&1
install_apk "$APK" || exit 1
# The map the runs draw at the Westerkerk home (the home's frames, VK bench's map): the APK carries none (ENGINE.md
# step 3, one pack per country) and CI's run builds no windows, so the canal ring goes where the debug and bench builds
# list render packs for the map (MainActivity.BENCH_PACKS), which neither a reinstall nor `pm clear` empties.
if [ -n "${ATLAS_PACKS:-}" ] && ls "$ATLAS_PACKS"/*.atlas > /dev/null 2>&1; then
  adb shell mkdir -p /data/local/tmp/atlas
  adb push "$ATLAS_PACKS"/*.atlas /data/local/tmp/atlas/ > /dev/null
  adb shell chmod 755 /data/local/tmp/atlas
  adb shell chmod 644 '/data/local/tmp/atlas/*.atlas'
  echo "Packs for the map: $(adb shell ls -l /data/local/tmp/atlas | tr -d '\r' | awk 'NF > 4 { printf "%s (%s bytes) ", $NF, $5 }')"
else
  echo "WARNING: no packs for the map (ATLAS_PACKS): the home and VK bench's map have nothing to draw"
fi
adb logcat -c
CLK_TCK=$(adb shell getconf CLK_TCK 2>/dev/null | tr -d '\r'); [[ $CLK_TCK =~ ^[0-9]+$ ]] || CLK_TCK=100
APP_SCREENS=$(adb shell am start -W -n $PKG/.MainActivity --es atlas.screen list >/dev/null 2>&1; sleep 6; adb shell run-as $PKG cat files/ci_screens.txt 2>/dev/null | tr -d '\r')
# The list run leaves its process behind (it finishes during the splash screen); a first launch starts a fresh one.
adb shell am force-stop $PKG
[ -n "$APP_SCREENS" ] || APP_SCREENS="home"
# shellcheck disable=SC2086
printf '%s\n' $APP_SCREENS > "$OUT/screens-all.txt"
SCREENS=$APP_SCREENS
# A run by hand may name its own screens; a part leaves out those another opens, and takes its share of the rest.
[ -n "${ATLAS_SCREENS:-}" ] && SCREENS="$ATLAS_SCREENS"
if [ -n "${ATLAS_SCREENS_SKIP:-}" ]; then
  # shellcheck disable=SC2086
  SCREENS=$(printf '%s\n' $SCREENS | grep -v -x -F -f <(printf '%s\n' $ATLAS_SCREENS_SKIP) | tr '\n' ' ')
fi
if [ -n "${ATLAS_SCREENS_PART:-}" ]; then
  # shellcheck disable=SC2086
  SCREENS=$(printf '%s\n' $SCREENS | awk -v k="${ATLAS_SCREENS_PART%/*}" -v n="${ATLAS_SCREENS_PART#*/}" '(NR - k) % n == 0' | tr '\n' ' ')
fi
has_phase screens || SCREENS=""
# shellcheck disable=SC2086
printf '%s\n' $SCREENS | grep . > "$OUT/screens.txt"
# shellcheck disable=SC2086
printf '%s\n' $PHASES | grep . > "$OUT/phases.txt"
echo "Phases: $PHASES"
echo "Screens: $SCREENS ($(grep -c . "$OUT/screens.txt") of the app's $(grep -c . "$OUT/screens-all.txt"))"

for s in $SCREENS; do
  measure "$s" debug-first
  # Per screen, as before: the lines, the screenshot, the gfxinfo (the home also keeps the run's own files).
  cp "$OUT/$s.debug-first.atlasmap.txt" "$OUT/$s.atlasmap.txt"
  mv "$OUT/$s.debug-first.png" "$OUT/$s.png"
  mv "$OUT/$s.debug-first.gfxinfo.txt" "$OUT/$s.gfxinfo.txt"
  [ -f "$OUT/$s.debug-first.crash.txt" ] && mv "$OUT/$s.debug-first.crash.txt" "$OUT/$s.crash.txt"
  if [ "$s" != home ]; then rm -f "$OUT/$s.debug-first.atlasmap.txt"; fi
done
adb logcat -d > "$OUT/logcat.txt"

# --- the Vulkan core: VK facts, VK bench, the crash guard (plan-vector K1, Appendix C) --------------------------------

# A launch of the core's screens: $1 the marker, then the activity's extras.
vk_launch() {
  local label=$1; shift
  adb shell am force-stop $PKG
  adb shell log -t AtlasMap "run-marker $label"
  adb shell am start -W -n $PKG/.MainActivity "$@" > /dev/null
}

# The crash buffer after a run: a crash fails (and is symbolised), unless $2 says it was planted.
vk_crashes() {
  if logcat_dump -b crash | grep -q "$PKG"; then
    logcat_dump -b crash > "$OUT/$1.crash.txt"
    if [ "${2:-}" = planted ]; then
      echo "planted crash ($1): $(grep -m1 -o 'Abort message: .*' "$OUT/$1.crash.txt" || echo 'the process died')"
    else
      echo "CRASH on $1"; FAIL=1
      native_trace "$OUT/$1.crash.txt" "$OUT/$1.native.txt"
    fi
    adb logcat -b crash -c
  fi
}

# An ANR of the app since marker $1 fails (the system's lines are not under AtlasMap).
vk_anr() {
  if since_marker_all "$1" | grep -q "ANR in $PKG"; then
    echo "ANR on $1"; since_marker_all "$1" | grep -A3 "ANR in $PKG" | head -8; FAIL=1
  fi
}

# During VK bench's colour stage (marker $1): the app to the background and back, as an app switch does. VK bench
# pauses as the app goes (the core leaves the colour stage and draws nothing, so no crash-guard marker stays on disk for
# a process the system may freeze and kill), its colour stage waits for the app (or, on Android 13 and older, for the
# SurfaceView's window, which goes with it), and the bench must go on to its end with nothing left on the guard's disk.
# The app goes once the stage draws (a `vk frame` line after the first configuration the stage set up, its `vk config`:
# the frame loop draws the last step's frame on until then), so that it goes in the middle of a step; where the colour
# stage never begins, or the bench is done before the app can go (CI's cells are short, and where the driver refuses 10
# bits the stage is a few seconds long), the step is skipped, saying so.
vk_background() {
  local label=$1 line i out resumed
  for i in $(seq 1 840); do
    since_marker "$label" | grep -q -e 'vkbench colour stage: ' -e 'vkbench done' && break
    sleep 1
  done
  if ! since_marker "$label" | grep -q 'vkbench colour stage: '; then
    echo "VK BENCH: no colour stage began (the bench ended first, or not within 840 s); the app was not sent to the background"
    return
  fi
  line=$(since_marker "$label" | grep -m1 -o 'vkbench colour stage: .*')
  echo "vk background: $line"
  for i in $(seq 1 120); do
    since_marker "$label" | awk '/AtlasMap: vkbench colour stage: /{s=1} s && /AtlasMap: vk config /{c=1}
      c && /AtlasMap: vk frame /{f=1} /AtlasMap: vkbench done/{f=1} END{exit !f}' && break
    sleep 0.5
  done
  if since_marker "$label" | grep -q 'vkbench done'; then
    echo "VK BENCH: the bench was done before its colour stage could be sent to the background; the background step is skipped"
    return
  fi
  adb shell input keyevent KEYCODE_HOME
  adb shell log -t AtlasMap "vk background: the app was sent to the background in the colour stage"
  sleep 4
  # The task's own intent again (no extras, the same filter as its root): Android brings the task back as it was. -W
  # waits for its launch, and the activity resumed then must be the app's.
  out=$(adb shell am start -W -n $PKG/.MainActivity 2>&1 | tr -d '\r')
  resumed=$(adb shell dumpsys activity activities 2>/dev/null | tr -d '\r' |
    grep -E 'topResumedActivity|ResumedActivity:|Resumed: ' | head -3)
  if echo "$resumed" | grep -q "$PKG/"; then
    adb shell log -t AtlasMap "vk background: the app came back"
    echo "vk background: the app came back ($(echo "$out" | grep -m1 -E '^(Status|LaunchState):' || echo 'am start -W said nothing'))"
  else
    echo "VK BENCH FAILED: the app did not come back to the foreground after the colour stage's background step"
    echo "  resumed: ${resumed:-none}"; echo "$out" | head -5 | sed 's/^/  am start: /'; FAIL=1
  fi
}

vk_phase() {
  # VK facts through the guest's Vulkan (the emulator's lavapipe): there must be a device.
  fresh_state
  vk_launch vkfacts --es atlas.screen vkfacts
  wait_line vkfacts 120 "vkfacts done" || echo "VK FACTS: no 'vkfacts done' within 120 s"
  since_marker vkfacts | grep "AtlasMap: vkfacts " | sed 's/.*AtlasMap: vkfacts //' | grep -v '^done$' > "$OUT/vkfacts.txt"
  adb exec-out screencap -p > "$OUT/vkfacts.png"
  if ! grep -q '^gpu: ' "$OUT/vkfacts.txt"; then
    echo "VK FACTS FAILED: the emulator's guest has no Vulkan device the core can run on"
    grep -e '^vulkan\.' -e '^guard' "$OUT/vkfacts.txt" | head -5; FAIL=1
  fi
  grep -E '^(gpu|api|driver|tiler|lazily\.allocated\.(memory|samples)|config|route|composite|colour|colour\.stage|colour\.formats|configs\.available|feature\.shader(Float|Int)64|profiles|surface\.(usage|present\.modes|formats)|android\.screen\.colour|core\.build):' "$OUT/vkfacts.txt"
  # The frame's colour on the guest's surface (plan-vector D5, "Colour depth"): VK facts names it, from the surface, and
  # what VK bench's colour stage would draw (10 bits, off after a crash in it, or none).
  grep -q -E '^colour: [A-Za-z0-9]+ \(' "$OUT/vkfacts.txt" || { echo "VK FACTS FAILED: no 'colour:' line"; FAIL=1; }
  # VK facts' composite check (frame/CompositeCheck.hpp): the composite's resolve form against its direct form, behind
  # the crash guard's checks stage. Alike, or apart on the diagonal alone (a driver that clips the full-screen
  # triangle, as the hosts' lavapipe does: the check's planted failure; the guest draws the direct form anyway, not
  # being a tiler); apart off the diagonal, off, not run, unavailable or no line fails.
  grep -E '^composite\.check: ' "$OUT/vkfacts.txt" || true
  if ! grep -q -E '^composite\.check: the resolve form (draws as the direct form|differs on [0-9]+ pixels, all on the diagonal: the driver clips the full-screen triangle) \(' "$OUT/vkfacts.txt"; then
    echo "COMPOSITE CHECK FAILED: VK facts' composite check found the resolve form apart off the diagonal, or did not run"; FAIL=1
  fi
  grep -q -E '^colour\.stage: (rgb10a2|bgr10a2|off|none) \(' "$OUT/vkfacts.txt" || { echo "VK FACTS FAILED: no 'colour.stage:' line"; FAIL=1; }
  # The core's numerics on Bionic (K3b's acceptance, L0 d): VK facts logs `pymath <hash> ok`, and the hash must be
  # the one the host build and the port compute (ATLAS_PYMATH_HASH, from ci/hashes.env).
  since_marker vkfacts | grep -o 'AtlasMap: pymath .*' | sed 's/AtlasMap: //' | tr -d '\r' | head -1 > "$OUT/pymath.txt"
  echo "pymath: $(cat "$OUT/pymath.txt")"
  if [ -z "${ATLAS_PYMATH_HASH:-}" ]; then
    echo "PYMATH FAILED: ATLAS_PYMATH_HASH is not set (ci/hashes.env holds the expected hash)"; FAIL=1
  elif ! grep -qx "pymath $ATLAS_PYMATH_HASH ok" "$OUT/pymath.txt"; then
    echo "PYMATH FAILED: the emulator's numerics read '$(cat "$OUT/pymath.txt")', not 'pymath $ATLAS_PYMATH_HASH ok'"; FAIL=1
  fi
  # The core's sun bits on Bionic (K8's acceptance): VK facts logs `sun <hash> ok` over the bundled Westerkerk's every
  # sample and ground shadow at its sunny moment, and the hash must be the host build's (ATLAS_SUN_HASH, from ci/hashes.env).
  since_marker vkfacts | grep -o 'AtlasMap: sun .*' | sed 's/AtlasMap: //' | tr -d '\r' | head -1 > "$OUT/sun.txt"
  echo "sun: $(cat "$OUT/sun.txt")"
  if [ -z "${ATLAS_SUN_HASH:-}" ]; then
    echo "SUN FAILED: ATLAS_SUN_HASH is not set (ci/hashes.env holds the expected hash)"; FAIL=1
  elif ! grep -qx "sun $ATLAS_SUN_HASH ok" "$OUT/sun.txt"; then
    echo "SUN FAILED: the emulator's sun bits read '$(cat "$OUT/sun.txt")', not 'sun $ATLAS_SUN_HASH ok'"; FAIL=1
  fi
  # The core's noise fields on Bionic (K17a's acceptance): VK facts logs `fields 1080x2400 cpu <ms> gpu <gpu> hash <h>
  # ok`, the eight screen-wide fields at S1 each equal to the port's (fields.inc's hashes, which the host build's tests
  # hold), on the core's device: <gpu> is the GPU's milliseconds where it made them too, every byte the CPU's (a
  # difference ends the line `FAIL gpu <field> …`), or `off (<why>)` where the device takes the CPU's (the emulator's
  # lavapipe: `off (a CPU implementation)`).
  since_marker vkfacts | grep -o 'AtlasMap: fields .*' | sed 's/AtlasMap: //' | tr -d '\r' | head -1 > "$OUT/fields.txt"
  echo "fields: $(cat "$OUT/fields.txt")"
  if ! grep -qE '^fields 1080x2400 cpu [0-9]+ gpu ([0-9]+|off \(.+\)) hash [0-9a-f]{16} ok$' "$OUT/fields.txt"; then
    echo "FIELDS FAILED: the emulator's noise fields read '$(cat "$OUT/fields.txt")', not 'fields 1080x2400 cpu <ms> gpu <ms>|off (<why>) hash <h> ok'"; FAIL=1
  fi
  # The ground's stage T on Bionic (K9's, D16's L0 c): VK facts logs `ground <hash> ok` over the bundled Westerkerk's
  # every tile built and packed for the GPU, and the hash must be the host build's (ATLAS_GROUND_HASH, from ci/hashes.env).
  since_marker vkfacts | grep -o 'AtlasMap: ground .*' | sed 's/AtlasMap: //' | tr -d '\r' | head -1 > "$OUT/ground.txt"
  echo "ground: $(cat "$OUT/ground.txt")"
  if [ -z "${ATLAS_GROUND_HASH:-}" ]; then
    echo "GROUND FAILED: ATLAS_GROUND_HASH is not set (ci/hashes.env holds the expected hash)"; FAIL=1
  elif ! grep -qx "ground $ATLAS_GROUND_HASH ok" "$OUT/ground.txt"; then
    echo "GROUND FAILED: the emulator's ground reads '$(cat "$OUT/ground.txt")', not 'ground $ATLAS_GROUND_HASH ok'"; FAIL=1
  fi
  # The core's twin on Bionic (ENGINE.md's checks: VK facts' hash lines): VK facts logs `twin <hash> ok`, the app's frame
  # over the bundled Westerkerk at the engine references' home emitted without drawing (frame/TwinCheck.hpp), and the
  # hash must be the host build's (ATLAS_TWIN_HASH, from ci/hashes.env).
  since_marker vkfacts | grep -o 'AtlasMap: twin .*' | sed 's/AtlasMap: //' | tr -d '\r' | head -1 > "$OUT/twin.txt"
  echo "twin: $(cat "$OUT/twin.txt")"
  if [ -z "${ATLAS_TWIN_HASH:-}" ]; then
    echo "TWIN FAILED: ATLAS_TWIN_HASH is not set (ci/hashes.env holds the expected hash)"; FAIL=1
  elif ! grep -qx "twin $ATLAS_TWIN_HASH ok" "$OUT/twin.txt"; then
    echo "TWIN FAILED: the emulator's twin reads '$(cat "$OUT/twin.txt")', not 'twin $ATLAS_TWIN_HASH ok'"; FAIL=1
  fi
  # The core's text on the guest (K13's acceptance): VK facts logs the kerning rule the guest's own Paint shows
  # (`text.rounding: floor|round (probe …)`), then the core's shaping of the canal names, runway designators and
  # kerning pairs held glyph for glyph to the guest's TextRunShaper under that rule (`text.glyphs: …`).
  grep -E '^text\.(rounding|glyphs): ' "$OUT/vkfacts.txt" || true
  grep -q -E '^text\.rounding: (floor|round) \(probe ' "$OUT/vkfacts.txt" || { echo "TEXT FAILED: no 'text.rounding:' line"; FAIL=1; }
  if ! grep -q -E "^text\.glyphs: [0-9]+ runs, [0-9]+ glyphs equal Android's \(rule (floor|round)\)" "$OUT/vkfacts.txt"; then
    echo "TEXT FAILED: the guest's glyph check read '$(grep -m1 '^text\.glyphs:' "$OUT/vkfacts.txt" || echo nothing)'"; FAIL=1
  fi
  vk_crashes vkfacts

  # VK bench in CI's length: every configuration the guest has, both hosts with the pills, the app's map at its real
  # views, the real map's lap in its three setups (vk/MapBench.kt: about 3 to 6 minutes on the emulator), the pills
  # moving, then the colour stage, with the app sent to the background and brought back in it (the colour stage runs at
  # 8 bits alone, saying so, where the guest's surface offers no 10 bits). 900 s in all, the colour stage's wait
  # included.
  vk_launch vkbench --es atlas.screen vkbench --es atlas.vk.bench ci --ez atlas.vk.ci true
  local done_ok=1 bench_start=$SECONDS left
  vk_background vkbench
  left=$((900 - (SECONDS - bench_start))); [ "$left" -gt 0 ] || left=1
  wait_line vkbench "$left" "vkbench done" || { echo "VK BENCH FAILED: no 'vkbench done' within 900 s"; FAIL=1; done_ok=0; }
  since_marker vkbench | grep -E 'AtlasMap: (vkbench|vkfacts|vk config|vk path|vk surface|vk window|vk frame|vk guard|vk background|a0 |a frame failed|device lost)' |
    sed 's/.*AtlasMap: //' > "$OUT/vkbench.txt"
  adb exec-out screencap -p > "$OUT/vkbench.png"
  if [ "$done_ok" = 1 ]; then
    grep -e '^vkbench ' -e '^a0 ' "$OUT/vkbench.txt" | grep -v '^vkbench soak' | head -60
    grep -q '^vk config C ' "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: configuration C never took effect (no 'vk config C' line)"; FAIL=1; }
    grep -q '^vkbench board C ' "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: no line for configuration C at the board's view"; FAIL=1; }
    # The colour stage, after every 8-bit run: the 10-bit frame timed against the 8-bit one beside it, or why it does
    # not run (no 10 bits offered, or off after a crash in it).
    grep -q '^vkbench colour' "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: no 'vkbench colour' line"; FAIL=1; }
    grep -q -e '^a frame failed' -e '^device lost' "$OUT/vkbench.txt" && { echo "VK BENCH FAILED: a frame failed"; FAIL=1; }
    # The app's map at its real views (ENGINE.md step 2: VK bench runs the real paths): its first picture complete, and
    # a line for each path (the guest's software Vulkan is far slower than a phone: the numbers are the phone's to judge).
    # VK bench waits for each picture while the map makes progress toward it (VkBench.PictureWait), not a fixed 60 s: on
    # the slow runners lavapipe's first compiles of the map's shaders hold its first frames over the tiles 16 to 43 s.
    grep '^vkbench map' "$OUT/vkbench.txt" || true
    grep -q '^vkbench map first picture: complete after ' "$OUT/vkbench.txt" ||
      { echo "VK BENCH FAILED: the map's first picture was not complete (no 'vkbench map first picture: complete after' line)"; FAIL=1; }
    for p in 'home still' 'home orbit' 'home pan' 'home pinch' 'board orbit' 'pitch70 orbit' 'world72 orbit'; do
      grep -q "^vkbench map $p: p50 " "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: no line for the map's $p"; FAIL=1; }
    done
    # The real map (vk/MapBench.kt: the phone's numbers over the map the app draws for the user, the table the phone
    # sends back): its lap in each of the four setups (full, full with the Fast refresh off, without the sun and effects,
    # flat through the core's pass switch), each at rest and split by pass at the street, and its table, so that an alpha never ships one that does
    # not run. The emulator draws the canal ring alone and fetches nothing; its numbers prove nothing else.
    grep -e '^vkbench real' -e '^vkbench table: ' "$OUT/vkbench.txt" || true
    for s in full full60 nosun flat; do
      grep -q "^vkbench real $s lap: p50 " "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: no line for the real map's $s lap"; FAIL=1; }
      grep -q "^vkbench real $s rest: frames " "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: no line for the real map's $s setup at rest"; FAIL=1; }
    done
    for s in full nosun flat; do # full60's frames are full's: no split of its own
      grep -q "^vkbench real $s passes at street: every " "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: no split by pass for the real map's $s setup"; FAIL=1; }
    done
    # each setup's lap drew frames, and the core took every setup's passes
    awk '/^vkbench real (full|full60|nosun|flat) lap: p50 / { for (i = 1; i < NF; i++) if ($i == "frames" && $(i + 1) + 0 == 0) { print; bad = 1 } }
         END { exit bad }' "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: a setup's lap of the real map drew no frame"; FAIL=1; }
    grep -q '^vkbench real [a-z0-9]*: the passes not set' "$OUT/vkbench.txt" && { echo "VK BENCH FAILED: the core refused a setup's passes"; FAIL=1; }
    grep -q '^vkbench table: Atlas real-map bench · ' "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: no table of the real map"; FAIL=1; }
    # The triangle governor (ENGINE.md step 5): its bias 0 on every path of the map up to the governor's own view, as
    # each line says (the bias as the path ends and the highest any frame of the map had); world72, the view the
    # governor answers for (measured last), logs its bias, whatever it is.
    awk '/^vkbench map [a-z0-9]+ [a-z]+: p50 / && !/^vkbench map world72 / && !/ bias 0\.00 most 0\.00 / { print; bad = 1 }
         /^vkbench map world72 [a-z]+: p50 / && !/ bias [0-9.]+ most [0-9.]+ triangles / { print; bad = 1 } END { exit bad }' "$OUT/vkbench.txt" ||
      { echo "VK BENCH FAILED: a path of the map without the governor's bias 0 (its 'bias 0.00 most 0.00'), or world72's line without its bias"; FAIL=1; }
    # Configuration C's graphics memory ceiling at S1 (plan-vector §3: 225 MB; the emulator's pixel_7 is 1080 × 2400).
    awk '/^vkbench (board|pitch70|surface|texture) / { for (i = 1; i < NF; i++) if ($i == "graphics" && $(i + 1) + 0 > 225) { print; bad = 1 } }
         END { exit bad }' "$OUT/vkbench.txt" || { echo "VK BENCH FAILED: graphics memory above configuration C's 225 MB"; FAIL=1; }
    # No wait ran out: the colour stage's (for its window, gone on Android 13 and older, or for the app sent to the
    # background), which ends the stage, and a host switch's, whose window never came.
    if grep -q 'the colour stage ends here' "$OUT/vkbench.txt"; then
      echo "VK BENCH FAILED: the colour stage ended early (its window or the app did not come back)"
      grep 'the colour stage ends here' "$OUT/vkbench.txt" | head -3; FAIL=1
    fi
    if grep -q 'window came within' "$OUT/vkbench.txt"; then
      echo "VK BENCH FAILED: a host's window did not come within its wait"; grep 'window came within' "$OUT/vkbench.txt" | head -3; FAIL=1
    fi
    if grep -q 'vkbench colour: the window went away' "$OUT/vkbench.txt" && ! grep -q 'vkbench colour: the window came back' "$OUT/vkbench.txt"; then
      echo "VK BENCH FAILED: the window went away in the colour stage and never came back"; FAIL=1
    fi
    if grep -q 'vkbench colour: the app went to the background' "$OUT/vkbench.txt" && ! grep -q 'vkbench colour: the app came back' "$OUT/vkbench.txt"; then
      echo "VK BENCH FAILED: the app went to the background in the colour stage and the stage never went on"; FAIL=1
    fi
    # The colour stage drew frames, and drew again once it went on after the app came back: else the background step
    # proves little (no marker is left, and the guard is clear, trivially when nothing is drawn). CI's per-frame 'vk
    # frame' lines count, from the first configuration the stage set up ('vk config' after its first line: the frame
    # loop draws the last step's frame on until then). After the app came back, judged by the bench's own lines: from its
    # last pause in the stage (its own 'the app came back', or a step it measured again after a cut), the frames after
    # the first configuration it set up then, and only where it set one up (a stage whose last steps were refused
    # rightly draws nothing more); a bench that never saw the app go (done with the stage first) is not judged.
    local colour_frames back_set back_frames
    colour_frames=$(awk '/^vkbench colour stage: /{s=1} s && /^vk config /{c=1} c && /^vk frame /{n++} END{print n+0}' "$OUT/vkbench.txt")
    read -r back_set back_frames < <(awk '
      /^vkbench colour: the app came back$/ || /^vkbench colour .* cut short \(the app went to the background\)/ { b = 1; c = 0; n = 0 }
      b && /^vk config / { c = 1 }
      c && /^vk frame / { n++ }
      END { print c + 0, n + 0 }' "$OUT/vkbench.txt")
    if grep -q '^vkbench colour stage: ' "$OUT/vkbench.txt" && [ "$colour_frames" -eq 0 ]; then
      echo "VK BENCH FAILED: the colour stage drew no frames"; FAIL=1
    fi
    if grep -q -e '^vkbench colour: the app came back$' -e '^vkbench colour .* cut short (the app went to the background)' "$OUT/vkbench.txt"; then
      echo "VK BENCH: the colour stage drew $colour_frames frames, $back_frames of them once it went on after the app came back"
      if [ "$back_set" -eq 1 ] && [ "$back_frames" -eq 0 ]; then
        echo "VK BENCH FAILED: the colour stage drew nothing once it went on after the app came back"; FAIL=1
      fi
    elif grep -q '^vk background: the app was sent to the background' "$OUT/vkbench.txt"; then
      echo "VK BENCH: the colour stage drew $colour_frames frames; the bench did not see the app go in it (not judged)"
    else
      echo "VK BENCH: the colour stage drew $colour_frames frames"
    fi
    # Nothing of the bench left a marker: the crash guard's file is gone once it is done (the debug APK: run-as).
    if adb shell run-as $PKG ls no_backup/vk/guard > /dev/null 2>&1; then
      echo "VK BENCH FAILED: the crash guard's marker is still on disk after the bench:"
      adb shell run-as $PKG cat no_backup/vk/guard | tr -d '\r' | head -3; FAIL=1
    else
      echo "VK BENCH: the crash guard's marker is gone after the bench"
    fi
  fi
  vk_crashes vkbench
  vk_anr vkbench
  # VK facts after the bench: the guard clear, and no marker left for it to find (stopped or crashed).
  vk_launch vkafter --es atlas.screen vkfacts
  wait_line vkafter 120 "vkfacts done" || echo "VK FACTS: no 'vkfacts done' after the bench within 120 s"
  since_marker vkafter | grep -E 'AtlasMap: vkfacts (guard|vk guard)' | sed 's/.*AtlasMap: vkfacts //' > "$OUT/vkfacts-after.txt"
  cat "$OUT/vkfacts-after.txt"
  if grep -qx 'guard: clear' "$OUT/vkfacts-after.txt" && ! grep -q '^vk guard' "$OUT/vkfacts-after.txt"; then
    echo "VK FACTS: the guard is clear after the bench"
  else
    echo "VK FACTS FAILED: the guard is not clear after the bench"; FAIL=1
  fi
  vk_crashes vkafter

  # The crash guard: a crash planted in pipeline creation, twice (the second start retries without the cache), then
  # the next launch shows the honest state with the guard's line (D5.10).
  fresh_state
  local attempt
  for attempt in 1 2; do
    vk_launch "vkguard$attempt" --es atlas.screen vkbench --es atlas.vk.bench ci --es atlas.vk.plant pipelines
    wait_line "vkguard$attempt" 120 "vk guard planted crash" || echo "VK GUARD: attempt $attempt did not reach the planted stage"
    sleep 3
    vk_crashes "vkguard$attempt" planted
  done
  vk_launch vkguard3 --es atlas.screen vkfacts
  wait_line vkguard3 120 "vkfacts done"
  since_marker vkguard1 | grep -E 'AtlasMap: (vk guard|vkfacts vulkan|vkfacts guard)' | sed 's/.*AtlasMap: //' > "$OUT/vkguard.txt"
  adb exec-out screencap -p > "$OUT/vkguard.png"
  cat "$OUT/vkguard.txt"
  if grep -q '^vk guard pipelines .* attempt 2' "$OUT/vkguard.txt" && grep -q "^vkfacts vulkan.state: This phone's graphics driver can't draw the Atlas map." "$OUT/vkguard.txt"; then
    echo "VK GUARD: the planted crash ended in the honest state"
  else
    echo "VK GUARD FAILED: no 'vk guard pipelines … attempt 2' and honest state after two planted crashes"; FAIL=1
  fi
  vk_crashes vkguard3
  fresh_state
}
if has_phase vk; then
  vk_phase
  adb logcat -d > "$OUT/logcat.vk.txt"
fi

# --- a stop of libc++'s hardening, planted (hardening-measure alone; never lands) -------------------------------------

# An index one past a span's end in the guard's frames stage (`atlas.vk.plant frames:index`), twice, then VK facts: in the
# debug build (extensive) and the bench build (fast, what an alpha is). Of each: the core's lines, the tombstone as the
# phone writes it, and ndk-stack's lines with the APK's own library.
plant_phase() {
  local build apk attempt label
  for build in debug bench; do
    apk=$APK; [ "$build" = bench ] && apk=$BENCH_APK
    [ -n "$apk" ] || { echo "PLANT FAILED: no $build APK"; FAIL=1; continue; }
    install_apk "$apk" || { echo "INSTALL FAILED: $apk"; FAIL=1; continue; }
    read_perms; fresh_state; rm -rf "$OUT/.symbols"
    for attempt in 1 2; do
      label="plant-$build$attempt"
      adb logcat -b crash -c
      vk_launch "$label" --es atlas.screen vkbench --es atlas.vk.bench ci --es atlas.vk.plant frames:index
      wait_line "$label" 180 "vk guard planted index past a span's end" ||
        { echo "PLANT FAILED: $label did not reach the planted index"; since_marker "$label" | tail -20; FAIL=1; }
      sleep 6
      since_marker "$label" | grep "read past the span's end" && { echo "PLANT FAILED: $label read on"; FAIL=1; }
      logcat_dump -b crash > "$OUT/$label.crash.txt"
      echo "=== $label: the tombstone"; sed 's/^.* F DEBUG *: //' "$OUT/$label.crash.txt" | head -70
      echo "=== $label: ndk-stack with the APK's library"; APK=$apk native_trace "$OUT/$label.crash.txt" "$OUT/$label.native.txt"
    done
    vk_launch "plant-$build-after" --es atlas.screen vkfacts
    wait_line "plant-$build-after" 120 "vkfacts done" || echo "VK FACTS: no 'vkfacts done' within 120 s"
    echo "=== $build: the core's guard lines, over the three starts"
    since_marker "plant-${build}1" | grep -E 'AtlasMap: (run-marker|vk guard|vkfacts vulkan|vkfacts guard|vkfacts core)' | sed 's/.*AtlasMap: //'
  done
}
if has_phase plant; then
  plant_phase
  adb logcat -d > "$OUT/logcat.plant.txt"
fi

# --- the frosted pills (plan-vector D5.1, K11b) -----------------------------------------------------------------------

# The glass the map's core draws under the chrome's frosted pills (CP/passes/Frosted.cpp), judged on screen captures by
# ci/pillcheck.py. The split: this emulator's software Vulkan draws far slower than its display, so it judges still
# pills alone; the moving check (each frosted region and its pill in the same frame in >= 95 % of frames) is the
# phone's: VK bench's `vkbench pills:` line ("same frame while moving N of M") and `pillcheck.py film` over the phone's
# screen recording of VK bench's Pills run.
#  1. VK bench's Pills run, its pills still: with the core's glass, the pill check must pass; with their tint alone, it
#     must fail (and call them plain), so the check is seen to tell the two apart.
#  2. The home on the SurfaceView (the core's glass) and on the TextureView (HWUI's, APP/ui/kit/Backdrop.kt): the
#     core's pills must pass the pill check, and the two within MAD 2 inside the frosted pills. It runs once the map's
#     core draws the home (its `vk frosted` line) and the home takes `atlas.vk.host texture` (a `vk window: texture`
#     line); until then it says so and skips.
pills_phase() {
  local label=vkpills rc_frosted rc_plain rc_home rc_mad
  echo "PILLS: still pills judged here; the moving check (>= 95 % of frames) is the phone's (VK bench's pills line, pillcheck.py film)"
  if ! python3 -I "$HERE/pillcheck.py" selftest > "$OUT/pillcheck-selftest.txt" 2>&1; then
    echo "PILLS FAILED: pillcheck.py's selftest"; cat "$OUT/pillcheck-selftest.txt"; FAIL=1; return
  fi
  fresh_state
  vk_launch $label --es atlas.screen vkbench --es atlas.vk.bench pills
  if ! wait_line $label 300 "vkbench pills still: frosted"; then
    echo "PILLS FAILED: VK bench's pills never stood still (no 'vkbench pills still: frosted' within 300 s)"
    since_marker $label | grep -E 'AtlasMap: (vkbench|vk chrome|vk frosted)' | tail -5 | sed 's/.*AtlasMap: /  /'
    FAIL=1; vk_crashes $label; return
  fi
  # A frame of the stand-in takes this emulator a third to half a second, and a few are in flight and queued: the frame
  # on screen can be two seconds older than the line, so each capture waits 6 s into its 8 s still.
  sleep 6
  # Raw captures for the check (a pure-Python PNG decoder takes half a minute a screen), PNGs to look at.
  adb exec-out screencap > "$OUT/pills-frosted.raw"
  adb exec-out screencap -p > "$OUT/pills-frosted.png"
  wait_line $label 30 "vkbench pills still: plain tint" || { echo "PILLS FAILED: no 'vkbench pills still: plain tint'"; FAIL=1; return; }
  sleep 6
  adb exec-out screencap > "$OUT/pills-plain.raw"
  adb exec-out screencap -p > "$OUT/pills-plain.png"
  wait_line $label 30 "vkbench pills still: done"
  # The fade probe: the same still map and pills under a layer of alpha 0.5. A record of this API level, not a check.
  if wait_line $label 30 "vkbench fade: the map under a layer"; then
    sleep 6
    adb exec-out screencap > "$OUT/pills-fade.raw"
    adb exec-out screencap -p > "$OUT/pills-fade.png"
    wait_line $label 30 "vkbench fade: done"
  fi
  since_marker $label | grep -E 'AtlasMap: (vkbench pills|vkbench fade|vk chrome|vk frosted|vk window: surface changed)' |
    sed 's/.*AtlasMap: //' > "$OUT/pills.txt"
  grep -m1 '^vkbench pills: ' "$OUT/pills.txt"
  if [ -f "$OUT/pills-fade.raw" ]; then
    python3 -I "$HERE/pillcheck.py" fade "$OUT/pills-frosted.raw" "$OUT/pills-fade.raw" --shapes "$OUT/pills.txt" > "$OUT/fade.txt" 2>&1
    echo "FADE: $(tail -1 "$OUT/fade.txt")"
    rm -f "$OUT/pills-fade.raw"
  else
    echo "FADE: VK bench's fade probe never came (no 'vkbench fade:' line): nothing recorded for this API level" | tee "$OUT/fade.txt"
  fi
  python3 -I "$HERE/pillcheck.py" check "$OUT/pills-frosted.raw" --shapes "$OUT/pills.txt" > "$OUT/pills-frosted.txt" 2>&1; rc_frosted=$?
  python3 -I "$HERE/pillcheck.py" check "$OUT/pills-plain.raw" --shapes "$OUT/pills.txt" --expect plain > "$OUT/pills-plain.txt" 2>&1; rc_plain=$?
  rm -f "$OUT/pills-frosted.raw" "$OUT/pills-plain.raw"
  sed 's/^/  frosted: /' "$OUT/pills-frosted.txt"; sed 's/^/  plain tint: /' "$OUT/pills-plain.txt"
  grep -E '^vk (chrome|frosted) ' "$OUT/pills.txt" | tail -4 | sed 's/^/  log: /' # the chrome's shapes and the core's glass
  if [ $rc_frosted -eq 0 ] && [ $rc_plain -eq 0 ]; then
    echo "PILLS: VK bench's still pills pass the pill check with the core's glass and fail it with their tint alone (emulator: still pills only)"
  else
    [ $rc_frosted -ne 0 ] && echo "PILLS FAILED: VK bench's frosted pills did not pass the pill check"
    [ $rc_plain -ne 0 ] && echo "PILLS FAILED: VK bench's plain-tint pills were not caught as plain"
    FAIL=1
  fi
  vk_crashes $label
  vk_anr $label

  # The home on both hosts, from the installed state each, captured once it has drawn and settled.
  home_capture() { # $1 label, $2 picture, then the activity's extras
    local l=$1 picture=$2 i; shift 2
    fresh_state
    vk_launch "$l" --es atlas.screen home --ez atlas.ci true --ez atlas.vk.ci true "$@"
    for i in $(seq 1 90); do
      since_marker "$l" | grep -q -e 'vk first frame' && break
      sleep 2
    done
    sleep 8
    # Still pills: the map at rest first (no frame for 5 s). Its first picture's late parts (the noise fields made on
    # lavapipe in 10 to 14 s, the sun's bits) come after its first frame, each a frame of 2 s with the water's light on:
    # on 30 October one came between the raw capture and the PNG, MAD 2.07 against HWUI's where the two PNGs were 0.05 to
    # 0.48 apart in each pill.
    vk_rest "$l" 5 60 || echo "PILLS: the home ($l) drew on for 60 s after its first frame: captured as it was"
    adb exec-out screencap > "$OUT/${picture%.png}.raw"
    adb exec-out screencap -p > "$OUT/$picture"
    since_marker "$l" > "$OUT/${picture%.png}.atlasmap.txt"
    vk_crashes "$l"
  }
  # Both in the sunny moment: in the live one each launch drew the light the forecast gave it by then (28 October,
  # 7ed9a86: the SurfaceView's capture came before the forecast, sunny, the TextureView's after it, grey, MAD 2.4).
  # The glass is off by default on the home (the user, 30 October): these launches turn it on, so the check sees it.
  home_capture homesurface pills-home.png --es atlas.ci.theme DAY --ez atlas.ci.glass true
  if ! grep -q 'AtlasMap: vk frosted [1-9]' "$OUT/pills-home.atlasmap.txt"; then
    echo "PILLS: the home is not drawn by the map's core yet (no 'vk frosted' line): its pills against HWUI's wait for it"
    rm -f "$OUT"/pills-home*.raw
    return
  fi
  python3 -I "$HERE/pillcheck.py" check "$OUT/pills-home.raw" --shapes "$OUT/pills-home.atlasmap.txt" > "$OUT/pills-home.txt" 2>&1; rc_home=$?
  sed 's/^/  home: /' "$OUT/pills-home.txt"
  [ $rc_home -eq 0 ] || { echo "PILLS FAILED: the home's frosted pills did not pass the pill check"; FAIL=1; }
  home_capture hometexture pills-home-texture.png --es atlas.ci.theme DAY --ez atlas.ci.glass true --es atlas.vk.host texture
  if ! grep -q 'AtlasMap: vk window: texture' "$OUT/pills-home-texture.atlasmap.txt"; then
    echo "PILLS: the home took no TextureView (no 'vk window: texture' line): its pills against HWUI's wait for atlas.vk.host"
    rm -f "$OUT"/pills-home*.raw
    return
  fi
  python3 -I "$HERE/pillcheck.py" compare "$OUT/pills-home.raw" "$OUT/pills-home-texture.raw" --shapes "$OUT/pills-home.atlasmap.txt" --limit 2 > "$OUT/pills-home-mad.txt" 2>&1; rc_mad=$?
  rm -f "$OUT"/pills-home*.raw
  sed 's/^/  core against HWUI: /' "$OUT/pills-home-mad.txt"
  [ $rc_mad -eq 0 ] || { echo "PILLS FAILED: the home's frosted pills are further than MAD 2 from HWUI's"; FAIL=1; }
}
has_phase pills && pills_phase

# --- the map's core (plan-vector K11, Appendix C): the home drawn by the core -----------------------------------------

# The core's first-frame line since marker $1, as "<ms> <first|warm>" ("" when there is none).
first_frame() { since_marker "$1" | grep -m1 -o 'vk first frame -*[0-9]* [a-z]*' | awk '{print $4, $5}'; }

# K11's lines: the home drawn by the core with its first complete frame within the emulator's limits (`vk first frame
# <ms> first|warm`: 45 s, cleared or warm; §3's 3 s and 1.5 s were set when the core drew the ground alone: the full map
# is ten tiles here, the Westerkerk's three and the canal ring's seven around it, 32 MB, each built in 1 to 2.5 s on the
# emulator's two cores, under lavapipe's 250 to 400 ms frames; both runs are warm since the pipeline cache outlives the
# facts' phase, and with step 4's features they took 18 to 22 s by 24 October, two seconds apart from run to run for
# the same work, so the warm limit is the cleared one's; 30 s since 26 October, when a slow run took the cleared start to
# 25.1 s with the ripple and the glints on lavapipe, its VK bench first picture 2.7 s slower than the run before; 45 s
# since that afternoon, when both runs on 95856df drew it in 30.7 to 35.9 s against 16.1 to 17.1 s on the commit before,
# on runners whose own work was slower alike (the ten tiles' build 2,599.9 ms against 1,019.3, VK bench's pipelines 2.5
# to 3.5 times as long, the emulator's boot 36.1 s against 24.7), none of it the commit's; ENGINE.md's gain 7, stage T kept on disk, is what makes a warm
# start quick, and the phone's first picture is measured on the phone, ENGINE.md step 1), the warm home at rest within
# 60 s of its first frame, the same rest after a swipe on it and no frame once it has come (CI's `vk frame` lines; until
# 24 November a clock of the swipe's own, no frame from three of the emulator's frames after it and 4 s at the least:
# its last frame came past 2 s on 25 October and 4.0 s after it on 30 October, lavapipe's frames taking about 2 s with
# the water's light on by default, and past the 4 s on 23 November, on an emulator of 985 ms a frame), the Java
# heap at the canal ring at most 96 MB, a jump from the core's tiles to a place without them and back (the away script:
# at Lille the core draws its own cover and the map says it has no data there, CI's runs building no windows; back at
# the start its picture is complete again: `vk script: away no map data: …` and `vk script: back ready`; until 5
# November the transitional rule's switch to today's map and back), and T2's honest state under atlas.vk.off.
map_phase() {
  local run line ms kind limit before after heap frame_ms quiet rest_limit rested last script handed drawn
  for run in mapfirst mapwarm; do
    vk_launch "$run" --es atlas.screen home --ez atlas.ci true --ez atlas.vk.ci true
    wait_line "$run" 60 "vk first frame" || echo "MAP FAILED: no 'vk first frame' within 60 s ($run)"
    line=$(first_frame "$run"); ms=${line% *}; kind=${line#* }
    limit=45000
    echo "map: $run first frame ${line:-none} (limit ${limit} ms)"
    # The start's frames (ENGINE.md's audit, B1): the paper's, drawn again while it waits for the core's first complete
    # picture and while it fades (its `vk cover gone` line), and the core's from its surface to that picture.
    wait_line "$run" 10 "vk cover gone: " > /dev/null
    echo "map: $run start: $(since_marker "$run" | grep -m1 -o 'vk cover gone: .*' | tr -d '\r' | sed 's/.*alone; //'); the core drew $(since_marker "$run" | sed -n '/AtlasMap: vk surface /,/AtlasMap: vk first frame /p' | grep -c 'AtlasMap: vk frame ') frames before its first complete one"
    if ! [[ $ms =~ ^[0-9]+$ ]] || [ "$ms" -gt "$limit" ]; then echo "MAP FAILED: the core's first frame ($run): ${line:-none}"; FAIL=1; fi
    [ "$run" = mapwarm ] && [ "$kind" != warm ] && { echo "MAP FAILED: the second launch was not warm (${line:-none})"; FAIL=1; }
    vk_crashes "$run"; vk_anr "$run"
    # To the background, as a phone leaves the app: the trim writes the pipeline cache back (D5.6), and the next launch
    # is a warm one.
    [ "$run" = mapfirst ] && { adb shell input keyevent KEYCODE_HOME; sleep 3; }
  done
  # A swipe on the warm home once it rests (its first picture's late parts in: the sun's bits, one frame a run), then
  # rest as the home rests: frames while it moves, the rest picture and a fade's frame, then the home's own quiet
  # stretch within the home's own limit (vk_rest), on an emulator of any speed. Until 24 November the swipe had a clock
  # of its own (no frame from three of the emulator's median frames after it, 4 s at the least, through the 6 s that
  # follow), and run 45282852228's emulator, the slowest of five at 985 ms a frame, drew the green runs' four frames
  # with two of them past the 4 s. A frame once the quiet stretch has begun still fails: none may come while the heap
  # is read below (a map that does not rest draws on).
  quiet=4; rest_limit=60
  vk_rest mapwarm "$quiet" "$rest_limit" || { echo "MAP FAILED: the home drew on for $rest_limit s after its first frame (the map does not rest)"; FAIL=1; }
  echo "map: the home drew $(since_marker mapwarm | sed -n '/AtlasMap: vk first frame /,$p' | grep -c 'AtlasMap: vk frame ') frames after its first complete one, then rested"
  frame_ms=$(vk_frame_ms mapwarm)
  adb shell log -t AtlasMap "vk swipe: start"
  adb shell input swipe 540 1500 540 900 300
  adb shell log -t AtlasMap "vk swipe: done"
  if vk_rest mapwarm "$quiet" "$rest_limit"; then
    adb shell log -t AtlasMap "vk swipe: at rest"
    rested="then rested"
  else
    adb shell log -t AtlasMap "vk swipe: no rest"
    rested="and did not rest within $rest_limit s"
    echo "MAP FAILED: the swipe's frames went on for $rest_limit s after it (the map does not rest)"; FAIL=1
  fi
  before=$(since_marker mapwarm | sed -n '/AtlasMap: vk swipe: start$/,/AtlasMap: vk swipe: [a-z]* rest$/p' | grep -c 'AtlasMap: vk frame ')
  last=$(vk_last_after mapwarm "vk swipe: done")
  echo "map: the swipe drew $before frames, the last $last s after it, $rested (the emulator's frames $frame_ms ms at the median)"
  [ "$before" -gt 0 ] || { echo "MAP FAILED: the swipe drew no frame (the map did not move)"; FAIL=1; }
  # The Java heap at the canal ring, after the swipe (dumpsys' Dalvik heap in use); the native heap and graphics reported.
  PEAK_ALLOC=0; PEAK_NATIVE=0; PEAK_GFX=0; mem_poll; heap=$((PEAK_ALLOC / 1024))
  echo "map: Java heap at the canal ring ${heap} MB (native heap $((PEAK_NATIVE / 1024)) MB, graphics $((PEAK_GFX / 1024)) MB)"
  [ "$heap" -le 96 ] || { echo "MAP FAILED: the Java heap at the canal ring is ${heap} MB (at most 96)"; FAIL=1; }
  after=$(since_marker mapwarm | sed -n '/AtlasMap: vk swipe: at rest$/,$p' | grep -c 'AtlasMap: vk frame ')
  [ "$after" -eq 0 ] || { echo "MAP FAILED: $after frames after the swipe came to rest (the map does not rest)"; FAIL=1; }
  adb exec-out screencap -p > "$OUT/map-swipe.png"
  hidden_check
  since_marker mapwarm | grep -E 'AtlasMap: (vk (first frame|map|tiles|config|path|surface|window|honest|swipe|hidden)|vk frame )' | sed 's/.*AtlasMap: //' > "$OUT/map.txt"
  hidden_kept
  card_and_back
  # Away from the core's tiles (its own cover, and the map's line) and back to its picture.
  vk_launch mapaway --es atlas.screen home --ez atlas.ci true --es atlas.vk.script away
  wait_line mapaway 420 "vk script done" || { echo "MAP FAILED: the away script did not finish within 420 s"; FAIL=1; }
  since_marker mapaway | grep -E 'AtlasMap: vk (script|cover|first frame|map)' | sed 's/.*AtlasMap: //' > "$OUT/map-away.txt"
  cat "$OUT/map-away.txt"
  for line in '^vk cover gone: ' '^vk script: away no map data: ' '^vk script: back ready$'; do
    grep -q "$line" "$OUT/map-away.txt" || { echo "MAP FAILED: no '${line#^}' line"; FAIL=1; }
  done
  adb exec-out screencap -p > "$OUT/map-away.png"
  vk_crashes mapaway; vk_anr mapaway
  # The world's names in eight scripts (ENGINE.md step 5, "Names"): the core is given a city's own name in each (the
  # names script), asks the app for their sprites, which Android's text stack draws, and places and draws them. Each
  # script's letters must be in the device's fonts (`vk script: names <script> glyphs`), all eight sprites handed with
  # none skipped (`vk names: <n> handed`), and the core's frames draw at least six of them (`vk names: picked 8 with
  # sprites 8 drawn <n>`: the home's own labels and chrome may stand where one would).
  vk_launch mapnames --es atlas.screen home --ez atlas.ci true --es atlas.vk.script names
  # the script holds its view six seconds once the names are shown
  wait_line mapnames 240 "vk script: names shown" && adb exec-out screencap -p > "$OUT/map-names.png"
  wait_line mapnames 60 "vk script done" || { echo "MAP FAILED: the names script did not finish within 300 s"; FAIL=1; }
  since_marker mapnames | grep -E 'AtlasMap: (vk (script|names)|label place)' | sed 's/.*AtlasMap: //' > "$OUT/map-names.txt"
  cat "$OUT/map-names.txt"
  for script in Latin Cyrillic Greek Arabic Hebrew Devanagari Thai CJK; do
    grep -q "^vk script: names $script glyphs\$" "$OUT/map-names.txt" ||
      { echo "MAP FAILED: the device's fonts do not hold the $script name's letters (no 'vk script: names $script glyphs')"; FAIL=1; }
  done
  handed=$(sed -n 's/^vk names: \([0-9]*\) handed.*/\1/p' "$OUT/map-names.txt" | awk '{ n += $1 } END { print n + 0 }')
  [ "$handed" -ge 8 ] || { echo "MAP FAILED: $handed of the eight names' sprites were handed to the core"; FAIL=1; }
  if grep -q '^vk names: .* without glyphs' "$OUT/map-names.txt"; then
    echo "MAP FAILED: a name was skipped for want of glyphs"; FAIL=1
  fi
  drawn=$(sed -n '/^vk script: names 8 given/,/^vk script: names shown/s/^vk names: picked 8 with sprites 8 drawn \([0-9]*\)$/\1/p' "$OUT/map-names.txt" | tail -1)
  echo "map: the eight scripts' names: $handed sprites handed, ${drawn:-0} drawn by the core"
  [ "${drawn:-0}" -ge 6 ] || { echo "MAP FAILED: the core drew ${drawn:-0} of the eight names (at least 6)"; FAIL=1; }
  vk_crashes mapnames; vk_anr mapnames
  # T2's honest state: the map's place says the phone's driver cannot draw it.
  vk_launch mapoff --es atlas.screen home --ez atlas.ci true --ez atlas.vk.off true
  wait_line mapoff 60 "vk honest:" && echo "map: $(since_marker mapoff | grep -m1 -o 'vk honest: .*')" ||
    { echo "MAP FAILED: no 'vk honest:' line with atlas.vk.off"; FAIL=1; }
  adb exec-out screencap -p > "$OUT/map-off.png"
  vk_crashes mapoff; vk_anr mapoff
  map_tiles
}

# Hidden (ENGINE.md's audit, B1): the warm home at rest goes to the background as a phone leaves it, for HIDDEN_S seconds
# (75: the live moment's tick of a minute falls inside), and comes back as the launcher brings it. While hidden the core
# draws no frame: no `vk frame` line between `vk hidden: on` and `vk hidden: off`. Back, it draws at once, the same
# process (no second `vk first frame`): its first frame at most HIDDEN_DELAY_S seconds after `vk hidden: off` on
# logcat's clock (5: where the surface went at the stop the core keeps the map's frame and makes its targets again for
# the new one, 0.3 to 0.6 s on the emulator on 28 November), looked for over HIDDEN_BACK_S polls of the log (10, each a
# second and a dump: a frame at all). A new surface takes the kept frame's resize (`vk passes resized`), never its
# pipelines made again (`vk passes prepared`): the emulator's new surface has the old one's formats. Called in the map
# phase, after the swipe. The two lines themselves have 30 s each: the render thread logs them, behind whatever it is
# at.
# The app's pid now, or nothing where it has none.
app_pid() { adb shell pidof $PKG | tr -d '\r' | awk '{print $1}'; }

# The process's CPU while hidden (the Architect's reading of landing 4b, 1 December, 3.1): "0 frames drawn" does not see
# a timer that spins or a worker that never rests without drawing, and what the process burns while it shows nothing is
# the number the user's complaint was about. hidden_ticks $1 pid, $2 name: the process's ticks, the runner's clock and
# each live thread's ticks (cpu_ticks, thread_ticks) into $OUT/.hidden-$2. hidden_cpu $1 the pass, $2 its bound and $3
# the core's (ms of CPU a second hidden; "" prints alone): from .hidden-from to .hidden-to, "CPU while hidden: N ms over
# S s", the core's own threads (named atlas-…) summed, and the three busiest threads, each with its name and ms (a thread
# born meanwhile counts whole; one gone meanwhile only in the process's figure). The bounds (the engine maintainer, 7
# December, from three clean runs and a planted spin): the home key 20 ms a second (its floor 0.5 to 0.9), the surface
# kept 300 (28 to 67: the swipe's UI work; the activity stays resumed); a spin is about 1,000. A bound per second, so
# HIDDEN_S or HiddenScript's 20 s may change.
hidden_ticks() { { cpu_ticks "$1"; date +%s.%N; thread_ticks "$1"; } > "$OUT/.hidden-$2"; }
hidden_cpu() {
  local a b busy core line
  a=$(sed -n 1p "$OUT/.hidden-from" 2>/dev/null)
  b=$(sed -n 1p "$OUT/.hidden-to" 2>/dev/null)
  if [[ $a =~ ^[0-9]+$ && $b =~ ^[0-9]+$ ]]; then
    busy=$(awk -F'|' -v hz=$CLK_TCK 'FNR <= 2 { next } NR == FNR { t[$1] = $3; next }
      { d = $3 - (($1 in t) ? t[$1] : 0); if (d > 0) printf "%d|%s\n", d * 1000 / hz, $2 }' "$OUT/.hidden-from" "$OUT/.hidden-to" |
      sort -t'|' -k1,1nr | head -3 | awk -F'|' '{ printf "%s%s %d ms", (NR > 1 ? ", " : ""), $2, $1 }')
    core=$(awk -F'|' -v hz=$CLK_TCK 'FNR <= 2 { next } NR == FNR { t[$1] = $3; next }
      $2 ~ /^atlas-/ { d = $3 - (($1 in t) ? t[$1] : 0); if (d > 0) s += d; n++ } END { printf "%d %d", s * 1000 / hz, n }' \
      "$OUT/.hidden-from" "$OUT/.hidden-to")
    line=$(awk -v d=$((b - a)) -v hz=$CLK_TCK -v t0="$(sed -n 2p "$OUT/.hidden-from")" -v t1="$(sed -n 2p "$OUT/.hidden-to")" \
      -v pass="$1" -v most="$2" -v core_most="${3:-}" -v core="$core" -v busy="${busy:-none}" 'BEGIN {
        s = t1 - t0; ms = d * 1000 / hz; split(core, c, " ")
        rate = s > 0 ? ms / s : 0; crate = s > 0 ? c[1] / s : 0
        printf "map: CPU while hidden: %d ms over %.1f s, %.1f ms a second (%s; at most %d); the core'"'"'s %d threads (atlas-…): %d ms, %.1f ms a second%s; the busiest threads: %s\n",
          ms, s, rate, pass, most, c[2], c[1], crate, (core_most != "" ? sprintf(" (at most %d)", core_most) : ""), busy
        if (rate > most) printf "MAP FAILED: the process used %d ms of CPU over %.1f s while hidden (%s), %.1f ms a second (at most %d): the busiest threads: %s\n",
          ms, s, pass, rate, most, busy
        if (core_most != "" && crate > core_most) printf "MAP FAILED: the core'"'"'s threads used %d ms of CPU over %.1f s while hidden (%s), %.1f ms a second (at most %d)\n",
          c[1], s, pass, crate, core_most
      }')
    echo "$line"
    case $line in *"MAP FAILED"*) FAIL=1 ;; esac
  else
    echo "map: CPU while hidden ($1): the process's CPU time was not read at both ends"
  fi
  [ -s "$OUT/.hidden-memory" ] && cat "$OUT/.hidden-memory"
  rm -f "$OUT/.hidden-from" "$OUT/.hidden-to" "$OUT/.hidden-next" "$OUT/.hidden-memory"
}

# The hidden process's memory (the Architect's reading of kept, 7 December, 3.1: what the kept frame costs while the app
# is away), from `dumpsys meminfo` $1 pid, its App Summary: the total PSS, Graphics and the Native Heap, MB; printed
# beside the CPU line, no bound (the emulator's Graphics is not a phone's). $2 says when it was read. dumpsys makes the
# app process dump itself, so it is read outside the CPU's span.
hidden_memory() {
  adb shell dumpsys meminfo "$1" 2>/dev/null | tr -d '\r' | awk -v when="$2" '
    /App Summary/ { on = 1 } !on { next }
    /Native Heap:/ { nh = $3 } /Graphics:/ { g = $2 } /TOTAL PSS:/ { t = $3 } /^ *TOTAL:/ && t == "" { t = $2 }
    function mb(k) { return k == "" ? "?" : sprintf("%.1f", k / 1024) }
    END { printf "map: memory while hidden (%s): total PSS %s MB, Graphics %s MB, Native Heap %s MB\n", when, mb(t), mb(g), mb(nh) }' \
    > "$OUT/.hidden-memory"
}

# The hidden phase (ENGINE.md's audit, B1) on the warm home: hidden_once under its launch's marker, and where the system
# killed the cached process in the background meanwhile (its pid before and after: a new process is no return), once
# more on a launch of its own; killed twice is red, as the phase could not run.
hidden_check() {
  hidden_once mapwarm && return
  vk_launch maphidden --es atlas.screen home --ez atlas.ci true --ez atlas.vk.ci true
  wait_line maphidden 60 "vk first frame" || { echo "MAP FAILED: no 'vk first frame' within 60 s (maphidden)"; FAIL=1; return; }
  vk_rest maphidden 4 60 || { echo "MAP FAILED: the home drew on for 60 s after its first frame (maphidden)"; FAIL=1; }
  hidden_once maphidden && return
  echo "MAP FAILED: the system killed the cached process in the background twice: the hidden phase could not run"
  FAIL=1
}

# The home key, $HIDDEN_S s in the background, and back, since marker $1: no frame while hidden, the first frame back
# within $HIDDEN_DELAY_S s, the frame kept, no new start. 1 where the system killed the process meanwhile (its crash
# buffer read first: a crash in the background is no kill; nothing else checked).
hidden_once() {
  local m=$1 hidden=${HIDDEN_S:-75} wait=${HIDDEN_BACK_S:-10} most=${HIDDEN_DELAY_S:-5} frames back delay firsts surface prepared i before after
  before=$(app_pid)
  adb shell input keyevent KEYCODE_HOME
  if ! wait_line "$m" 30 "vk hidden: on"; then
    echo "MAP FAILED: no 'vk hidden: on' within 30 s of the home key (the core was not told the app went to the background)"
    FAIL=1
    return 0
  fi
  hidden_ticks "$before" from
  sleep "$hidden"
  after=$(app_pid)
  if [ -z "$after" ] || [ "$after" != "$before" ]; then
    echo "map: the system killed the cached process during the $hidden s in the background (pid ${before:-none}, then ${after:-none}): no return to check"
    vk_crashes "$m"
    return 1
  fi
  hidden_ticks "$before" to # right before the return, which is this script's
  hidden_memory "$before" "the home key, read after its ${hidden} s"
  adb shell am start -W -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -n $PKG/.MainActivity > /dev/null
  after=$(app_pid)
  if [ "$after" != "$before" ]; then
    echo "map: the system killed the cached process at the return (pid ${before:-none}, then ${after:-none}): no return to check"
    vk_crashes "$m"
    return 1
  fi
  wait_line "$m" 30 "vk hidden: off" || { echo "MAP FAILED: no 'vk hidden: off' within 30 s of the return"; FAIL=1; }
  # The first frame back: at once where the surface outlived the stop; where it did not, once the core has made the
  # kept frame's targets again for the new one (0.3 to 0.6 s on the emulator, 28 November); looked for over $wait polls
  # (a frame at all), then 2 s more. Its delay is held to $most s on logcat's clock below.
  for i in $(seq 1 "$wait"); do
    since_marker "$m" | sed -n '/AtlasMap: vk hidden: off/,$p' | grep -q 'AtlasMap: vk frame ' && break
    sleep 1
  done
  sleep 2
  frames=$(since_marker "$m" | sed -n '/AtlasMap: vk hidden: on/,/AtlasMap: vk hidden: off/p' | grep -c 'AtlasMap: vk frame ')
  back=$(since_marker "$m" | sed -n '/AtlasMap: vk hidden: off/,$p' | grep -c 'AtlasMap: vk frame ')
  delay=$(since_marker "$m" | awk 'function t(s,  a) { split(s, a, ":"); return a[1] * 3600 + a[2] * 60 + a[3] }
    /AtlasMap: vk hidden: off/ { off = t($2) } off && /AtlasMap: vk frame / { d = t($2) - off; if (d < 0) d += 86400; printf "%.1f", d; exit }')
  firsts=$(since_marker "$m" | grep -c 'AtlasMap: vk first frame ')
  # A window whose surface did not outlive the stop comes back with a new one. The core kept the map's frame across it
  # (Session::detach) and makes its targets again for the new one before the first frame (`vk passes resized`), or,
  # where the new one's formats are not the frame's, its pipelines (`vk passes prepared`): say which, as that is the
  # delay's cause.
  prepared=
  if since_marker "$m" | sed -n '/AtlasMap: vk hidden: off/,$p' | grep -q 'AtlasMap: vk window: surface created'; then
    surface="a new surface (the old one went at the stop)"
    if since_marker "$m" | sed -n '/AtlasMap: vk hidden: off/,$p' | grep -q 'AtlasMap: vk passes prepared'; then
      surface="$surface, the pipelines made again"
      prepared=1
    elif since_marker "$m" | sed -n '/AtlasMap: vk hidden: off/,$p' | grep -q 'AtlasMap: vk passes resized'; then
      surface="$surface, the frame kept: its targets made again, no pipeline"
    fi
  else
    surface="the surface kept"
  fi
  echo "map: hidden for $hidden s: $frames frames drawn; back: $back frames, the first ${delay:-none} s after 'vk hidden: off', $surface; $(since_marker "$m" | grep -o 'vk hidden: off.*' | tail -1)"
  hidden_cpu "the home key" 20
  [ "$frames" -eq 0 ] || { echo "MAP FAILED: the core drew $frames frames while the app was hidden (none, ENGINE.md's audit B1)"; FAIL=1; }
  if [ "$back" -gt 0 ]; then
    awk -v d="${delay:-x}" -v m="$most" 'BEGIN { exit !(d != "x" && d + 0 <= m + 0) }' ||
      { echo "MAP FAILED: the first frame back came ${delay:-never} s after 'vk hidden: off' on logcat's clock (at most $most)"; FAIL=1; }
  else
    echo "MAP FAILED: no frame within $wait polls of the log after the return from the background"; FAIL=1
  fi
  [ -z "$prepared" ] || { echo "MAP FAILED: the return made the map's pipelines again on the new surface (the emulator's has the old one's formats: the kept frame's targets alone, 'vk passes resized')"; FAIL=1; }
  [ "$firsts" -le 1 ] || { echo "MAP FAILED: the return started the map again ($firsts 'vk first frame' lines)"; FAIL=1; }
  adb exec-out screencap -p > "$OUT/map-hidden-back.png"
  return 0
}

# The `vk window: surface changed` lines since marker $1.
surface_changes() { since_marker "$1" | grep -c 'AtlasMap: vk window: surface changed '; }

# After a step of the card's way, since marker $1, where it had $2 surface changes: waits up to 15 s for one more, then
# until none has come for 2 s (the card's bounds change each frame of the way back). 1 where none came at all.
card_settled() {
  local m=$1 before=$2 now quiet=0 i
  for i in $(seq 1 15); do
    now=$(surface_changes "$m")
    [ "$now" -gt "$before" ] && break
    sleep 1
  done
  [ "$now" -gt "$before" ] || return 1
  while [ "$quiet" -lt 2 ] && [ "$i" -lt 30 ]; do
    sleep 1
    i=$((i + 1))
    if [ "$(surface_changes "$m")" -gt "$now" ]; then now=$(surface_changes "$m"); quiet=0; else quiet=$((quiet + 1)); fi
  done
  return 0
}

# The card pass's lines since marker $1 into $OUT/map-card.txt, and from them the last size the window gave (`last`) and
# the core's last output after it (`made`), each as WxH as the window sees it: an attach's `vk surface` line gives the
# swapchain's own extent and its transform, turned back here where that turns a quarter (Rotate90 or 270).
card_lines() {
  since_marker "$1" | grep -E 'AtlasMap: vk (window|surface|output|swapchain|retarget|passes)' | sed 's/.*AtlasMap: //' | tr -d '\r' > "$OUT/map-card.txt"
  last=$(grep -o '^vk window: surface changed [0-9]* x [0-9]*' "$OUT/map-card.txt" | tail -1 | sed 's/.*changed //; s/ x /x/')
  made=$(awk '/^vk window: surface changed / { m = "" }
    /^vk surface [0-9]+ x [0-9]+ / { m = ($7 ~ /Rotate(90|270)$/) ? $5 "x" $3 : $3 "x" $5 }
    /^vk output remade [0-9]+ x [0-9]+ / { m = $4 "x" $6 } END { print m }' "$OUT/map-card.txt")
}

# The map laid out in the quests' card and back (D9; the user, 2 December: "sometimes the whole map is a lower
# resolution not native anymore and trees vanish until you restart"): the quests page shows the one map in its card of
# 380 x 230 dp (mapview/MapStage.kt), so the surface changes size there and back, each change a resize. Five times on
# the warm home, each step waiting for its surface changes where they come (card_settled); then, for up to 60 s (a frame
# and its remake come late on CI's emulator), the last size the window gave (`vk window: surface changed W x H`) must
# become the one the core's output was last made at after it (`vk surface W x H` at an attach, `vk output remade W x H
# …` at a resize or a frame's try, both as the window sees them), and only a wait that ends without it fails.
card_and_back() {
  local i n last made changes waited
  vk_launch mapcard --es atlas.screen home --ez atlas.ci true --ez atlas.vk.ci true
  if ! wait_line mapcard 300 "vk first frame"; then
    echo "MAP FAILED: no first picture within 300 s before the quests' card ($(since_marker mapcard | grep -o 'vk window: .*' | tail -1))"
    FAIL=1
    return
  fi
  for i in 1 2 3 4 5; do
    n=$(surface_changes mapcard)
    adb shell am start -W -n $PKG/.MainActivity --es atlas.screen quests --ez atlas.ci true > /dev/null
    card_settled mapcard "$n" || echo "map card: no surface change within 15 s of the quests' page ($i of 5)"
    n=$(surface_changes mapcard)
    adb shell input keyevent KEYCODE_BACK
    card_settled mapcard "$n" || echo "map card: no surface change within 15 s of Back ($i of 5)"
  done
  # the result: the core's output after the last change at the window's size, its frame and remake perhaps late
  for waited in $(seq 0 60); do
    card_lines mapcard
    [ -n "$last" ] && [ "$last" = "$made" ] && break
    [ "$waited" -lt 60 ] && sleep 1
  done
  changes=$(grep -c '^vk window: surface changed ' "$OUT/map-card.txt")
  echo "map: the quests' card and back five times: $changes surface changes, the last ${last:-none}; the core's output after it ${made:-none made} (read $waited s after the last step)"
  grep -E '^vk (swapchain|retarget):' "$OUT/map-card.txt" | head -3
  # the core's window, surface and output lines from the last surface change but two on (D9's finder: whether the
  # output made at the card's size after the window came back was asked for the card or for the whole window)
  awk '/^vk window: surface changed / { n++ } { line[NR] = $0; at[NR] = n } END { for (i = 1; i <= NR; i++) if (at[i] >= n - 2) print "map card: " line[i] }' \
    "$OUT/map-card.txt" | tail -40
  [ -n "$last" ] && [ "$last" = "$made" ] ||
    { echo "MAP FAILED: after the quests' card the core's output is ${made:-none} for a window of ${last:-?} after 60 s (D9)"; FAIL=1; }
  adb exec-out screencap -p > "$OUT/map-card.png"
  vk_crashes mapcard; vk_anr mapcard
}

# The hidden phase with the surface kept (the review of hidden, part 2b's point 4). On the emulator the home key's stop
# destroys the surface before the core hears `vk hidden: on`, so the pass above draws no frame whatever the core's
# hiding does. Here the map hides the core itself while the activity stays resumed (atlas.vk.script hidden: mapview's
# HiddenScript, once the home's first picture is final, for 20 s), and the phase swipes it meanwhile, which asks for
# frames: none may come between `vk hidden: on` and `off`. Shown again, the core's first frame (its `vk hidden: back`
# line) is at the camera the swipe left (the script's `shown again` line) and begins within a frame's time of `off`: the
# home's own (the median of its last three before the hide) and a refresh, on the core's clock.
hidden_kept() {
  local frames frame_ms bound back begun own from left drew pid off i
  vk_launch mapkept --es atlas.screen home --ez atlas.ci true --ez atlas.vk.ci true --es atlas.vk.script hidden
  # as long as the script may take to hide: HiddenScript's WAIT_MS for a final picture, then its SETTLE_MS (each poll a
  # second at least)
  if ! wait_line mapkept 302 "vk hidden: on"; then
    echo "MAP FAILED: the hidden script did not hide the core within 300 s ($(since_marker mapkept | grep -o 'vk script: .*' | tail -1))"
    FAIL=1
    return
  fi
  pid=$(app_pid)
  hidden_memory "$pid" "the surface kept, read at the hide"
  hidden_ticks "$pid" from
  frame_ms=$(vk_frame_ms mapkept)
  adb shell input swipe 540 1500 540 900 300
  # The return is the script's (HiddenScript.HIDDEN_MS), so the CPU's second reading is the last one taken before
  # `vk hidden: off` came: each poll reads, then looks.
  off=
  for i in $(seq 1 60); do
    hidden_ticks "$pid" next
    since_marker mapkept | grep -q 'AtlasMap: vk hidden: off' && { off=1; break; }
    mv "$OUT/.hidden-next" "$OUT/.hidden-to"
    sleep 1
  done
  [ -n "$off" ] || { echo "MAP FAILED: no 'vk hidden: off' within 60 s of the hide (the hidden script)"; FAIL=1; return; }
  wait_line mapkept 30 "vk hidden: back" || { echo "MAP FAILED: no frame within 30 s of 'vk hidden: off' with the surface kept"; FAIL=1; }
  frames=$(since_marker mapkept | sed -n '/AtlasMap: vk hidden: on/,/AtlasMap: vk hidden: off/p' | grep -c 'AtlasMap: vk frame ')
  from=$(since_marker mapkept | grep -m1 -o 'vk script: hidden for .*' | sed 's/.* at //' | tr -d '\r')
  left=$(since_marker mapkept | grep -m1 -o 'vk script: shown again, .*' | sed 's/.* at //' | tr -d '\r')
  back=$(since_marker mapkept | grep -m1 -o 'vk hidden: back, .*' | tr -d '\r')
  drew=$(echo "$back" | sed -n 's/.* at \([-0-9.]*,[-0-9.]*\),.*/\1/p')
  begun=$(echo "$back" | sed -n 's/.*, begun \([0-9.]*\) ms after off.*/\1/p')
  own=$(echo "$back" | sed -n 's/.*, its own \([0-9.]*\) ms.*/\1/p')
  # a frame's time: the home's own at the median of its last three before the hide (the larger of CPU and GPU), and the
  # refresh a vsync may wait for (60 Hz on the emulator)
  bound=$((frame_ms + 17))
  echo "map: hidden with the surface kept: $frames frames drawn while hidden, the swipe took the camera from ${from:-?} to ${left:-?}; back: the first frame begun ${begun:-never} ms after 'vk hidden: off' (at most $bound: the home's frames $frame_ms ms at the median, and a refresh), its own ${own:-?} ms, at ${drew:-?}"
  hidden_cpu "the surface kept, a swipe" 300
  [ "$frames" -eq 0 ] || { echo "MAP FAILED: the core drew $frames frames while hidden with its surface kept (none, ENGINE.md's audit B1)"; FAIL=1; }
  [ -n "$left" ] && [ "$from" != "$left" ] || { echo "MAP FAILED: the swipe did not move the camera while hidden (${from:-?} to ${left:-?})"; FAIL=1; }
  echo "${drew:-x} ${left:-y}" | awk '{ split($1, a, ","); split($2, b, ","); d1 = a[1] - b[1]; d2 = a[2] - b[2]
    exit !($1 != "x" && $2 != "y" && d1 * d1 < 1e-10 && d2 * d2 < 1e-10) }' ||
    { echo "MAP FAILED: the first frame back is not at the camera the swipe left (${drew:-none} against ${left:-none})"; FAIL=1; }
  [ -n "$begun" ] && awk -v b="$begun" -v m="$bound" 'BEGIN { exit !(b <= m) }' ||
    { echo "MAP FAILED: the first frame back began ${begun:-never} ms after 'vk hidden: off' (at most $bound, a frame's time)"; FAIL=1; }
  since_marker mapkept | grep -E 'AtlasMap: vk (hidden|script)' | sed 's/.*AtlasMap: //' > "$OUT/map-hidden-kept.txt"
  vk_crashes mapkept; vk_anr mapkept
}

# The phone's own way to its map (ENGINE.md step 3, one pack per country), which nothing above takes: CI's runs draw the
# canal ring put on the device and build no windows (atlas.ci). Here the app opens the home as a phone does (atlas.bench,
# the bench shortcut's: the Westerkerk, and no CI run, so the windows are taken), its data cleared and the canal ring
# moved aside, and the Westerkerk's window must come from the Netherlands' tiles on GitHub (its `vk window <id>: <n>
# bytes from the tiles of netherlands` line) and the core draw a complete frame, within MAP_TILES_WAIT seconds (180) each.
# Alpha 22 was published without this, and on the user's phone the Westerkerk stayed with today's map (30 October). A
# published list with no tiles of this core's version (its `vk windows:` line: "its own: none") fails at once: every
# window would be built on the phone, so the Netherlands is republished at this core (packs.yml) and the job run again,
# and the nightly tags no alpha before. The lines go to map-tiles.txt (the core's version and the tiles published, each
# window and the first frame), the screen to map-tiles.png.
# Why the phone could not read the published list of packs (map_tiles), or nothing: the phases after it that need the
# list, or the phone's connection it came over, are left out with one FAILED line each that names it, so the part ends
# with its failure well inside the job's 60 minutes (Android 45257232732, 23 November: the world's five waits after it
# ran 45 minutes into the job's limit, and the run said "cancelled").
NO_LIST=
map_tiles() {
  local wait=${MAP_TILES_WAIT:-180} line
  adb shell mv /data/local/tmp/atlas /data/local/tmp/atlas.aside 2>/dev/null
  fresh_state
  vk_launch maptiles --es atlas.screen home --ez atlas.bench true
  wait_line maptiles "$wait" "vk windows: "
  line=$(since_marker maptiles | grep -m1 -o 'vk windows: .*' | tr -d '\r')
  if [ -z "$line" ]; then
    echo "MAP FAILED: the published list of packs was not read within $wait s"; FAIL=1
    NO_LIST="the published list of packs was not read within $wait s (map_tiles)"
  elif [[ $line == *"its own: none"* ]]; then
    echo "map: $line"
    echo "MAP FAILED: packs-latest holds no tiles of this core: republish the Netherlands at this core (packs.yml), then run this job again"
    FAIL=1
  else
    echo "map: $line"
    if wait_line maptiles "$wait" "bytes from the tiles of netherlands"; then
      echo "map: $(since_marker maptiles | grep -m1 -o 'vk window .* bytes from the tiles of netherlands.*')"
    else
      echo "MAP FAILED: no window from the Netherlands' tiles within $wait s"; FAIL=1
    fi
    wait_line maptiles "$wait" "vk first frame" && echo "map: tiles' $(since_marker maptiles | grep -m1 -o 'vk first frame .*')" ||
      { echo "MAP FAILED: no frame of the Netherlands' tiles within $wait s"; FAIL=1; }
  fi
  since_marker maptiles | grep -E 'AtlasMap: vk (windows?|first frame|map)' | sed 's/.*AtlasMap: //' > "$OUT/map-tiles.txt"
  adb exec-out screencap -p > "$OUT/map-tiles.png"
  vk_crashes maptiles; vk_anr maptiles
  adb shell am force-stop $PKG
  adb shell mv /data/local/tmp/atlas.aside /data/local/tmp/atlas 2>/dev/null
}
if has_phase map; then
  map_phase
  adb logcat -d > "$OUT/logcat.map.txt"
fi

# --- the world beyond the countries (ENGINE.md steps 5 and 6) --------------------------------------------------------

# The world as a phone takes it from the release world-latest points at, as the map's phase takes the Netherlands' tiles
# from packs-latest: the app's data cleared and the home opened on the Westerkerk (atlas.ci: the canal ring put on the
# device) with the world's fetch on (atlas.ci.world: CI's other runs ask no server for it, as they build no windows),
# and the world script (atlas.vk.script world) out to 25 km pitched 60° (the canal ring's tiles beside the world) and
# to 100 km pitched 30°. world.json's release, its world.idx and its globe must come at the first start (`vk world:
# world.idx (<n> packs) and world-globe.atlas of <release> on the phone`, the release world-latest's world.json names),
# the heads of the packs the views reach (`vk world: the head of world/<z>/<x>/<y> …`) and the chunks of the tiles they
# want by ranges (`vk world: <n> chunks (<k> kB) in <m> ranges on the phone`, n at least 1), and each view's picture be
# final with the core's last rest there saying the world drew it (`vk tiles … held 0 world <n> drawn finest <z> wanted 0
# bare 0`: every tile it wants resident, none held back for room, no cell without one; at 100 km a level of the block's
# packs, 6 or finer, where the globe holds L0 to L3), with no crash or ANR. Then 12 km over Lille, outside the countries
# (ENGINE.md step 3): no country's levels are there, so the world draws under the core's cover within the levels' 18 km
# too, its picture final and its last rest saying so (`… held 0 world <n> drawn finest <z> wanted 0 bare 0 under land
# <m>`, a fine pack's level, 9 to 11). Then 12 km over Antwerp, within the Netherlands' box beyond its border: the
# country's tiles' index, read as the first camera within the box asked (`vk windows: the tiles' index of netherlands on
# the phone, <n> tiles …`), lists no window there, so no levels are counted (`vk script: beyond the border: levels at
# the start netherlands, at <lat>,<lon> in the box of netherlands none`) and the world draws under the cover as over
# Lille. The lines go to world.txt, the screens to world-25km.png, world-100km.png, world-under-12km.png and
# world-beyond-12km.png. Once world.idx came, the rest of the phase has WORLD_AFTER_S seconds (900: it took 5.7 minutes
# on 28 November, twice), so a connection that fails after it ends the phase there rather than the job's time.
WORLD_LATEST=https://github.com/atlas-maps-app/Atlas/releases/download/world-latest
# Whether line $3 came since marker $1 within $2 s and before the world phase's deadline (WORLD_DEADLINE, on the shell's
# clock); one that ends at the deadline says so (WORLD_OUT).
world_line() {
  local until=$((SECONDS + $2))
  [ "$until" -le "$WORLD_DEADLINE" ] || until=$WORLD_DEADLINE
  while :; do
    since_marker "$1" | grep -q -e "$3" && return 0
    [ "$SECONDS" -lt "$until" ] || break
    sleep 1
  done
  [ "$until" -lt "$WORLD_DEADLINE" ] || WORLD_OUT=1
  return 1
}
world_phase() {
  local release km next line rest at drawn finest wanted bare land held chunks n k r after=${WORLD_AFTER_S:-900} came
  if [ -n "$NO_LIST" ]; then
    echo "WORLD FAILED: left out, as $NO_LIST: the phone fetches the world over the same connection, and its view beyond the border reads the Netherlands' tiles' index through the list"
    FAIL=1
    return
  fi
  release=$(curl -sfL --retry 5 --retry-all-errors --max-time 60 "$WORLD_LATEST/world.json" |
    python3 -I -c 'import json, sys; print(json.load(sys.stdin)["release"])' 2>/dev/null)
  if [ -z "$release" ]; then
    echo "WORLD FAILED: world-latest's world.json did not come or names no release"; FAIL=1
    return
  fi
  echo "world: world-latest is $release"
  fresh_state
  vk_launch world --es atlas.screen home --ez atlas.ci true --ez atlas.ci.world true --ez atlas.vk.ci true --es atlas.vk.script world
  if wait_line world 300 "vk world: world.idx"; then
    came=$SECONDS
    WORLD_DEADLINE=$((came + after)) WORLD_OUT=
    line=$(since_marker world | grep -m1 -o 'vk world: world.idx.*')
    echo "world: ${line#vk world: }"
    [[ $line == *" of $release on the phone" ]] || { echo "WORLD FAILED: the phone took another release than world-latest's $release"; FAIL=1; }
  else
    echo "WORLD FAILED: world.idx and the globe were not on the phone within 300 s: the world's views are left out, as each waits on them"
    FAIL=1
    since_marker world | grep -E 'AtlasMap: vk (world|script|windows|first frame|map)' | sed 's/.*AtlasMap: //' > "$OUT/world.txt"
    vk_crashes world; vk_anr world
    adb shell am force-stop $PKG
    return
  fi
  for km in 25 100; do
    if [ "$km" = 25 ]; then next="world out to 100 km"; else next="world under out to 12 km"; fi
    # the script waits up to 300 s for the packs' heads, then 300 s for the picture, and holds it 15 s
    if ! world_line world 700 "vk script: world at $km km "; then
      echo "WORLD FAILED: the world script did not reach its view at $km km"; FAIL=1; break
    fi
    line=$(since_marker world | grep -m1 -o "vk script: world at $km km .*")
    adb exec-out screencap -p > "$OUT/world-${km}km.png"
    echo "world: ${line#vk script: }"
    [[ $line == *" final" ]] || { echo "WORLD FAILED: the picture at $km km was not final"; FAIL=1; }
    # the core's last rest at the view, once the script has moved on from it
    world_line world 60 "vk script: $next\$" || echo "world: the script did not move on from $km km within 60 s"
    rest=$(since_marker world | sed -n "/vk script: world out to $km km\$/,/vk script: $next\$/p" |
      grep -o 'vk tiles .* world [0-9]* drawn .*' | tail -1)
    echo "world: at $km km, the last rest: ${rest:-none}"
    at=$(sed -n 's/.* world \([0-9]*\) drawn finest \([0-9]*\) wanted \([0-9]*\) bare \([0-9]*\).*/\1 \2 \3 \4/p' <<< "$rest")
    read -r drawn finest wanted bare <<< "${at:-0 0 -1 -1}"
    # the world's tiles held back for room (WorldFrame::held), its heap's words before its own
    held=$(sed -n 's/.* held \([0-9]*\) world [0-9]* drawn .*/\1/p' <<< "$rest")
    if [ "$drawn" -lt 1 ] || [ "$wanted" != 0 ] || [ "$bare" != 0 ] || [ "${held:-0}" != 0 ]; then
      echo "WORLD FAILED: at $km km the core's last rest did not draw the world whole (${rest:-no rest line with the world})"; FAIL=1
    fi
    if [ "$km" = 100 ] && [ "$finest" -lt 6 ]; then
      echo "WORLD FAILED: at 100 km the world drew no level of the block's packs (its finest L$finest)"; FAIL=1
    fi
  done
  # outside the countries: the world under the core's cover, 12 km over Lille
  if world_line world 700 "vk script: world under at 12 km "; then
    line=$(since_marker world | grep -m1 -o "vk script: world under at 12 km .*")
    adb exec-out screencap -p > "$OUT/world-under-12km.png"
    echo "world: ${line#vk script: }"
    [[ $line == *" final" ]] || { echo "WORLD FAILED: the picture under the cover at 12 km was not final"; FAIL=1; }
    world_line world 60 "vk script: world beyond the border out to 12 km\$" || echo "world: the script did not move on from Lille within 60 s"
    rest=$(since_marker world | sed -n "/vk script: world under out to 12 km\$/,/vk script: world beyond the border out to 12 km\$/p" |
      grep -o 'vk tiles .* world [0-9]* drawn .*' | tail -1)
    echo "world: under the cover at 12 km, the last rest: ${rest:-none}"
    at=$(sed -n 's/.* world \([0-9]*\) drawn finest \([0-9]*\) wanted \([0-9]*\) bare \([0-9]*\) under land \([0-9]*\).*/\1 \2 \3 \4 \5/p' <<< "$rest")
    read -r drawn finest wanted bare land <<< "${at:-0 0 -1 -1 -1}"
    held=$(sed -n 's/.* held \([0-9]*\) world [0-9]* drawn .*/\1/p' <<< "$rest")
    if [ "$drawn" -lt 1 ] || [ "$wanted" != 0 ] || [ "$finest" -lt 9 ] || [ "${held:-0}" != 0 ]; then
      echo "WORLD FAILED: at 12 km over Lille the core's last rest did not draw the world under its cover (${rest:-no rest line with the world})"; FAIL=1
    fi
  else
    echo "WORLD FAILED: the world script did not reach its view under the cover at 12 km"; FAIL=1
  fi
  # within the Netherlands' box beyond its border: 12 km over Antwerp, where the country's tiles' index lists no window
  if world_line world 1000 "vk script: world beyond the border at 12 km "; then
    line=$(since_marker world | grep -m1 -o "vk script: world beyond the border at 12 km .*")
    adb exec-out screencap -p > "$OUT/world-beyond-12km.png"
    echo "world: ${line#vk script: }"
    [[ $line == *" final" ]] || { echo "WORLD FAILED: the picture beyond the border at 12 km was not final"; FAIL=1; }
    levels=$(since_marker world | grep -m1 -o "vk script: beyond the border: .*")
    echo "world: ${levels#vk script: }"
    since_marker world | grep -m1 -o "vk windows: the tiles' index of netherlands .*" | sed 's/^/world: /'
    if [[ $levels != *"levels at the start netherlands, at "*" in the box of netherlands none" ]]; then
      echo "WORLD FAILED: the Netherlands' tiles' index did not say that its levels end before Antwerp (${levels:-no line})"; FAIL=1
    fi
    world_line world 60 "vk script: back\$" || echo "world: the script did not move on from Antwerp within 60 s"
    rest=$(since_marker world | sed -n "/vk script: world beyond the border out to 12 km\$/,/vk script: back\$/p" |
      grep -o 'vk tiles .* world [0-9]* drawn .*' | tail -1)
    echo "world: beyond the border at 12 km, the last rest: ${rest:-none}"
    at=$(sed -n 's/.* world \([0-9]*\) drawn finest \([0-9]*\) wanted \([0-9]*\) bare \([0-9]*\) under land \([0-9]*\).*/\1 \2 \3 \4 \5/p' <<< "$rest")
    read -r drawn finest wanted bare land <<< "${at:-0 0 -1 -1 -1}"
    held=$(sed -n 's/.* held \([0-9]*\) world [0-9]* drawn .*/\1/p' <<< "$rest")
    if [ "$drawn" -lt 1 ] || [ "$wanted" != 0 ] || [ "$finest" -lt 9 ] || [ "${held:-0}" != 0 ]; then
      echo "WORLD FAILED: at 12 km over Antwerp the core's last rest did not draw the world under its cover (${rest:-no rest line with the world})"; FAIL=1
    fi
  else
    echo "WORLD FAILED: the world script did not reach its view beyond the border at 12 km"; FAIL=1
  fi
  world_line world 300 "vk script done" || { echo "WORLD FAILED: the world script did not finish"; FAIL=1; }
  echo "world: the views took $((SECONDS - came)) s after world.idx came (at most $after)"
  [ -z "$WORLD_OUT" ] || { echo "WORLD FAILED: the $after s after world.idx came ran out: the views not reached by then waited no longer"; FAIL=1; }
  since_marker world | grep -E 'AtlasMap: vk (world|script|tiles|windows|first frame|map|cover)' | sed 's/.*AtlasMap: //' > "$OUT/world.txt"
  if grep -q '^vk world: the head of world/.* on the phone$' "$OUT/world.txt"; then
    echo "world: $(grep -c '^vk world: the head of world/.* on the phone$' "$OUT/world.txt") packs' heads, the first $(grep -m1 '^vk world: the head of ' "$OUT/world.txt" | sed 's/^vk world: the head of //')"
  else
    echo "WORLD FAILED: no pack's head came (no 'vk world: the head of …' line)"; FAIL=1
  fi
  chunks=$(sed -n 's/^vk world: \([0-9]*\) chunks (\([0-9]*\) kB) in \([0-9]*\) ranges on the phone$/\1 \2 \3/p' "$OUT/world.txt" |
    awk '{ n += $1; k += $2; r += $3 } END { if (NR) printf "%d %d %d", n, k, r }')
  read -r n k r <<< "${chunks:-0 0 0}"
  if [ "$n" -gt 0 ]; then
    echo "world: $n chunks ($k kB) in $r ranges"
  else
    echo "WORLD FAILED: no tile's chunk came (no 'vk world: <n> chunks … on the phone' line with n above 0)"; FAIL=1
  fi
  grep '^vk world: .*not \(fetched\|kept\|opened\)\|^vk world: .* refused' "$OUT/world.txt" | head -5 | sed 's/^/world: /'
  vk_crashes world; vk_anr world
  adb shell am force-stop $PKG
}
if has_phase world; then
  world_phase
  adb logcat -d > "$OUT/logcat.world.txt"
fi

# --- the truth phase: the same frames as a phone runs them -------------------------------------------------------------

# One build's home runs, each from the installed state: as installed, then after ART has compiled the app
# (`speed`, about what a phone reaches after its background dexopt). $1 is the build's name, $2 its APK.
truth_runs() {
  local build=$1 s
  install_apk "$2" || { echo "INSTALL FAILED: $2"; FAIL=1; return 1; }
  read_perms
  [ "$build" = bench ] && adb shell dumpsys package $PKG | grep -q "DEBUGGABLE" && echo "WARNING: the bench build is debuggable"
  [ "$build" = bench ] && glcaps
  measure home "$build-installed" fresh
  adb shell am force-stop $PKG
  adb shell cmd package compile -m speed -f $PKG > "$OUT/compile-$build.txt" 2>&1
  echo "compile $build: $(tr -d '\r' < "$OUT/compile-$build.txt" | tail -1)"
  measure home "$build-speed" fresh
}

# The device's facts and GL capabilities: the glcaps screen logs them as "glcaps name: value".
glcaps() {
  local i
  adb shell am force-stop $PKG
  adb shell log -t AtlasMap "run-marker glcaps"
  adb shell am start -W -n $PKG/.MainActivity --es atlas.screen glcaps > /dev/null
  for i in $(seq 1 30); do since_marker glcaps | grep -q "glcaps done" && break; sleep 1; done
  since_marker glcaps | grep "AtlasMap: glcaps " | sed 's/.*AtlasMap: glcaps //' | grep -v '^done$' > "$OUT/glcaps.txt"
  [ -s "$OUT/glcaps.txt" ] || echo "gl: no glcaps lines in logcat" > "$OUT/glcaps.txt"
  adb exec-out screencap -p > "$OUT/glcaps.png"
}

# A simpleperf profile of the bench build's first home frame from the installed state, after the speed compile. The bench
# build is profileable, so `--app` works without root; root (the emulator's google_apis image has it) also shows the
# kernel. simpleperf starts first and waits for the app, so the profile covers the whole cold start up to the frame.
profile_home() {
  local label=bench-profile-home sp=simpleperf rec i abi ndk dir
  adb root >/dev/null 2>&1; adb wait-for-device; sleep 3
  if ! adb shell 'command -v simpleperf' >/dev/null 2>&1; then
    # An image without simpleperf: the NDK's, for the device's ABI.
    abi=$(adb shell getprop ro.product.cpu.abi | tr -d '\r')
    case "$abi" in arm64*) dir=arm64 ;; armeabi*) dir=arm ;; x86_64) dir=x86_64 ;; *) dir=x86 ;; esac
    ndk=${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}}
    if [ -n "$ndk" ] && [ -f "$ndk/simpleperf/bin/android/$dir/simpleperf" ]; then
      adb push "$ndk/simpleperf/bin/android/$dir/simpleperf" /data/local/tmp/simpleperf >/dev/null && adb shell chmod 755 /data/local/tmp/simpleperf
      sp=/data/local/tmp/simpleperf
    else
      echo "simpleperf skipped: the device has none and no NDK was found" > "$OUT/home.simpleperf.txt"; return
    fi
  fi
  adb shell am force-stop $PKG
  fresh_state
  adb shell rm -f /data/local/tmp/home.perf.data /data/local/tmp/home.samples.txt
  adb shell log -t AtlasMap "run-marker $label"
  adb shell "$sp record --app $PKG -e cpu-clock -f 250 --call-graph dwarf,8192 --duration $((WAIT + 60)) -o /data/local/tmp/home.perf.data" > "$OUT/home.simpleperf.record.txt" 2>&1 &
  rec=$!
  sleep 3
  adb shell am start -n $PKG/.MainActivity --es atlas.screen home --ez atlas.ci true > /dev/null
  wait_frame "$label" quiet
  # Stop recording once the frame is drawn (simpleperf writes the file on SIGINT), and give it time to unwind.
  adb shell "kill -INT \$(pidof simpleperf) 2>/dev/null" >/dev/null 2>&1
  for i in $(seq 1 300); do kill -0 $rec 2>/dev/null || break; sleep 2; done
  kill $rec 2>/dev/null
  $LIMIT adb shell "$sp report-sample -i /data/local/tmp/home.perf.data --show-callchain -o /data/local/tmp/home.samples.txt" > "$OUT/home.simpleperf.report.txt" 2>&1
  adb pull /data/local/tmp/home.samples.txt "$OUT/home.samples.tmp" >/dev/null 2>&1
  {
    echo "simpleperf profile of the bench build's first home frame (installed state, speed-compiled), frame drawn: $FRAME_DONE (1 = yes)"
    since_marker "$label" | grep -m1 -o "vk first frame .*"
    echo "(250 Hz with dwarf call graphs on every thread of the app: the frame's times include simpleperf's overhead)"
    grep -i -e "samples recorded" -e "samples lost" -e "error" "$OUT/home.simpleperf.record.txt" | head -5
    echo
    python3 "$HERE/perfsplit.py" "$OUT/home.samples.tmp"
  } > "$OUT/home.simpleperf.txt" 2>&1
  rm -f "$OUT/home.samples.tmp"
  adb shell rm -f /data/local/tmp/home.perf.data /data/local/tmp/home.samples.txt
}

# The first-frame table of the home over its runs, then each run's lines, in home.atlasmap.txt.
RUNS="debug-first debug-installed debug-speed bench-installed bench-speed"
compose() {
  local s=$1 run f m line sum
  {
    echo "Atlas on $(adb shell getprop ro.product.model | tr -d '\r') (API $(adb shell getprop ro.build.version.sdk | tr -d '\r'), $(adb shell getprop ro.product.cpu.abi | tr -d '\r')), first frame of each run."
    echo "first = the core's first complete picture (ms from the process's start, its vk first frame line); drawn = seconds from"
    echo "the start to it on screen; rest = CPU of one core in the ${IDLE} s after it; heap = peak Java heap in use (dumpsys,"
    echo "polled); hwm = the process's peak resident memory."
    printf '  %-16s %7s %-5s %7s %7s %7s %6s\n' run first kind drawn rest heapMB hwmMB
    for run in $RUNS; do
      f="$OUT/$s.$run.atlasmap.txt"; m="$OUT/$s.$run.mem.txt"
      [ -f "$f" ] || continue
      line=$(grep -m1 -o 'vk first frame -*[0-9]* [a-z]*' "$f")
      sum=$(grep -m1 '^summary:' "$m" 2>/dev/null)
      if [ -z "$line" ]; then printf '  %-16s %s\n' "$run" "no frame"; continue; fi
      # shellcheck disable=SC2086
      printf '  %-16s %7s %-5s %7s %7s %7s %6s\n' "$run" $(echo "$line" | awk '{print $4, $5}') \
        "$(echo "$sum" | grep -o 'drawn_s=[^ ]*' | cut -d= -f2)" "$(echo "$sum" | grep -o 'rest_cpu=[^ ]*' | cut -d= -f2)" \
        "$(echo "$sum" | grep -o 'heap_mb=[^ ]*' | cut -d= -f2)" "$(echo "$sum" | grep -o 'hwm_mb=[^ ]*' | cut -d= -f2)"
    done
    for run in $RUNS; do
      f="$OUT/$s.$run.atlasmap.txt"
      [ -f "$f" ] || continue
      echo; echo "=== $run ==="
      [ -f "$OUT/$s.$run.mem.txt" ] && grep -e '^first frame' -e '^at rest' -e '^polled' -e '^ART:' -e '^VmHWM' "$OUT/$s.$run.mem.txt"
      cat "$f"
    done
  } > "$OUT/$s.atlasmap.new"
  mv "$OUT/$s.atlasmap.new" "$OUT/$s.atlasmap.txt"
}

if has_phase truth && [ -n "$BENCH_APK" ] && [ "${ATLAS_BENCH:-1}" != 0 ]; then
  echo "Truth phase: $APK, then $BENCH_APK"
  truth_runs debug "$APK"
  truth_runs bench "$BENCH_APK"
  [ "${ATLAS_PROFILE:-1}" != 0 ] && profile_home
  compose home
  adb logcat -d > "$OUT/logcat.bench.txt"
  # The numbers in the job's log too, so a run can be read without its artifacts.
  echo; sed -n '1,10p' "$OUT/home.atlasmap.txt"
  echo; grep -E '^(device\.(model|soc|cores|cpu|heap|thermal)|app\.|gl\.(version|renderer|highp\.fragment|EXT_multisampled_render_to_texture|KHR_blend_equation_advanced|EXT_shader_framebuffer_fetch|max\.samples):|gl:)' "$OUT/glcaps.txt"
  [ -f "$OUT/home.simpleperf.txt" ] && { echo; sed -n '/^RASTER split/,/^$/p' "$OUT/home.simpleperf.txt"; sed -n '1,3p' "$OUT/home.simpleperf.txt"; }
else
  # No truth phase here: phases.txt says so, for emulator-coverage.
  grep -v -x truth "$OUT/phases.txt" > "$OUT/phases.new"; mv "$OUT/phases.new" "$OUT/phases.txt"
  RUNS="debug-first"
  [ -f "$OUT/home.debug-first.atlasmap.txt" ] && compose home
fi
if [ -s "$OUT/.dumps-failed" ]; then
  echo "DUMP FAILED: $(wc -l < "$OUT/.dumps-failed") dumps of the device's log were not had whole:"; sort "$OUT/.dumps-failed" | uniq -c
  FAIL=1
fi
exit $FAIL
