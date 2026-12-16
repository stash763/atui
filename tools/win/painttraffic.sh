#!/usr/bin/env bash
# painttraffic.sh -- what the windowed front asks of the window, per paint.
#
#   tools/win/painttraffic.sh                       # build-ow/win/atui.exe
#   IMAGE=/tmp/old/atui.exe LABEL=before tools/win/painttraffic.sh
#
# This is the windowed front's version of the byte counter in tools/pty, and it
# exists because that one cannot reach here: a console front writes bytes into a
# pty and traffic() counts them, and a window has no wire.  What corresponds to
# the bytes is the drawing -- the number of times the window is asked to change
# its own pixels, and whether any of those asks is the erase that empties it
# before the ink arrives.  Both are what a person watching a streaming answer
# sees as flicker, and both are countable without watching anything.
#
# The witness is the front's own hardwwin.log, which is written in the run
# directory: `paints` and `run draws` are the work, `draws reached the window` is
# what the window had to do about it.  The stimulus is the same every run --
# window opened, resized a fixed number of times, closed -- because the
# comparison that matters is one image against another, and a resize repaints
# everything the window has while depending on nothing in a session: no model, no
# prompt, no keyboard, no LogonUI holding the mouse.
#
# Two invariants, and the script fails over either:
#
#   one draw per paint    the window should be asked for the copy and nothing else;
#                         a whole-client fill landing on the window is the
#                         halfway state the double buffer exists to hide, which is
#                         the flicker.
#   one bitmap per size   composing should cost a surface per client size, not per
#                         paint; a bitmap per paint is slower than the flicker it
#                         fixes and leaks a GDI object with it.
#
# What this cannot say: that the window looks right.  wine carries its own
# renderer -- it is another implementation, and where the two disagree the Windows
# image is the authority -- so nothing here is read off pixels and no claim about
# appearance belongs to this script.  It says how much the driver asked for.  The
# arithmetic is printed rather than trusted: an unbuffered paint of the same grid
# costs paints + run draws, which is where the before number comes from.
set -u
export WINEPREFIX="${WINEPREFIX:-$HOME/.local/share/wineprefixes/Win32}" WINEDEBUG=-all DISPLAY="${DISPLAY:-:0}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
IMAGE="${IMAGE:-$ROOT/build-ow/win/atui.exe}"
LABEL="${LABEL:-paint}"
ED="${EDRIVE:-/tmp/bccobj/entrydrive.exe}"
CONFIG="${CONFIG:-$ROOT/build-ow/linux/config.ini}"
STEPS="${STEPS:-8}"
SECS="${SECS:-25}"
RUN="${RUN:-/tmp/opencode/painttraffic/$LABEL}"

say() { printf '%s\n' "$*"; }
bail() { say "painttraffic: $*"; exit 2; }

[ -f "$IMAGE" ] || bail "no image at $IMAGE (bash tools/ow/build.sh win)"
[ -f "$ED" ] || bail "no injector at $ED: see tools/bcc/entrydrive.cpp, or point EDRIVE= at one"
command -v wine >/dev/null || bail "wine is not on PATH; the authority for this is a Windows box, not a substitute"

rm -rf "$RUN"; mkdir -p "$RUN"
# A file in the run directory, because a Windows box has no environment to read
# from; a disabled core is enough, since no model is asked for anything here.
if [ -f "$CONFIG" ]; then cp "$CONFIG" "$RUN/config.ini"
else printf '[core]\nenabled=false\n' > "$RUN/config.ini"; fi

cd "$RUN" || exit 2
timeout "$SECS" wine "$IMAGE" >/dev/null 2>&1 &
APP=$!
sleep 8
G=$(wine "$ED" geom 2>/dev/null | tr -d '\r' | head -1)
[ -n "$G" ] || { kill $APP 2>/dev/null; bail "the injector could not see the window"; }
say "painttraffic: $IMAGE"
say "  window: $G"

for i in $(seq 1 "$STEPS"); do
  w=$(( 1000 + (i % 2) * 120 )); h=$(( 680 + (i % 3) * 60 ))
  wine "$ED" framesize "$w" "$h" >/dev/null 2>&1
  sleep 1
done
wine "$ED" close >/dev/null 2>&1
sleep 3
kill $APP 2>/dev/null; wait $APP 2>/dev/null
[ -f hardwwin.log ] || bail "the window opened and left no log: nothing to count"

# The totals.  destroy: carries all three; the destructor's done: lines are the
# fallback, and a run where neither arrived asked for nothing, which is reported
# as an instrument failure rather than as a clean result.
L=$(grep -E "^destroy: [0-9]+ paints|^done: [0-9]+ paints" hardwwin.log | tail -1)
D=$(grep -E "draws reached the window" hardwwin.log | tail -1)
[ -n "$L" ] || bail "no totals in the log: the front neither closed nor reported"
PAINTS=$(printf '%s' "$L" | sed -n 's/.*: \([0-9]*\) paints.*/\1/p')
RUNS=$(printf '%s' "$L" | sed -n 's/.*[0-9] paints, \([0-9]*\) run.*/\1/p')
WANT=$(printf '%s' "$D" | sed -n 's/.*: \([0-9]*\) draws.*/\1/p')
SURFACES=$(grep -c "composing on a" hardwwin.log)
RESIZES=$(grep -c "^resize: grid" hardwwin.log)
say "  stimulus: $RESIZES resize steps, window closed"
say "  paints            $PAINTS"
say "  run draws         $RUNS"
say "  surfaces built    $SURFACES"

[ -n "$WANT" ] || bail "the image does not report what it asks of the window: older than the paint surface, so nothing here can be believed either way"
UNBUF=$(( PAINTS + RUNS ))   # what the same paints cost with no surface: one fill + the runs, on the window
say "  draws to window   $WANT   (unbuffered, the same paints would ask for $UNBUF: one client fill plus the runs)"

rc=0
if [ "$PAINTS" -gt 0 ] && [ "$WANT" -ne "$PAINTS" ]; then
  say "  VERDICT FAIL: the window was asked for more than one draw per paint -- something is being drawn on it instead of copied to it"
  rc=1
fi
if [ "$SURFACES" -gt $(( RESIZES + 2 )) ]; then
  say "  VERDICT FAIL: a surface per paint rather than per client size ($SURFACES for $RESIZES resizes)"
  rc=1
fi
[ "$rc" -eq 0 ] && say "  VERDICT: one copy per paint, a surface per size -- no halfway frame reaches the window"
say "  log: $RUN/hardwwin.log"
exit "$rc"
