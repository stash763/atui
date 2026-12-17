#!/usr/bin/env python3
"""Drive atui's X11 hands inside a nested server, and prove they work.

    Xephyr :1 -screen 800x600 &
    DISPLAY=:1 python3 tools/x11_hands_test.py

Seven acts, each a separate atui run so the only thing carried between them is
the desktop: launch a program, list until its window is there, read what it is
called, give it a name, read the name back, ask it to close, list until it is
gone.  That is the shape of a GUI test on the desktops atui has hands for,
without a click (X11 has none, on purpose) and without pixels.

Two rules in here are not style.

**Run against a nested server, never the session in front of you.**  These acts
change another program's windows, which is what `[permissions] desktop_acts`
exists to make somebody decide.  On a live desktop a wrong handle is a wrong
thing done to a person's session: an earlier version of this test found the
target by diffing the listing before and after the launch and took the first new
handle, which is a guess -- any other client that mapped a window in that window
of time would have been renamed and closed.  It was, in fact, run that way once,
and a MATE session had to be restarted.

**So: identify a window by what it is called, and refuse if the match is not
unique.**  The script looks for the program it launched by title or class, and
exits rather than act unless exactly one window in the nested server matches.
Inside Xephyr that is not pedantry: the server holds what you put in it, so a
unique match is achievable and means the handle is known, not inferred.

The nested server also has no window manager, which is worth knowing when
reading the listing: on a real desktop the window manager reparents, and an Xt
program's name and class sit on a child of the frame that gets listed, while
here the named window is the top level itself.  That difference is why matching
by name is checked on both shapes before anything else is concluded.
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__))))
import tool_matrix as tm

OUT = os.environ.get("ATUI_X11_HANDS_OUT", "/tmp/opencode/x11_hands")
PROGRAM = os.environ.get("ATUI_X11_HANDS_PROGRAM", "/usr/bin/xclock")
MARK = os.environ.get("ATUI_X11_HANDS_MARK", "clock")

TARGET = [x for x in tm.TARGETS if x["name"] == "linux"][0]


def act(label, name, args, unlock=True):
    """One atui run, one tool call, that call's own answer."""
    c = tm.Collector(os.path.join(OUT, "%s.json" % label), act=(name, args))
    names, detail = tm.run_one(TARGET, c, OUT, 60, unlock=unlock)
    if not names:
        return "NO REQUEST: %s" % detail
    return (c.tool_result() or "(no tool result)").strip()


def parse(listing):
    """The listing as top levels, each with the children printed under it."""
    tops = []
    cur = None
    for line in listing.splitlines():
        m = re.match(r"^(0x[0-9a-fA-F]+)\s+(\S+)\s+(\S+)\s+\"(.*?)\""
                     r"(?:\s+class:(\S*))?", line)
        if m:
            cur = {"handle": m.group(1), "title": m.group(4),
                   "cls": m.group(5) or "", "kids": []}
            tops.append(cur)
            continue
        k = re.match(r"^\s+(0x[0-9a-fA-F]+)\s+(\S+)\s+(\S+)\s+\"(.*?)\""
                     r"(?:\s+class:(\S*))?", line)
        if k and cur is not None:
            cur["kids"].append({"handle": k.group(1), "title": k.group(4),
                                "cls": k.group(5) or ""})
    return tops


def matches(w):
    return MARK in (w["title"] + " " + w["cls"]).lower()


def main():
    if os.environ.get("DISPLAY", "").endswith(":0"):
        print("DISPLAY is %s -- a nested server, please (see this file's "
              "docstring)" % os.environ["DISPLAY"])
        return 2
    os.makedirs(OUT, exist_ok=True)

    print("launch -> %s" % act("launch", "app_launch",
                               json_program(PROGRAM)))
    listing = ""
    for _ in range(10):
        time.sleep(1.5)
        listing = act("listing", "windows", '{"children":true}', unlock=False)
        tops = parse(listing)
        if any(matches(t) for t in tops) or \
           any(matches(k) for t in tops for k in t["kids"]):
            break
    print("== listing on this server ==")
    print(listing[:900])

    tops = parse(listing)
    named = [t for t in tops if matches(t)]
    parents = [t for t in tops if any(matches(k) for k in t["kids"])]
    if len(named) + len(parents) != 1:
        print("refusing to act: %d window(s) matched by name and %d are the "
              "parent of one -- the act needs exactly one"
              % (len(named), len(parents)))
        return 1
    target = (named + parents)[0]
    child = target["kids"][0] if target in parents else None
    print("== acting on %s (title %r, class %r)%s =="
          % (target["handle"], target["title"], target["cls"],
             "" if child is None else " and its child " + child["handle"]))

    if child is not None:
        print("read child  -> %s"
              % act("get_child", "app_get_text",
                    '{"handle":"%s"}' % child["handle"]))
    print("read top    -> %s"
          % act("get_top", "app_get_text",
                '{"handle":"%s"}' % target["handle"]))
    print("write top   -> %s"
          % act("set", "app_set_text",
                '{"handle":"%s","text":"atui drove this"}' % target["handle"]))
    print("read back   -> %s"
          % act("get_again", "app_get_text",
                '{"handle":"%s"}' % target["handle"]))
    print("close       -> %s"
          % act("close", "app_close", '{"handle":"%s"}' % target["handle"]))
    for i in range(6):
        time.sleep(1.0)
        if target["handle"] not in act("after", "windows", "{}", unlock=False):
            print("gone        -> %s left the listing after %d s"
                  % (target["handle"], i + 1))
            return 0
    print("gone        -> %s is still listed after 6 s" % target["handle"])
    return 1


def json_program(path):
    return '{"program":"%s"}' % path


if __name__ == "__main__":
    sys.exit(main())
