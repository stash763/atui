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
BINARY="${BINARY:-$ROOT/build/atui}"
PORT="${PORT:-8123}"
OUT="${OUT:-/tmp/atui-pty-pass}"
PY="${PYTHON:-}"

case_want=("$@")
if [ ${#case_want[@]} -eq 0 ]; then
    case_want=(card cardlong click caret paste dlgkeys dlgkeys_space)
fi

[ -x "$BINARY" ] || { echo "no program to run at $BINARY (BINARY=... to point elsewhere)"; exit 2; }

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
        --rows "$rows" --cols "$cols" --scenario "$f" > "$OUT/$name.txt" 2>&1
    local rc=$?
    if [ $rc -ne 0 ]; then
        echo "  INSTRUMENT: drive.py exited $rc; head of its output:"
        head -3 "$OUT/$name.txt" | sed 's/^/  /'
    elif ! grep -q '^=== ' "$OUT/$name.txt"; then
        # A run that printed no grid measured nothing, and an empty file next to
        # a zero exit status is how that gets believed.
        echo "  INSTRUMENT: no grid printed -- nothing was measured"
    fi
    grep -m 4 '^=== ' "$OUT/$name.txt" | sed 's/^/  /'
}

for c in "${case_want[@]}"; do
    case "$c" in
        card|cardlong)     run_case "$c" 24 72 ;;
        click|caret)       run_case "$c" 14 60 ;;
        paste)             run_case "$c" 16 64 ;;
        dlgkeys*)          run_case "$c" 20 70 ;;
        *)                 run_case "$c" 24 80 ;;
    esac
done

echo ""
echo "grids in $OUT -- read them against the expected result at the top of each case file."
