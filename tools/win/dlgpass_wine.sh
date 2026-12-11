#!/usr/bin/env bash
# dlgpass_wine.sh -- the dialog keyboard under wine, driven by real keys.
#
# The same seven sections as tools/win/dlgpass_box.ps1, in the same order, so the two
# records read against each other.  wine carries its own dialog manager -- it is a
# reimplementation, and where the two disagree the Windows 10 image is the authority and
# this is the comparison.  Both are run rather than one standing in for the other because
# that is the only way to know which of them a claim belongs to.
#
# The witnesses are the same as on the box: the front's own hardwwin.log, written in the
# run directory, and `entrydrive focus', a second process.  xtestprobe is the hand, and it
# prints what it sent and nothing more -- it never reports what happened.
#
# What is measured here, in short: that a conversation row is not a dialog (1140 switches,
# 1108 opens DLG_SESSIONS), the Sessions Tab order against the expectation written from
# dialogs.rc before the window exists, what an underlined letter does and does not fire,
# whether Enter and Escape close what they should and what they refuse to, that Prompts'
# &Edit really starts the editor and really freezes the dialog while it lives, and how many
# Escapes it takes after a letter that nothing claims.
#
# There is no photograph section: wine's painting is another implementation's rendering, so
# the pixel question ("did the dialog manager eat the ampersand") is asked of the image, and
# answering it here would only show what wine does with an ampersand.
set -u
export WINEPREFIX="${WINEPREFIX:-$HOME/.local/share/wineprefixes/Win32}" WINEDEBUG=-all DISPLAY="${DISPLAY:-:0}"
RUN="${RUNDIR:-/tmp/opencode/dlgpass}"
ED="${EDRIVE:-/tmp/bccobj/entrydrive.exe}"
APP="${APUI:-/tmp/bccobj/appo/atui.exe}"
PROBE="${PROBE:-/tmp/opencode/xtestprobe}"
INI_SEED="${INI_SEED:-/tmp/opencode/serve/box-atui_cpp.ini}"
INI="$RUN/atui.ini"
LOG="$RUN/hardwwin.log"
mkdir -p "$RUN"
cp "$INI_SEED" "$INI"
cp "$INI" "$INI.orig"
: > "$RUN/pass.txt"

log() { echo "$*" | tee -a "$RUN/pass.txt"; }
# The reader, retried: a busy front answers late, and an answer that arrives late is not a
# refusal.  Silence is written down as an instrument failure rather than as a result.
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
# The hand: one key, and the probe's own line about it.
send() {
  local o
  o=$("$@" 2>&1 | tr -d '\r' | grep -E 'XTEST|nothing sent|no keycode|not present')
  [ -n "$o" ] || o='INSTRUMENT: the probe printed nothing at all'
  printf '%s' "$(printf '%s' "$o" | tail -1)"
}
focus() {
  local o
  o=$(ed focus "$1" | grep 'thread focus' | head -1)
  [ -n "$o" ] || o='INSTRUMENT: no thread-focus line'
  printf '%s' "${o#focus: thread focus }"
}
maplines() { ed focus "$1" | grep -E '^focus: +[0-9]+\['; }
test_dialog() { ed wins | grep -q "\"atui - $1\"" && printf 'yes' || printf 'no'; }
state_of() { ed focus "$1" | grep -E "id=$2([^0-9]|\$)" | head -1 | sed -E 's/^focus: +[0-9]+//'; }
# Opening with its precondition.  Two things are checked, in this order: that no window of
# that title is up BEFORE the command, and that one is up after it.  A modal already up
# disables the frame, and the command then opens nothing at all -- but the title test on its
# own is satisfied by the stale dialog, and a pass that presses keys into "a Sessions window"
# can be pressing into the one it forgot to close.  That is not hypothetical: a draft of this
# pass left a dialog open at the end of one section, and the next section's Escape "failed"
# while a perfectly healthy second dialog sat underneath it, and the record said the dialog
# manager had stopped answering Escape.
open_dialog() {
  if [ "$(test_dialog "$2")" = 'yes' ]; then
    log "    PRECONDITION: a $2 window was already up before menucmd $1; not pressing into it"
    return 1
  fi
  ed menucmd "$1" > /dev/null; sleep 2
  if [ "$(test_dialog "$2")" = 'no' ]; then
    log "    PRECONDITION: menucmd $1 opened no $2 window; not pressing anything"
    return 1
  fi
  return 0
}
# hardwwin.log is opened "w" by the front, so the record of one keystroke is whatever the
# file gained since the last look, not whatever is in it.
OFFSET=0
mark() { OFFSET=$(wc -c < "$LOG" 2>/dev/null || echo 0); }
lognew() {
  local s out
  s=$(wc -c < "$LOG" 2>/dev/null || echo 0)
  out=$(tail -c +$((OFFSET + 1)) "$LOG" 2>/dev/null | tr -d '\r' | grep -v '^wait ' | head -4 | tr '\n' '|')
  OFFSET=$s
  printf '%s' "$out"
}
# One Alt+letter, three witnesses: the front's log, the focused control, and (where the
# caller asks) the control's own state, because toggling a checkbox moves neither of the
# other two.
alt_key() {
  local l=$1 w=$2
  mark
  send $PROBE key "alt-$l" > /dev/null; sleep 1
  local e f
  e=$(lognew); f=$(focus "$w")
  if [ -n "$e" ]; then
    log "    alt-$l : log [$e]  focus $f"
  else
    log "    alt-$l : nothing in the log  focus $f"
  fi
}

pkill -x atui.exe; pkill -x notepad.exe; sleep 1
( cd "$RUN" && ATUI_CONFIG="Z:$INI" setsid nohup timeout 1800 wine "$APP" >/dev/null 2>&1 & )
for i in $(seq 40); do sleep 1; ed geom | grep -q 'frame client' && break; done
log "frame up after ${i}s"
log "  atui.exe   sha256 $(sha256sum "$APP" | cut -d' ' -f1)"
log "  entrydrive sha256 $(sha256sum "$ED" | cut -d' ' -f1)"
log "  probe      sha256 $(sha256sum "$PROBE" | cut -d' ' -f1)"
log "  atui.ini sha256 at start: $(sha256sum "$INI" | cut -c1-16)"
mark

log ''
log '=== 1. what a conversation row does, so the old confusion cannot come back'
log "  windows titled Sessions before: $(test_dialog Sessions)"
ed menucmd 1140 > /dev/null; sleep 2
log '  after menucmd 1140 (kSessRows: a conversation row, not a dialog):'
log "    windows titled Sessions: $(test_dialog Sessions)"
log "    log: $(lognew)"
log "    focus: $(focus atui)"

log ''
log '=== 2. DLG_SESSIONS by the command that opens it (kCmdSessions = 1108, "Manage...")'
log '  expectation from dialogs.rc, written before the window exists: 10 controls;'
log '  the ones that should carry a live stop are list, title edit, New, Rename, Delete, Switch, Cancel = 7'
if open_dialog 1108 Sessions; then
  maplines Sessions | sed 's/^/    /' | tee -a "$RUN/pass.txt"
  stops=$(maplines Sessions | grep -c TABSTOP)
  log "  live stops: $stops (the expectation was 7)"
  log "  what carries one: $(maplines Sessions | grep TABSTOP | sed -E 's/^focus: +[0-9]+\[/[/' | tr '\n' ' ')"
  n=1
  while [ $n -le $((stops + 1)) ]; do
    log "      $(send $PROBE key tab)"; sleep 1
    log "    Tab $n : $(focus Sessions)"
    n=$((n + 1))
  done
  for n in 1 2; do
    log "      $(send $PROBE key shift-tab)"; sleep 1
    log "    Shift+Tab $n : $(focus Sessions)"
  done
  newid=$(maplines Sessions | grep -i '"&\?New"' | sed -E 's/.*id=([-0-9]+).*/\1/')
  log "  the dialog that changes under you: New, id $newid, sent as a button message (BM_CLICK: no reader here gives a child's rectangle to click)"
  mark
  ed dlgclick Sessions "#$newid" > /dev/null; sleep 2
  log "    log: $(lognew)"
  log "    live stops after New: $(maplines Sessions | grep -c TABSTOP) (was $stops)"
  send $PROBE key esc > /dev/null; sleep 1
  log "  windows left after Escape: $(test_dialog Sessions)"
fi

log ''
log '=== 3. Alt+letter pressed in every dialog'
log '  the letters are the ones some control somewhere is named for, plus q, which nothing claims.'
LETTERS="c d e i m n o q r s t y"
for spec in "1106:Switch model:none" "1105:Theme:&Classic &Dark" "1104:Settings:none" "1102:Undo a file change:&Restore &Discard" "1107:Prompts:&Include &Edit &Reload" "1103:Providers:&Resend thinking in history" "1108:Sessions:&New &Rename &Delete"; do
  id=${spec%%:*}; rest=${spec#*:}; name=${rest%%:*}; decl=${rest#*:}
  if ! open_dialog "$id" "$name"; then log "--- $name : skipped, see the PRECONDITION line above"; continue; fi
  log "--- $name (mnemonics declared in the template: $decl)"
  for l in $LETTERS; do
    if [ "$name" = "Prompts" ] && [ "$l" = "e" ]; then
      log '    alt-e : left for section 6: it starts an editor and that one goes last'
      continue
    fi
    alt_key "$l" "$name"
  done
  # Two presses, counted, because a letter nothing claims can leave the frame's menu bar in
  # menu mode and the first Escape then leaves the menu rather than refusing the dialog.  How
  # many it takes is a per-host answer, which is why it is measured on both rather than once.
  send $PROBE key esc > /dev/null; sleep 1
  one=$( [ "$(test_dialog "$name")" = 'no' ] && echo yes || echo no)
  send $PROBE key esc > /dev/null; sleep 1
  two=$( [ "$(test_dialog "$name")" = 'no' ] && echo yes || echo no)
  log "  Escape after the letters: closed on the first press: $one; on the second: $two"
done

log ''
log '=== 4. the two checkboxes three ways, with their own state as the witness'
# A checkbox is the control a keyboard claim gets wrong most easily: toggling it moves the
# focus nowhere and opens and closes nothing, so a witness that watches the window sees an
# inert dialog.  Each is therefore read by `BM_GETCHECK' before, between and after.
for spec in "1107:Prompts:Include the host brief:i" "1103:Providers:Resend thinking in history:r"; do
  id=${spec%%:*}; rest=${spec#*:}; name=${rest%%:*}; rest=${rest#*:}; label=${rest%%:*}; letter=${rest##*:}
  if ! open_dialog "$id" "$name"; then continue; fi
  ctl=$(maplines "$name" | grep -i "$label" | sed -E 's/.*id=([-0-9]+).*/\1/')
  log "--- $name's checkbox, id $ctl, letter $letter"
  log "  open            : $(state_of "$name" "$ctl")"
  send $PROBE key "alt-$letter" > /dev/null; sleep 1
  log "  after alt-$letter : $(state_of "$name" "$ctl")"
  send $PROBE key "alt-$letter" > /dev/null; sleep 1
  log "  after again     : $(state_of "$name" "$ctl")"
  mark
  ed dlgclick "$name" "#$ctl" > /dev/null; sleep 1
  log "  after a click   : $(state_of "$name" "$ctl")  log $(lognew)"
  send $PROBE key esc > /dev/null; sleep 1
  log "  Escape closed it: $( [ "$(test_dialog "$name")" = 'no' ] && echo yes || echo no)"
done

log ''
log '=== 5. Enter and Escape as keys, each step checking its window is there'
log "  atui.ini sha256 before: $(sha256sum "$INI" | cut -c1-16)"
if open_dialog 1108 Sessions; then
  send $PROBE key esc > /dev/null; sleep 1
  log "  Sessions, fresh: Escape closed it: $( [ "$(test_dialog Sessions)" = 'no' ] && echo yes || echo no)"
fi
if open_dialog 1108 Sessions; then
  mark
  send $PROBE key enter > /dev/null; sleep 1
  log "  Sessions, Enter with no row picked: still open $(test_dialog Sessions); log $(lognew)"
  send $PROBE key esc > /dev/null; sleep 1
  log "  Sessions, Escape after that refusal: closed $( [ "$(test_dialog Sessions)" = 'no' ] && echo yes || echo no)"
fi
for spec in "1106:Switch model" "1105:Theme" "1102:Undo a file change" "1103:Providers"; do
  id=${spec%%:*}; name=${spec##*:}
  if ! open_dialog "$id" "$name"; then continue; fi
  mark
  send $PROBE key enter > /dev/null; sleep 1
  log "  $name : Enter closed it: $( [ "$(test_dialog "$name")" = 'no' ] && echo yes || echo no); log $(lognew)"
done
log "  atui.ini sha256 after: $(sha256sum "$INI" | cut -c1-16)"

log ''
log '=== 6. the editor, and whether the dialog is frozen while it lives'
# The witness is the shadow dump, not a keystroke.  `entrydrive grid` posts a message to
# the frame and the frame answers by writing the grid into its own log, so rows appearing
# means the application's thread ran, and rows NOT appearing for three seconds while
# something else is happening means it did not.  A keystroke cannot answer this: a key
# sent to a blocked thread sits in the queue and is processed when the thread returns,
# which is exactly what an earlier draft of this section mistook for a live dialog -- the
# Tab had moved the focus, but only after the editor was gone.
#
# The dialog itself is the control: the same dump is asked for with the modal dialog up
# and the editor not started, and a modal loop is not a blocked thread, so rows are
# expected there.
#
# And no reader call between the editor starting and it dying, which is not shyness but
# the box's own instruction: a draft of this section asked `entrydrive wins` while notepad
# was up, and the reader sat blocked for four and a half minutes -- entrydrive listing the
# desktop sends to the windows it lists, and a target inside system() is not going to
# answer.  It came back when the editor was killed, with the answer, which is the same
# fact as the grid rows in the shape of a hung harness.  Between those two lines the only
# witness allowed is the log file, because reading it needs no reply from anybody.
if open_dialog 1107 Prompts; then
  mark
  ed grid > /dev/null; sleep 2
  log "  with the modal dialog up and nothing else started: $(tail -c +$((OFFSET + 1)) "$LOG" | tr -d '\r' | grep -c '^grid row') grid rows answered in 2 s (a modal loop still runs the thread)"
  mark
  log "      $(send $PROBE key alt-e)"
  sleep 3
  log "  notepad alive: $(pgrep -c -x notepad.exe 2>/dev/null || echo 0)"
  ed grid > /dev/null; sleep 3
  log "  while the editor lives: $(tail -c +$((OFFSET + 1)) "$LOG" | tr -d '\r' | grep -c '^grid row') grid rows answered in 3 s"
  pkill -x notepad.exe 2>/dev/null; sleep 2
  log "  after the kill: $(tail -c +$((OFFSET + 1)) "$LOG" | tr -d '\r' | grep -c '^grid row') grid rows answered in total (the ones queued while blocked arrive now, so a zero above is a wait and not a loss)"
  log "  focus after it all: $(focus Prompts)"
  # Not an Escape: a killed process leaves the foreground where its window was, so a key
  # here can land on nothing.  A posted BM_CLICK reaches the control regardless, and that
  # difference is what this pass is about.
  ed dlgclick Prompts '#2' > /dev/null; sleep 2
  log "  Cancel as a message after the kill: closed $( [ "$(test_dialog Prompts)" = 'no' ] && echo yes || echo no); log $(lognew)"
fi

ed menucmd 1110 > /dev/null; sleep 2
log ''
log "atui left: $(pgrep -c -x atui.exe 2>/dev/null || echo 0); notepad left: $(pgrep -c -x notepad.exe 2>/dev/null || echo 0)"
cp "$INI.orig" "$INI"
log "atui.ini restored from the copy taken before the run: $(sha256sum "$INI" | cut -c1-16)"
