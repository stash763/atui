#!/usr/bin/env bash
# pass.sh -- re-run the Linux-front measurements the 2026-12-13 section of
# TESTING.md is written from, in one command, against a scripted model.
#
#     tools/pty/pass.sh                 # every case
#     tools/pty/pass.sh paste click     # some of them
#     PORT=8230 tools/pty/pass.sh       # if 8123 is taken
#     BINARY=./build-nothreads/atui tools/pty/pass.sh card
#
# What it does: starts tools/pty/model.py (a deterministic tool call and answer,
# no model and no network), writes an ini that points at it with the permission
# mode that asks, runs each case through tools/pty/drive.py -- which puts the
# program in a pty and reads the screen back out of a real terminal emulator --
# and leaves the grids in /tmp/atui-pty-pass/.  Exit status is 0 if everything
# ran; a case that cannot start the program or import pyte says so on its own
# line.
#
# It does not judge the grids.  The measurements are claims about cells -- is the
# question inside the box, is the indent still there on the second wrapped row,
# did that Enter submit -- and the honest reading of those is a human looking at
# the dump with the case's expected result in front of them.  A script that
# grepped for the words would be a test of the words.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
PORT="${PORT:-8123}"
PY="${PYTHON:-}"

# Which front to measure.  The walks and the instrument are the same -- a program
# in a pty, its screen read back out of a terminal emulator -- and what differs is
# the program line and the one thing each front cannot start without:
#
#   FRONT=linux    (default) the binary cmake built
#   FRONT=wincon   the Open Watcom Windows console image (tools/ow/build.sh wincon),
#                  run under wine.  wine is between the pty and a PE32 console
#                  program: that is a check, not a build, and it is a check of the
#                  program's own console calls -- what it draws and what it reads
#                  are its doing, with wine's console implementation answering.
FRONT="${FRONT:-linux}"
case "$FRONT" in
    linux)
        BINARY="${BINARY:-$ROOT/build/atui}"
        ARGS="${ARGS:-}"
        OUT_DEFAULT=/tmp/atui-pty-pass
        cases_default="card cardlong click caret paste dlgkeys dlgkeys_space"
        ;;
    wincon)
        BINARY="${BINARY:-wine}"
        ARGS="${ARGS:-$ROOT/build-ow/wincon/atui.exe}"
        # Two things wine wants that nobody should have to remember on the command
        # line: the prefix every wine run of this repo uses (tools/win/seam_wine.sh
        # defaults to the same one), and no debug output, because this process's
        # stdout is the screen being read.
        export WINEPREFIX="${WINEPREFIX:-$HOME/.local/share/wineprefixes/Win32}"
        export WINEDEBUG="${WINEDEBUG:--all}"
        OUT_DEFAULT=/tmp/atui-pty-pass-wincon
        # Two of the seven walks are not in this list, and both reasons are
        # measurements rather than convenience:
        #   paste -- the case is about a terminal telling the queue where its paste
        #     begins, and this front has no terminal between its keyboard and
        #     itself: ReadConsoleInput hands it records.
        #   click -- wine's console driver does not turn a mouse escape sequence
        #     into a MOUSE_EVENT.  Measured with a probe that prints whatever
        #     ReadConsoleInput returns: an SGR press at 6,13 arrives as keystrokes
        #     with the left-Alt state set (vk=18 ctrl=0x2, then '[' and so on), so
        #     the instrument cannot feed this front a click and the click claim
        #     stays a Linux-front claim.  The probe is in the tree:
        #     tools/win/console_input_probe.cpp, with its answers in its header.
        #     Real mouse input on a real Windows console is the Windows box's to
        #     measure.
        # The wide-character steps of caret.py do run, and they run differently:
        # this front puts one byte in a cell and the console answers a byte it
        # cannot represent with '?', which is the English-only scope
        # WINDOWS_PORT.md records.  What those steps show here is that the caret
        # follows a row the front wrapped, not what it wrapped on.
        cases_default="card cardlong caret dlgkeys dlgkeys_space"
        ;;
    *)
        echo "FRONT=? unknown front '$FRONT' (linux | wincon)" >&2
        exit 2
        ;;
esac
OUT="${OUT:-$OUT_DEFAULT}"

case_want=("$@")
if [ ${#case_want[@]} -eq 0 ]; then
    read -r -a case_want <<< "$cases_default"
fi

command -v "$BINARY" >/dev/null 2>&1 && [ -x "$(command -v "$BINARY")" ] \
    || { echo "no program to run at $BINARY (BINARY=... to point elsewhere)"; exit 2; }
[ -f "$ARGS" ] || [ -z "$ARGS" ] \
    || { echo "no program behind $BINARY: $ARGS (tools/ow/build.sh wincon builds it)"; exit 2; }

# pyte is the one dependency, and it is the instrument rather than a convenience:
# without an independent emulator there is no second opinion about the grid.
if [ -z "$PY" ]; then
    for c in python3 "$HERE/.venv/bin/python"; do
        if command -v "$c" >/dev/null 2>&1 && "$c" -c 'import pyte' >/dev/null 2>&1; then
            PY=$c; break
        fi
    done
fi
if [ -z "$PY" ]; then
    echo "pyte is not installed and it is the instrument.  Make it once:"
    echo "    python3 -m venv $HERE/.venv && $HERE/.venv/bin/pip install pyte"
    echo "or point PYTHON= at an interpreter that has it."
    exit 2
fi

mkdir -p "$OUT"
RUN=$(mktemp -d)
cat > "$RUN/atui.ini" <<INI
[provider:ptychat]
name = ptychat
base_url = http://127.0.0.1:$PORT/v1
api_key =
model = ptychat
models = ptychat

[app]
provider = ptychat

[permissions]
mode = exact
log = false
INI

"$PY" "$HERE/model.py" "$PORT" > "$OUT/model.log" 2>&1 &
MODEL=$!
trap 'kill $MODEL 2>/dev/null; rm -rf "$RUN"' EXIT
sleep 1

# The geometry is part of each measurement, not decoration: the box case needs
# 24 rows because that is the height at which the old box lost its question, and
# the caret case needs 60 columns because that is the width the wide-character
# boundary was walked at.
run_case() {
    local name=$1 rows=$2 cols=$3 f="$HERE/cases/$1.py"
    [ -f "$f" ] || { echo "$name: no such case"; return 1; }
    echo "=== $name (${rows}x${cols}) -> $OUT/$name.txt"
    ATUI_CONFIG="$RUN/atui.ini" "$PY" "$HERE/drive.py" "$BINARY" \
        --rows "$rows" --cols "$cols" --scenario "$f" --args "$ARGS" \
        --record "$OUT/$name.raw" \
        > "$OUT/$name.txt" 2>&1
    local rc=$?
    if [ $rc -ne 0 ]; then
        echo "  INSTRUMENT: drive.py exited $rc; head of its output:"
        head -3 "$OUT/$name.txt" | sed 's/^/  /'
    elif ! grep -q -E '^=== |^--- ' "$OUT/$name.txt"; then
        # A run that printed no grid and no measurement measured nothing, and an
        # empty file next to a zero exit status is how that gets believed.
        echo "  INSTRUMENT: nothing printed -- no grid, no numbers"
    fi
    # The `---` lines are results too: stream.py's whole answer is its byte counts.
    grep -m 8 -E '^=== |^--- ' "$OUT/$name.txt" | sed 's/^/  /'
}

for c in "${case_want[@]}"; do
    case "$c" in
        card|cardlong)     run_case "$c" 24 72 ;;
        click|caret)       run_case "$c" 14 60 ;;
        paste)             run_case "$c" 16 64 ;;
        dlgkeys*)          run_case "$c" 20 70 ;;
        stream)            run_case "$c" 24 80 ;;
        *)                 run_case "$c" 24 80 ;;
    esac
done

echo ""
echo "grids in $OUT -- read them against the expected result at the top of each case file."
