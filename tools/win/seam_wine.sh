#!/usr/bin/env bash
# seam_wine.sh -- the desktop seam, under wine, with a scripted model.
#
# tools/toolscript_server.py plays the model so the acts are deterministic;
# entrydrive is the witness, the front's hardwwin.log is the transcript
# reader, and the seam's own outputs (the captured .bmp, the window listing
# inside the next request body) are what gets judged. Nothing the injector
# claims counts as a result -- every fact here is read back from an
# independent witness, same rule as dlgpass_wine.sh, whose machinery this
# reuses.
#
# The scripted script (see the server's docstring): screenshot to
# "seam_shot", windows with children, app_launch notepad, app_wait,
# windows again, app_close on the handle parsed from that listing, done.
# The registration witness is the first request body: its `tools` array
# is the front's own statement of what this machine said it could do.
set -u
ROOTDIR=$(cd "$(dirname "$0")/../.." && pwd)
export WINEPREFIX="${WINEPREFIX:-$HOME/.local/share/wineprefixes/Win32}" WINEDEBUG=-all DISPLAY="${DISPLAY:-:0}"
RUN="${RUNDIR:-/tmp/opencode/seampass}"
ED="${EDRIVE:-/tmp/bccobj/entrydrive.exe}"
APP="${APUI:-/tmp/bccobj/appo/atui.exe}"
PORT="${PORT:-8812}"
INI="$RUN/atui.ini"
LOG="$RUN/hardwwin.log"
mkdir -p "$RUN"
cat > "$INI" <<INI
[app]
provider = seam

[provider:seam]
name = seam
base_url = http://10.0.8.2:$PORT/v1
model = toolscript
temperature = 0.0
INI
cp "$INI" "$INI.orig"
: > "$RUN/pass.txt"
rm -f "$RUN/seam_shot.bmp" "$RUN/hardwwin.log"

log() { echo "$*" | tee -a "$RUN/pass.txt"; }
PROBE="${PROBE:-/tmp/opencode/xtestprobe}"
ed() {
  local o n=0
  while [ $n -lt 4 ]; do
    o=$(cd "$RUN" && wine "$ED" "$@" 2>&1 | tr -d '\r')
    [ -n "$o" ] && { printf '%s\n' "$o"; return 0; }
    n=$((n + 1)); sleep 2
  done
  log "  INSTRUMENT: entrydrive [$*] answered nothing in 4 tries"
  return 1
}
# hardwwin.log is opened "w" by the front: read it by offset, so "the grid
# says X" means the grid said X now, not during some earlier moment.
OFFSET=0
mark() { OFFSET=$(wc -c < "$LOG" 2>/dev/null || echo 0); }
lognew() {
  local s out
  s=$(wc -c < "$LOG" 2>/dev/null || echo 0)
  out=$(tail -c +$((OFFSET + 1)) "$LOG" 2>/dev/null | tr -d '\r')
  OFFSET=$s
  printf '%s' "$out"
}

pkill -f toolscript_server.py 2>/dev/null
pkill -x atui.exe; pkill -x notepad.exe; sleep 1
rm -rf "$RUN/req"; mkdir -p "$RUN/req"
(python3 "$ROOTDIR/tools/toolscript_server.py" --listen 0.0.0.0 --port "$PORT" \
    --dir "$RUN/req" > "$RUN/server.log" 2>&1) &
SERVER=$!
sleep 1
( cd "$RUN" && ATUI_CONFIG="Z:$INI" setsid nohup timeout 600 wine "$APP" >/dev/null 2>&1 & )
for i in $(seq 40); do sleep 1; ed geom | grep -q 'frame client' && break; done
log "frame up after ${i}s"
log "  atui.exe   sha256 $(sha256sum "$APP" | cut -d' ' -f1)"
log "  atui.ini   sha256 $(sha256sum "$INI" | cut -c1-16)"

log ''
log '=== the prompt: the scripted server takes it from here'
log '  the permission system asks (mode=agent, and these tools are not the'
log '  judgeable kind): the grid dialog says "Allow this to run?", and Alt+Y'
log '  approves the one call. Every approval is detected in the shadow dump'
log '  and counted, so the pass records which acts needed a human yes.'
mark
ed type seam > /dev/null; sleep 1
ed enter  > /dev/null
CONFIRMS=0
for i in $(seq 120); do
  grep -q 'act 6' "$RUN/server.log" && break
  mark; ed grid > /dev/null; sleep 1
  rows=$(lognew)
  if printf '%s' "$rows" | grep -q 'Allow this to run'; then
    tool=$(printf '%s' "$rows" | grep -o 'run the \\"[^\\]*\\"' | head -1)
    # First try the posted Alt chord: it reaches the field whatever holds
    # the foreground. If that did not clear the box, aim a real key at the
    # frame: a click on its title bar focuses, then Alt+Y lands.
    ( cd "$RUN" && wine "$ED" alt y > /dev/null 2>&1 )
    sleep 1
    mark
    if ed grid > /dev/null 2>&1; then :; fi
    rows=$(lognew)
    if printf '%s' "$rows" | grep -q 'Allow this to run'; then
      # anchor on the colon: geom prints `frame client: ...` first, and only
      # the `frame: x N y M ...` line carries the position (fields 3 and 5).
      gx=$(ed geom | awk '/^frame:/ {print $3 + 80; exit}')
      gy=$(ed geom | awk '/^frame:/ {print $5 + 8; exit}')
      "$PROBE" click "$gx" "$gy" > /dev/null 2>&1; sleep 1
      "$PROBE" key alt-y > /dev/null 2>&1
      log "  confirm (posted Alt+Y missed; used title-click focus + real Alt+Y) at ${i}s"
    fi
    CONFIRMS=$((CONFIRMS + 1))
    log "  confirm #$CONFIRMS ($tool) approved at ${i}s"
  fi
  sleep 1
done
log "script reached: $(grep -oE 'act [0-9]+' "$RUN/server.log" | tail -1) (after ${i}s, $CONFIRMS approvals)"
sleep 2

log ''
log '=== the server saw (its own log, not the injector)'
grep -E 'act |judge|closing' "$RUN/server.log" | sed 's/^/  /'

log ''
log '=== registration: the tools array of request 001'
python3 - "$RUN/req/001.json" <<'PY'
import json, sys
try:
    d = json.load(open(sys.argv[1]))
    names = [t.get('function', {}).get('name', '?') for t in d.get('tools', [])]
    print('  tools:', ' '.join(names))
except Exception as e:
    print('  INSTRUMENT: request 001 unreadable:', e)
PY

log ''
log '=== the acts, from the tool results inside the later requests'
for n in 002 003 004 005 006 007; do
  python3 - "$RUN/req/$n.json" "$n" <<'PY' 2>/dev/null
import json, sys
try:
    d = json.load(open(sys.argv[1]))
    for m in d.get('messages', []):
        if m.get('role') == 'tool':
            c = ' '.join(m.get('content', '').split())
            print('  %s: tool result: %s' % (sys.argv[2], c[:220]))
except Exception:
    pass
PY
done

log ''
log '=== the capture itself'
if [ -f "$RUN/seam_shot.bmp" ]; then
  log "  seam_shot.bmp: $(wc -c < "$RUN/seam_shot.bmp") bytes, sha256 $(sha256sum "$RUN/seam_shot.bmp" | cut -c1-16)"
else
  log "  INSTRUMENT: no seam_shot.bmp in the run directory"
fi

log ''
log '=== the desktop after the script: notepad lives and dies by the seam'
log "  notepad now: $(pgrep -c -x notepad.exe 2>/dev/null || echo 0) (act 5 closed it)"
log "  $(ed wins | head -12)"
log "  atui still up: $(pgrep -c -x atui.exe 2>/dev/null || echo 0)"

log ''
log '=== the transcript as the front sees it'
ed grid > /dev/null; sleep 2
tail -n 40 "$LOG" | grep '^grid row' | sed 's/^grid row[/ ]*/  /' | tail -14

log "  atui.ini sha256 after: $(sha256sum "$INI" | cut -c1-16)"
ed menucmd 1110 > /dev/null; sleep 2
kill "$SERVER" 2>/dev/null
log "atui left: $(pgrep -c -x atui.exe 2>/dev/null || echo 0); notepad left: $(pgrep -c -x notepad.exe 2>/dev/null || echo 0)"
