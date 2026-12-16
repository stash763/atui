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
    era     measured under wine: no request at all, which is the network being
            compiled out by tools/bcc/bcc-run.sh (BCC_NET defaults off for
            gui-app), not a missing backend -- that route already passes
            -DATUI_HAVE_WIN_DESKTOP=1 and compiles screen_win.cpp/appman_win.cpp
    os2, os2pm  NOT measured: no OS/2 emulator here.  Printed as rows saying
            what they should be and how to confirm them, never as a result.

Nothing in the answer is inferred from the source.  A row is either a request
that arrived, or the row says it was not measured.
"""
import argparse
import json
import os
import shlex
import socket
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# What each target is and how to ask it.  `how` is native or wine; wine needs a
# Windows-style config path (Z:\...) and the console image needs a pty, because
# atui refuses to start where no keyboard is attached -- which is the right
# answer, and the reason the run is wrapped in `script` rather than debugged.
TARGETS = [
    dict(name="linux",  how="native", pty=True,
         image=os.path.join(ROOT, "build", "atui"),
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows"]),
    dict(name="win",    how="wine",
         image=os.path.join(ROOT, "build-ow", "win", "atui.exe"),
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows",
                   "app_launch", "app_close", "app_click", "app_set_text",
                   "app_send_msg", "app_wait"]),
    dict(name="wincon", how="wine", pty=True,
         image=os.path.join(ROOT, "build-ow", "wincon", "atui.exe"),
         expected=["get_time", "edit_file", "run_command"]),
    dict(name="era",    how="wine",
         image="/tmp/bccobj/appo/atui.exe",
         expected=None,      # no chat in this build; see the docstring
         note="built with BCC_NET off, so it sends no request: no tool call is "
              "reachable in it. Build with BCC_NET=1 to make it a chat client."),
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
    """
    def __init__(self):
        self.seen = []

    def handler(self):
        outer = self

        class H(BaseHTTPRequestHandler):
            def do_POST(self):
                raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
                names = None
                try:
                    j = json.loads(raw)
                    names = [t["function"]["name"] for t in j.get("tools", [])]
                    outer.seen.append(names)
                except Exception:
                    pass
                blob = sse_done()
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Content-Length", str(len(blob)))
                self.end_headers()
                self.wfile.write(blob)

            def log_message(self, *a):
                pass
        return H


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
    whichever one talked last.  The endpoint answers with plain text and no
    tool_calls, so being asked never becomes being executed.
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
    ap.add_argument("--out", default="/tmp/opencode/tool_matrix")
    ap.add_argument("--wait", type=int, default=30)
    a = ap.parse_args()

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
            continue
        c = Collector()
        names, detail = run_one(t, c, a.out, a.wait)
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
    print("\nRows for the boxes (this host has no OS/2):")
    for t in TARGETS:
        if t["how"] == "box" and t["name"] in wanted:
            print("  %-6s run %s against this endpoint and confirm: %s"
                  % (t["name"], t["image"], ", ".join(t["expected"])))
    return rc


if __name__ == "__main__":
    sys.exit(main())
