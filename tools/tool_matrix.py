#!/usr/bin/env python3
"""tool_matrix.py -- what each built image offers a model, asked of the image.

    tools/tool_matrix.py                    # every target this host can run
    tools/tool_matrix.py --only win,wincon  # one or two of them
    tools/tool_matrix.py --list             # the table and the box rows, run nothing

Why asking, and why over the wire.  The answer to "does this image have hands"
is a runtime decision: src/tools/tool_registry.cpp asks the platform layer
(captureAvailable, windowsAvailable, appLaunchAvailable, appPostAvailable) and
only registers what answered yes.  A cross image carries no test suite to print
it, and a static scan of the bytes is worthless here -- measured, on all five
images: every one of them contains every tool's name string, because every tool
translation unit is linked everywhere and the #defines choose which backend
answers.  What is not ambiguous is the request the image itself sends: its
`tools` array is the model's view, in the bytes that decide what the model is
told.  So the endpoint answers with plain text, performs no tool calls, and
keeps the request as the witness.

Expected sets are data here, with how each is known written beside it, because
the point of this file is to make a capability table fail loudly when it drifts:

    linux   measured on this host
    win     measured under wine
    wincon  measured under wine
    era     measured under wine: all 11, and its --act windows lists the desktop.
            It sends nothing if built with BCC_NET=0 -- the network is a build
            option on this route, so the row says which build it measured
    os2, os2pm  NOT measured: no OS/2 emulator here.  Printed as rows saying
            what they should be and how to confirm them, never as a result.

Nothing in the answer is inferred from the source.  A row is either a request
that arrived, or the row says it was not measured.  Each request is also kept as
`<out>/<target>.json`, because the same bytes settle claims about model-visible
text ("does the Windows image still mention a tool that does not exist") without
a test suite inside the image that ships.
"""
import argparse
import json
import os
import re
import shlex
import socket
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# One wire shape, imported rather than retyped: toolscript_server.py is the file
# that got the streamed tool-call chunks into the shape json_extract parses, and
# a second copy of a wire format is a second way to be wrong about it.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolscript_server import sse_tool_call

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# What each target is and how to ask it.  `how` is native or wine; wine needs a
# Windows-style config path (Z:\...) and the console image needs a pty, because
# atui refuses to start where no keyboard is attached -- which is the right
# answer, and the reason the run is wrapped in `script` rather than debugged.
TARGETS = [
    dict(name="linux",  how="native", pty=True,
         image=os.path.join(ROOT, "build", "atui"),
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows"],
         note="measured against the X display this box really has (:0, Xorg 21.1.11; "
              "MATE, from the classes in its own listing -- Marco, Caja, "
              "mate-screensaver): 5 tools, and --act windows listed 14 top-level "
              "windows whose output contained both the ACTIVE and the iconic marker "
              "-- which is what makes this backend's windowStateKnown() an answer "
              "rather than an assumption.  Its screenshot description carries the "
              "other capture clause from the ones win, wincon and era carry: the "
              "window's own pixels, whole under an overlap, where they say the "
              "screen under the rectangle.  Both arms of that promise have now been "
              "seen from outside a test suite; the os2pm arm is the third and last "
              "and needs the box."),
    dict(name="win",    how="wine",
         image=os.path.join(ROOT, "build-ow", "win", "atui.exe"),
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows",
                   "app_launch", "app_close", "app_click", "app_set_text",
                   "app_send_msg", "app_wait"]),
    dict(name="wincon", how="wine", pty=True,
         image=os.path.join(ROOT, "build-ow", "wincon", "atui.exe"),
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows",
                   "app_launch", "app_close", "app_click", "app_set_text",
                   "app_send_msg", "app_wait"],
         note="measured twice, and that is the point of the row.  This image "
              "offered 3 tools; tools/ow/build.sh now compiles it with "
              "-DATUI_HAVE_WIN_DESKTOP=1, and the same probe reports the 11 above. "
              "The reason it used to carry 3 -- screen_none.cpp answering for "
              "\"a session with no desktop\" -- described a case, not this image: a "
              "console session normally has a desktop, and screen_win.cpp asks the "
              "session at run time (GetSystemMetrics), which is how every other "
              "target decides it.  --act windows proves the seam works from a "
              "character-mode process: with a notepad open it listed that window "
              "and its children.  Capture on this row is still unproven (the "
              "approval prompt needs a hand): --act screenshot, at the machine"),
    dict(name="era",    how="wine",
         image="/tmp/bccobj/appo/atui.exe",
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows",
                   "app_launch", "app_close", "app_click", "app_set_text",
                   "app_send_msg", "app_wait"],
         note="measured under wine, of the image tools/bcc/bcc-run.sh gui-app "
              "links today (BCC_NET=1 is the default as of 2026-12-16): 11 tools, "
              "and --act windows listed its own window ACTIVE plus a notepad.  "
              "Before that flip this row read \"no request at all\" -- not a "
              "missing backend, the network compiled out.  The path is gui-app's "
              "object cache rather than build-ow, so the row is only as fresh as "
              "the last gui-app run; if it answers 3 or nothing, rebuild before "
              "believing it."),
    # Not runnable here.  These rows are printed, never asserted.
    dict(name="os2",    how="box",
         image="build-ow/os2/atui.exe",
         expected=["get_time", "edit_file", "run_command"],
         note="derived, not measured: no PM mark, so screen_none.cpp and "
              "appman_none.cpp answer no and the registry offers three tools"),
    dict(name="os2pm",  how="box",
         image="build-ow/os2pm/atui.exe",
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows",
                   "app_launch", "app_close", "app_click", "app_set_text",
                   "app_send_msg", "app_wait"],
         note="derived, not measured: the PM backends answer yes to every "
              "capability; confirm on the box against this list"),
]

INI = """[app]
provider = matrix

[provider:matrix]
name = matrix
base_url = http://{host}:{port}/v1
model = matrix
temperature = 0.0
"""

# A plain content answer, streamed in the shape json_extract reads, with no
# tool_calls: the point is to be asked, not to act.
def sse_done():
    body = {"id": "matrix", "object": "chat.completion.chunk",
            "choices": [{"index": 0, "delta": {"content": "matrix-done"},
                         "finish_reason": "stop"}]}
    return b"data: " + json.dumps(body).encode() + b"\n\n" + b"data: [DONE]\n\n"


class Collector:
    """Dumps each request's tool array, and remembers which target asked.

    One endpoint, several images, so attribution is by arrival order within a
    target's window: the server is started fresh per target run, which is the
    only way a table entry can name the image it came from.

    `act` makes it a scripted model rather than a silent one: a (name, args)
    pair is answered as a tool call on the FIRST request, so the image's second
    request carries what that tool produced.  That is how this file tells
    "registered" from "works" -- see --act.
    """
    def __init__(self, dump_to=None, act=None):
        self.seen = []
        self.bodies = []
        self.dump_to = dump_to
        self.act = act

    def handler(self):
        outer = self

        class H(BaseHTTPRequestHandler):
            def do_POST(self):
                raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
                n = len(outer.bodies)
                # Keep the bytes. The names are the table; the whole request is
                # what a claim about model-visible text is checked against, and a
                # cross image has no test suite to ask -- same reasoning as
                # tools/model_text.py, but about what the image sends rather than
                # what it contains.  The first request keeps the plain name (it is
                # the tool table, the thing this file exists to read); later ones
                # are numbered so a scripted act leaves its result behind too.
                if outer.dump_to:
                    path = outer.dump_to if n == 0 else \
                        outer.dump_to[:-5] + "-%d.json" % (n + 1)
                    with open(path, "wb") as f:
                        f.write(raw)
                try:
                    j = json.loads(raw)
                except Exception:
                    j = None
                outer.bodies.append(j)
                if j is not None:
                    outer.seen.append([t["function"]["name"]
                                       for t in j.get("tools", [])])
                if outer.act and n == 0:
                    blob = sse_tool_call("matrix-act", outer.act[0], outer.act[1])
                else:
                    blob = sse_done()
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Content-Length", str(len(blob)))
                self.end_headers()
                self.wfile.write(blob)

            def log_message(self, *a):
                pass
        return H

    def tool_result(self):
        """What the scripted act came back with, as the image reported it.

        Read out of the request the tool result triggered: the message with
        role "tool".  Nothing here is inferred -- the string is the one the
        model was shown.
        """
        for j in self.bodies[1:]:
            if not j:
                continue
            for m in j.get("messages", []):
                if m.get("role") == "tool":
                    return m.get("content", "")
        return None


def judge_act(name, result, offered, waiting=False):
    """Read one scripted act's result the way the model read it.

    Returns (line, bad).  Every string it keys on is one of the tool's own
    answers (src/tools/windows_tool.cpp is the list for `windows`), so the
    verdict is the image's words rather than a guess about them.
    """
    if result is None:
        if waiting:
            # An approval prompt nobody answered is not evidence about the
            # target, so it is not allowed to be a failure either: the operator
            # who asked for this act is the one who answers it.
            return ("nothing came back, which is what an unanswered approval "
                    "looks like from here -- run it at the machine", False)
        return ("no tool result came back: the turn never ran the tool", True)
    first = result.strip().splitlines()[0] if result.strip() else "(empty)"
    if "unknown tool" in result:
        return ("refused a name out of its own table: %s" % first, True)
    if not offered:
        return ("%s is not in this image's table, and the act asked for it" % name,
                True)
    if name == "windows":
        m = re.match(r"(\d+) top-level window", result.strip())
        if m:
            return ("%s, %d line(s) of listing"
                    % (m.group(0), len(result.strip().splitlines())), False)
        if "not available on this platform" in result:
            return ("the tool is offered and the platform says no -- a promise "
                    "this target cannot keep: %s" % first, True)
        if "no windows found" in result:
            return ("the listing came back empty; in a session with no desktop "
                    "that is the honest answer, anywhere else it is broken: %s"
                    % first, True)
        return ("unexpected answer: %s" % first, True)
    if name == "get_time":
        if result.strip().startswith(name + ":"):
            return ("answered with an error: %s" % first, True)
        return (first, False)
    if name == "app_wait":
        # The whole point of this act is which spelling of a number the image
        # takes, so "waited" is the only answer that means anything here: the
        # failure this was written against was a clean-looking `"ms" is required`
        # in front of a call that had supplied ms.
        if "waited" in result:
            return (first, False)
        return ("the number did not arrive as a number: %s" % first, True)
    return (first, False)


# Acts --act can play, and what each one proves.  Read-only observations first,
# chosen on purpose: this mode is meant to run unattended, including on a box
# nobody is watching, and an act that needs an approval keystroke (every hand,
# and the screen capture) would sit waiting for one that never arrives in a pipe
# -- the run would read as a timeout when it is really a question nobody
# answered.  So acts that need the operator say so, and the file says it out loud
# before starting the image.
#
# `windows` is the act parity needed: it is the same user32 the capture path sits
# beside, it changes nothing, and its answer is a listing the image produced.  On
# a quiet desktop it legitimately lists zero windows, so ask it while a window
# worth finding is open -- the row that convinced anything was read with a notepad
# on the screen.
ACTS = {
    "windows": dict(args='{"children":true}',
                    proof="a listing, one window per line, handles included"),
    "get_time": dict(args="{}", proof="a clock reading"),
    # A number sent as a JSON number, which is the spelling that used to be
    # refused: `{"ms":40}` answered `"ms" is required` until the argument
    # reader learned that 150 and "40" are one number -- and, until the same
    # fix, its approval prompt read "wait  ms", because the prompt parsed the
    # argument more strictly than the call did.
    #
    # The tool asks permission, so in a pipe this act stops at that question:
    # the dialog is where the evidence is ("wait 40 ms" with a number in it),
    # and a dialog is something a person reads at the machine.
    "app_wait": dict(args='{"ms":40}',
                     proof="the confirm dialog names the milliseconds it was sent",
                     approval=True,
                     note="answer the approval prompt at the machine: this act "
                          "cannot run in a pipe, and its Yes button is the answer"),
    "screenshot": dict(args='{"path":"tool_matrix_shot"}',
                       proof="a BMP where the image writes it",
                       approval=True,
                       note="answer the approval prompt at the machine: this act "
                            "cannot run in a pipe"),
}


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def serve(port, stop, collector):
    # The collector is passed in, not made here: a server that records into an
    # object nobody reads reports "no request" for every image, which is how
    # this file's first run looked.
    httpd = ThreadingHTTPServer(("0.0.0.0", port), collector.handler())
    httpd.timeout = 0.2
    while not stop.is_set():
        httpd.handle_request()
    httpd.server_close()


def run_one(t, collector, runroot, wait=30):
    """Ask one image and return (names|None, detail).

    One endpoint per target on a port nobody else has, started fresh each time:
    that is what makes a request attributable to an image rather than to
    whichever one talked last.  Without `act` the endpoint answers with plain
    text and no tool_calls, so being asked never becomes being executed; with
    `act` it plays the model and the image performs that one call, which is what
    --act is for and why its allow-list is read-only (see ACTS).
    """
    d = os.path.join(runroot, t["name"])
    os.makedirs(d, exist_ok=True)
    port = free_port()
    ini = os.path.join(d, "atui.ini")
    with open(ini, "w") as f:
        f.write(INI.format(host="127.0.0.1", port=port))

    # The config has to be spelled the way the image reads drives; wine wants a
    # Z: path, native wants a plain one.  Same for --root.
    cfg = ini if t["how"] == "native" else "Z:" + ini
    root = ROOT if t["how"] == "native" else "Z:" + ROOT
    cmd = [t["image"], "--ask", "matrix probe", "--root", root]
    if t["how"] == "wine":
        cmd = ["wine"] + cmd
    if t.get("pty"):
        # atui will not start without a keyboard on stdin, so give it one.
        cmd = ["script", "-qec", " ".join(shlex.quote(c) for c in cmd), "/dev/null"]

    env = dict(os.environ)
    env["ATUI_CONFIG"] = cfg
    if t["how"] == "wine":
        env.setdefault("WINEDEBUG", "-all")

    stop = threading.Event()
    srv = threading.Thread(target=serve, args=(port, stop, collector), daemon=True)
    srv.start()
    time.sleep(0.5)
    try:
        p = subprocess.Popen(cmd, cwd=d, env=env,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError as e:
        stop.set()
        return None, "could not start: %s" % e
    deadline = time.time() + wait
    while time.time() < deadline and p.poll() is None:
        time.sleep(1)
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(timeout=5)
        except Exception:
            p.kill()
    else:
        # Exited on its own: give the request a moment to land.
        time.sleep(1)
    stop.set()
    srv.join(timeout=3)
    if collector.seen:
        return collector.seen[0], ""
    return None, "no request reached the endpoint in %ds" % wait


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="", help="comma-separated target names")
    ap.add_argument("--list", action="store_true", help="print the table, run nothing")
    ap.add_argument("--act", default="", metavar="NAME",
                    help="play the model once: ask for one tool and report what "
                         "came back (see ACTS)")
    ap.add_argument("--out", default="/tmp/opencode/tool_matrix")
    ap.add_argument("--wait", type=int, default=30)
    a = ap.parse_args()

    if a.act and a.act not in ACTS:
        print("--act: %s is not on the list.  Playable acts: %s"
              % (a.act, ", ".join(sorted(ACTS))))
        return 2

    wanted = [s for s in a.only.split(",") if s] or [t["name"] for t in TARGETS]
    rows = [t for t in TARGETS if t["name"] in wanted]

    if a.list:
        for t in rows:
            print("%-7s %s" % (t["name"], ", ".join(t["expected"]) if t["expected"] else "-"))
            if t.get("note"):
                print("        %s" % t["note"])
        return 0

    if not os.path.isdir(a.out):
        os.makedirs(a.out)
    rc = 0
    print("target  tools offered                                       verdict")
    for t in rows:
        if t["how"] == "box":
            print("%-7s %-53s not measured here -- %s"
                  % (t["name"], "(%d tools expected)" % len(t["expected"]),
                     t.get("note", "run it on the box")))
            if a.act:
                print("        on the box: --act %s answers whether the seam works "
                      "there, not just whether it registered" % a.act)
            continue
        act = (a.act, ACTS[a.act]["args"]) if a.act else None
        if act and ACTS[a.act].get("approval"):
            print("%-7s %s" % (t["name"], ACTS[a.act]["note"]))
        c = Collector(os.path.join(a.out, t["name"] + ".json"), act=act)
        # An act that waits for an answer at the keyboard gets a longer window
        # than a probe run: 30 seconds is not a fair amount of time for a person
        # to read a prompt and press a key.
        wait = max(a.wait, 120) if (act and ACTS[a.act].get("approval")) else a.wait
        names, detail = run_one(t, c, a.out, wait)
        exp = t["expected"]
        if names is None:
            state = "NO REQUEST%s" % ((" -- " + detail) if detail else "")
            if exp is None:
                state = "no request (expected: %s)" % t.get("note", "")
                print("%-7s %-53s %s" % (t["name"], "-", state))
            else:
                print("%-7s %-53s FAIL %s" % (t["name"], "-", state))
                rc = 1
            continue
        got = ", ".join(names)
        if exp is None or names == exp:
            print("%-7s %-53s ok%s" % (t["name"], got,
                                       "" if exp is not None else " (no expectation)"))
        else:
            print("%-7s %-53s FAIL expected: %s" % (t["name"], got, ", ".join(exp)))
            rc = 1
        if act:
            line, bad = judge_act(a.act, c.tool_result(),
                                  names is not None and a.act in names,
                                  waiting=bool(ACTS[a.act].get("approval")))
            print("        act %-10s -> %s" % (a.act, line))
            if bad:
                rc = 1
    print("\nRows for the boxes (this host has no OS/2):")
    for t in TARGETS:
        if t["how"] == "box" and t["name"] in wanted:
            print("  %-6s run %s against this endpoint and confirm: %s"
                  % (t["name"], t["image"], ", ".join(t["expected"])))
    return rc


if __name__ == "__main__":
    sys.exit(main())
