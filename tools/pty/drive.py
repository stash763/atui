#!/usr/bin/env python3
"""Run a terminal program in a pty, feed it a scripted scenario, and print the
grid a real terminal emulator (pyte) has drawn -- including where the emulator
thinks the cursor is.

    python3 tools/pty/drive.py [binary] [--rows N] [--cols N] --scenario FILE

Why the emulator, and not the program's own account of the screen: everything
this measures is a claim about cells -- is the caret in this cell, is the indent
still there on the second wrapped row, is the question inside the box at all.
A program that says it drew a thing and a screen that shows it are two different
facts, and the disagreement between them is the bug class. pyte is an
independent implementation of the same terminal, so a cursor position read out
of it is a position some other code computed from the bytes on the wire.

The scenario file is Python executed in this module's namespace. It sets
`scenario` to a list of steps:

    ("keys", b"...")   write the bytes in ONE write(): a burst, which is what
                       a paste looks like to an input queue that guesses
    ("type", b"...")   one byte per write(), 30 ms apart: what typing looks
                       like.  The difference between the two IS the experiment
                       for anything paste-shaped (see cases/paste.py)
    ("wait", seconds)  pump the output for a while
    ("show", label)    print the grid with the cursor marked `<`, and the
                       emulator's cursor row and column in the heading
    ("do", callable)   run something with this module in scope -- a resize
                       needs `fd`, `screen` and `pump`, which are here

`ATUI_CONFIG` is inherited by the program, so a scenario run points at its own
ini; `tools/pty/pass.sh` writes one and starts the scripted model for you.
"""
import argparse
import fcntl
import os
import pty
import select
import shlex
import struct
import sys
import termios
import time

try:
    import pyte
except ImportError:
    sys.exit("drive.py needs pyte (a terminal emulator): "
             "python3 -m venv .venv && .venv/bin/pip install pyte, then run "
             "this with that interpreter.  tools/pty/pass.sh does both.")

ROWS, COLS = 24, 80
scenario = []


def main(argv=None):
    global ROWS, COLS
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("binary", nargs="?", default="build/atui")
    ap.add_argument("--rows", type=int, default=ROWS)
    ap.add_argument("--cols", type=int, default=COLS)
    ap.add_argument("--scenario", default=os.environ.get("SCENARIO", ""))
    # Arguments for the program, as one shell-quoted string, rather than trailing
    # positionals: the option-then-binary order is what tools/pty/pass.sh already
    # types, and REMAINDER would eat --rows the next time anybody reordered.
    # It exists because the program is not always the only thing in the pty:
    # `--args build-ow/wincon/atui.exe wine` puts a Windows console image behind
    # the same emulator, which is how the Windows front gets measured at all.
    ap.add_argument("--args", default="",
                    help="arguments for the program (one shell-quoted string)")
    ap.add_argument("--record", default="",
                    help="dump the program's raw output bytes to FILE")
    a = ap.parse_args(argv)
    if not a.scenario:
        sys.exit("no scenario: --scenario FILE (or SCENARIO=FILE)")
    ROWS, COLS = a.rows, a.cols
    # The scenario's names have to land in this module's globals, not in main()'s
    # locals: the case calls back into click()/resize() and run() reads the
    # module-level `scenario` it set.
    exec(compile(open(a.scenario).read(), a.scenario, "exec"), globals())
    run(a.binary, shlex.split(a.args), a.record)


fd = None
screen = None

# What the program has written at us, in bytes, and where to dump it.  This is a
# measurement and not a curiosity: "the console front flickers while an answer
# streams" is a claim about how much of the screen it pushes and how often, and
# bytes on the wire is the part of that this box can count (it is how the OS/2
# driver's shadow was justified in the first place -- TESTING.md 2026-12-09).
# `--record FILE` keeps the raw stream next to the grid so a claim about what
# arrived can be re-checked without running the program again.
fed_bytes = 0
fed_reads = 0
recorded = None


def pump(total=0.4):
    """Read whatever the program writes for `total` seconds into the emulator."""
    global fed_bytes, fed_reads
    t0 = time.time()
    while True:
        left = total - (time.time() - t0)
        if left <= 0:
            return
        r, _, _ = select.select([fd], [], [], left)
        if not r:
            return
        try:
            d = os.read(fd, 65536)
        except OSError:
            return
        if not d:
            return
        fed_bytes += len(d)
        fed_reads += 1
        if recorded:
            recorded.write(d)
        stream.feed(d)


def traffic(label, secs, slice=0.5):
    """Pump for `secs` and report what arrived: bytes, reads, and per second.

    A scenario calls this from a ("do", ...) step to measure a window of output,
    which is the only way to ask "how much does this front push while an answer
    streams" without believing the program's own idea of a frame."""
    b0, r0 = fed_bytes, fed_reads
    t0 = time.time()
    while time.time() - t0 < secs:
        pump(slice)
    took = time.time() - t0
    print("--- %s: %d bytes in %d reads over %.1f s = %d B/s"
          % (label, fed_bytes - b0, fed_reads - r0, took,
             (fed_bytes - b0) / took if took else 0))


def show(label):
    # The cursor's visibility is part of the measurement and not an ornament:
    # "the caret is in the middle of the confirmation box" is only a defect if a
    # caret is showing, and a program that hides a cursor but leaves it somewhere
    # surprising is a different claim from one that shows it there.  pyte knows,
    # because hiding it is an escape sequence like everything else on the wire.
    print("=== %s: cursor row %d col %d, %s"
          % (label, screen.cursor.y + 1, screen.cursor.x + 1,
             "hidden" if screen.cursor.hidden else "VISIBLE"))
    for y in range(ROWS):
        line = "".join(screen.buffer[y][x].data for x in range(COLS))
        if y == screen.cursor.y and screen.cursor.x < COLS:
            c = screen.cursor.x
            line = line[:c] + "<" + line[c + 1:]
        print("%2d| %s" % (y + 1, line.rstrip()))


def resize(rows, cols):
    """Signals SIGWINCH by moving the pty's window, and resizes the emulator."""
    global ROWS, COLS
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    ROWS, COLS = rows, cols
    screen.resize(rows, cols)


def click(col, row, steps=None):
    """A click at (col, row), 1-based, as one SGR press and one release."""
    out = [("keys", ("\x1b[<0;%d;%dM" % (col, row)).encode()), ("wait", 0.2)]
    out += [("keys", ("\x1b[<0;%d;%dm" % (col, row)).encode()), ("wait", 0.4)]
    return out


def run(binary, extra=(), record=""):
    global fd, screen, stream, recorded
    if not scenario:
        # An instrument that measures nothing must not look like a pass: this
        # silently produced seven empty grids once.
        sys.exit("the scenario set no steps -- check it assigns `scenario`")
    if record:
        recorded = open(record, "wb", buffering=0)
    pid, fd = pty.fork()
    if pid == 0:
        os.environ["TERM"] = "xterm-256color"
        os.execvp(binary, [binary] + list(extra))
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", ROWS, COLS, 0, 0))
    # Echo off.  A pty echoes what we write back into the stream we read, and an
    # emulator reading that echo moves its own cursor -- every caret measurement
    # here would then be a measurement of the echo and not of the program.
    a = termios.tcgetattr(fd)
    a[3] = a[3] & ~termios.ECHO
    termios.tcsetattr(fd, termios.TCSANOW, a)
    screen = pyte.Screen(COLS, ROWS)
    stream = pyte.ByteStream(screen)

    pump(1.0)
    for what, arg in scenario:
        if what == "keys":
            os.write(fd, arg)
        elif what == "type":
            for i in range(0, len(arg)):
                os.write(fd, arg[i:i + 1])
                pump(0.03)
        elif what == "wait":
            pump(arg)
        elif what == "do":
            arg()
        elif what == "show":
            pump(0.25)
            show(arg)
    os.write(fd, b"\x03")
    pump(0.2)
    # Totalled here rather than per case: the number that matters for a flicker
    # claim is what one answer costs the screen, and that is a difference between
    # two counters, not a property of a grid.
    print("--- total: %d bytes in %d reads from the program" % (fed_bytes, fed_reads))
    if recorded:
        recorded.close()
    try:
        os.kill(pid, 15)
    except Exception:
        pass


if __name__ == "__main__":
    main()
