#!/usr/bin/env python3
"""How many times does a cell get written blank and then written again with text?

That pair is the flicker: the classic writer fills a row with background and puts
the text over it, so a driver that forwards every run it is handed shows both
states.  A driver that diffs shows one.  The pty recording is the evidence, and
this reads it: a virtual cursor over the escape sequences, one entry per run of
printable characters, then a count of runs whose text is blanks immediately
followed (in the same frame, i.e. the very next thing written to that cell) by a
run that lands on the same row and overlaps the columns.

    python3 tools/pty/blankfill.py FILE.raw [FILE2.raw ...]
"""
import re
import sys

CUP = re.compile(rb"\x1b\[(\d+);(\d+)H")
SGR = re.compile(rb"\x1b\[[0-9;]*[A-Za-z]")


def runs(data, cols=80):
    """(x, y, text) for every run of printable characters, cursor tracked."""
    out = []
    x = y = 0
    i = 0
    while i < len(data):
        m = CUP.match(data, i)
        if m:
            y = int(m.group(1)) - 1
            x = int(m.group(2)) - 1
            i = m.end()
            continue
        ch = data[i:i + 1]
        if ch == b"\x1b":
            m = SGR.match(data, i)
            i = m.end() if m else i + 1
            if data[i - 1:i] == b"K":                 # erase to end of line
                out.append((x, y, " " * 1))
            continue
        if ch == b"\r":
            x = 0
            i += 1
            continue
        if ch == b"\n":
            y += 1
            i += 1
            continue
        # a printable run
        j = i
        text = []
        while j < len(data) and data[j:j + 1] not in (b"\x1b", b"\r", b"\n"):
            text.append(chr(data[j]))
            j += 1
        s = "".join(text)
        out.append((x, y, s))
        x += len(s)
        while x >= cols:
            x -= cols
            y += 1
        i = j
    return out


def report(path):
    data = open(path, "rb").read()
    r = runs(data)
    blanks = [e for e in r if e[2].strip() == "" and len(e[2]) > 0]
    # blank run, then the next thing written to the same cell is not blank
    refills = 0
    for k, (x, y, s) in enumerate(r):
        if s.strip() or not s:
            continue
        for x2, y2, s2 in r[k + 1:k + 6]:
            if y2 != y or not s2 or x2 >= x + len(s):
                continue
            if x2 + len(s2) <= x:
                continue
            if s2.strip():
                refills += 1
            break
    print("%s: %d bytes, %d runs, %d blank runs, %d blank-then-text on the same cell"
          % (path, len(data), len(r), len(blanks), refills))


for p in sys.argv[1:]:
    report(p)
