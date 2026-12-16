#!/usr/bin/env python3
"""What the image tells the model about the machine it is on, checked from outside.

A tool description is not documentation: it is the text a model is handed as its
idea of the operating system it is working in.  On 2026-12-15 a Windows session
described the `app_launch` tool with `C:\\OS2\\E.EXE` and the model answered for
OS/2, while the host brief in the same request said Windows and lost -- a concrete
path reads as a fact about the box, and a name does not.  The unit test that
asserts this from the inside (`tool: the text names the platform it runs on` in
tests/selftest.cpp) cannot help the cross images, because they are built without a
test suite at all (measured: the Watcom images answer "this build has no self-test
suite"), so the check for those images has to be the kind that reads the file.

That is what this does, and it is the same posture as tools/pe_imports.py: one
artifact, read on the Linux box that made it, before anybody carries it to a
machine where being wrong costs an afternoon.

    python3 tools/model_text.py --family windows build-ow/win/atui.exe
    python3 tools/model_text.py --family os2     build-ow/os2pm/atui.exe

WHAT IT CAN SEE, AND WHAT IT CANNOT.  It has no idea which strings in an image are
tool descriptions, which are messages for a person, and which are leftovers the
linker kept: it looks at every printable run in the file.  So it is a net with a
short list of marks rather than a parser, and the list is chosen for marks that
have no innocent reading on the wrong platform.  `C:\\OS2` and `eComStation` and
`notepad.exe` are those.  Bare `Windows` is not: it appears in honest text on both
families (a BMP header is a Windows bitmap, and Presentation Manager calls its
windows windows), and a gate that cries wolf is a gate someone turns off.  Backslashes
are stripped from both sides before matching, because the same path is spelled with
one backslash in a message and two in a JSON description, and an escaping accident
should not be a reason a check misses.

A legitimate need to name the other family -- "this is not Windows" is a sentence
OS/2 text has every right to say -- is answered by marking that line as expected,
not by deleting the check.  Nothing needs that today, which is why the exception
list is empty rather than tuned.
"""
import re
import sys


# Marks and the family each one belongs to.  Each says what it would be doing on
# the wrong platform, because "why is this here" is the question a year from now.
MARKS = [
    # OS/2-flavoured text in a Windows image: the shape of the bug this file was
    # written for -- a drive-lettered example pointing at an OS/2 directory, and
    # the two names the OS/2 host brief uses for itself.
    ("os2",     "os/2",         "names the operating system; only the brief says it, and only on OS/2"),
    ("os2",     "ecomstation",  "the OS/2 host brief's own words for the system"),
    ("os2",     "ibm os/2",     "likewise"),
    ("os2",     "c:os2",        "an OS/2 directory in a path example, with or without backslashes"),
    # OS/2 *vocabulary* in a Windows image: two descriptions that were true, and
    # measured, on PM, and named a machine a Windows model has never met -- "how
    # standard PM buttons announce a click" (there is no Presentation Manager
    # there) and "SPIN-family controls keep their own text" (that is the PM class
    # name; the Windows equivalent is another control with another class).  Facts
    # like these are the hard kind to catch, because nothing about them reads as
    # wrong to whoever wrote them.
    ("os2",     "pm button",    "Presentation Manager's buttons; the Windows text says dialog buttons"),
    ("os2",     "spin-family",  "the PM control class by name; Windows' spin control is a different thing"),
    # Windows-flavoured text in an OS/2 image: the same mistake the other way.
    ("windows", "c:windows",    "a Windows directory in a path example"),
    ("windows", "notepad",      "the program the Windows example names"),
    ("windows", "win32",        "the API family by name; the PM image speaks Presentation Manager"),
]

# Two marks this deliberately does NOT carry, and the measurement that settled it.
# Bare `PM` and bare `VIO` are what a first pass reaches for, and both are wrong:
# measured across all four cross images, `vio` occurs in the Windows images inside
# `previous`, and `pm` occurs inside honest English and inside the MZ/PE headers.
# A mark has to have no innocent reading, because a gate that cries wolf is a gate
# somebody turns off -- which is why these two lines name the phrases, not the
# abbreviations.


def ascii_runs(data, min_length=6):
    """Printable ASCII runs, the way `strings` finds them.

    Written here rather than shelling out: this runs on a Linux box, a Windows box
    with Git's bash, and possibly neither with a `strings` in the same shape, and
    nine lines of scanning beats a dependency that differs per host.
    """
    run = []
    for byte in bytearray(data):
        if 0x20 <= byte <= 0x7E:
            run.append(chr(byte))
        else:
            if len(run) >= min_length:
                yield "".join(run)
            run = []
    if len(run) >= min_length:
        yield "".join(run)


def check(path, family):
    with open(path, "rb") as handle:
        data = handle.read()

    # Normalise once per run: backslashes are the same path written two ways, and
    # case is whatever the sentence happened to need.
    haystack = [run.replace("\\", "").lower() for run in ascii_runs(data)]

    offenders = []
    for mark_family, mark, why in MARKS:
        if mark_family == family:
            continue
        needle = mark.replace("\\", "").lower()
        for run in haystack:
            if needle in run:
                offenders.append((mark, why, run))
                break
    return offenders


def main(argv):
    family, paths = None, []
    while argv:
        if argv[0] == "--family":
            family, argv = argv[1].lower(), argv[2:]
        else:
            paths, argv = paths + argv[:1], argv[1:]
    if family not in ("os2", "windows"):
        print("want --family os2|windows")
        return 2

    bad = 0
    for path in paths:
        offenders = check(path, family)
        if offenders:
            bad += len(offenders)
            print("%s: text says this is the other family (%d):" % (path, len(offenders)))
            for mark, why, run in offenders:
                print("    %s -- %s" % (mark, why))
                print("      in: %s" % (run[:200] + ("..." if len(run) > 200 else "")))
        else:
            print("%s: nothing in the image's text belongs to a family other than %s"
                  % (path, family))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
