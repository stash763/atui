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
    era     measured under wine: all 13, and its --act windows lists the desktop.
            It sends nothing if built with BCC_NET=0 -- the network is a build
            option on this route, so the row says which build it measured
    os2, os2pm  NOT measured: no OS/2 emulator here.  Printed as rows saying
            what they should be and how to confirm them, never as a result.

Nothing in the answer is inferred from the source.  A row is either a request
that arrived, or the row says it was not measured.  Each request is also kept as
`<out>/<target>.json`, because the same bytes settle claims about model-visible
text ("does the Windows image still mention a tool that does not exist") without
a test suite inside the image that ships.

`--act` is the other half: it plays the model once and lets the image perform that
one call, which is the only way to learn what a capability *does* rather than that it
registered.  Acts that touch a desktop ask a person first, so an act run writes
`[permissions] mode = exact` and `desktop_acts = true` into the config it hands each
image, and says so on the way past -- without that the act stops at an approval
prompt, the endpoint sees one request, and the row reads as a target that never
answered.  `--ask-every` leaves the switch off, for when the question is the thing
being measured.  Both are worth running: "the switch is what changed the answer" is
a fact about the target, not about the harness.  Each target's directory is the
record of its own run -- the atui.ini it was given, the permissions.log it wrote, and
any artifact the act left behind (a capture is read back from disk and compared with
the size the image claimed).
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
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows",
                   "window_wait", "app_launch", "app_close", "app_get_text",
                   "app_set_text", "app_wait"],
         note="measured against the X display this box really has (:0, Xorg 21.1.11; "
              "MATE, from the classes in its own listing -- Marco, Caja, "
              "mate-screensaver): 11 tools -- the hands came to X11 on 2026-12-16 "
              "(launch, close, and the text pair), with app_click and app_send_msg "
              "deliberately absent: X11's press is XTEST, which moves the pointer of "
              "the session a person is using, and its value-only message is a "
              "ClientMessage, which a WM_* number is not.  The hands were measured "
              "in a nested server (Xephyr on :1), not on this box's :0: a live "
              "desktop is somebody's desktop, and an act aimed at a window that was "
              "merely guessed at is exactly what [permissions] desktop_acts exists "
              "to make somebody else's decision.  Inside :1, launched xclock was "
              "found by name, read (0x20000a says \"xclock\"), renamed (read back as "
              "\"atui drove this\"), and closed (WM_DELETE_WINDOW, and out of the "
              "listing one second later).  tools/x11_hands_test.py drives that "
              "sequence and refuses to act unless exactly one window in the "
              "nested server matches the program it launched.  A nested desktop "
              "with a window manager in it (marco on :1) is where the reparenting "
              "case lives, and it is ugly: the listing read \"0x200053 184x209 "
              "\\\"\\\" class:-\" with \"0x40000a 164x164 \\\"xclock\\\" class:XClock\" "
              "as its child, so window_wait's top-level search sat out its whole "
              "deadline on the unnamed frame -- and with children=true it found the "
              "program in 2 ms: \"'xclock' is open: 0x40000a (child of 0x200053)\", "
              "a handle app_get_text then read back as \"xclock\".  --act windows "
              "listed 14 top-level "
              "windows whose output contained both the ACTIVE and the iconic marker "
              "-- which is what makes this backend's windowStateKnown() an answer "
              "rather than an assumption.  Its screenshot description carries the "
              "other capture clause from the ones win, wincon and era carry: the "
              "window's own pixels, whole under an overlap, where they say the "
              "screen under the rectangle.  Both arms of that promise have now been "
              "seen from outside a test suite; the os2pm arm is the third and last "
              "and needs the box.  --act screenshot ran unattended on 2026-12-16 "
               "with the desktop switch unlocked and wrote a 1536x1024 BMP "
               "whose own header agreed with the size it reported."),
    dict(name="win",    how="wine",
         image=os.path.join(ROOT, "build-ow", "win", "atui.exe"),
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows", "window_wait",
                   "app_launch", "app_close", "app_click", "app_get_text",
                   "app_set_text", "app_send_msg", "app_wait"],
         note="measured under wine: 13 tools, and --act app_get_text read a "
              "control belonging to another program -- wine's notepad status bar "
              "answered '0x20072 says \"Ln 1, Col 1\"' and its empty edit "
              "answered \"(nothing)\".  --act screenshot ran unattended on 2026-12-16 with the desktop switch unlocked "
              "and wrote a 1536x1024 BMP, the size its answer claimed, by "
              "the recipe wincon and era share -- BitBlt from the screen DC "
              "over the rectangle, which is the framebuffer rather than the "
              "window's own bits, so whatever covers the window is what "
              "arrives."),
    dict(name="wincon", how="wine", pty=True,
         image=os.path.join(ROOT, "build-ow", "wincon", "atui.exe"),
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows", "window_wait",
                   "app_launch", "app_close", "app_click", "app_get_text",
                   "app_set_text", "app_send_msg", "app_wait"],
         note="measured twice, and that is the point of the row.  This image "
              "offered 3 tools; tools/ow/build.sh now compiles it with "
              "-DATUI_HAVE_WIN_DESKTOP=1, and the same probe reports the 13 above. "
              "The reason it used to carry 3 -- screen_none.cpp answering for "
              "\"a session with no desktop\" -- described a case, not this image: a "
              "console session normally has a desktop, and screen_win.cpp asks the "
              "session at run time (GetSystemMetrics), which is how every other "
              "target decides it.  --act windows proves the seam works from a "
              "character-mode process: with a notepad open it listed that window "
              "and its children.  Capture from a character-mode process is proven now "
              "too, which it could not be before the desktop switch existed: "
              "--act screenshot ran unattended on 2026-12-16 and wrote a "
              "1536x1024 BMP, the size it claimed"),
    dict(name="era",    how="wine",
         image="/tmp/bccobj/appo/atui.exe",
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows", "window_wait",
                   "app_launch", "app_close", "app_click", "app_get_text",
                   "app_set_text", "app_send_msg", "app_wait"],
         note="measured under wine, of the image tools/bcc/bcc-run.sh gui-app "
              "links today (BCC_NET=1 is the default as of 2026-12-16): 13 tools, "
              "and --act windows listed its own window ACTIVE plus a notepad.  "
              "--act screenshot ran unattended on 2026-12-16 and wrote a "
              "1536x1024 BMP, so the capture reaches the screen from a "
              "BC5-linked image as well.  Before that flip this row read \"no request at all\" -- not a "
              "missing backend, the network compiled out.  The path is gui-app's "
              "object cache rather than build-ow, so the row is only as fresh as "
              "the last gui-app run; if it answers 3 or nothing, rebuild before "
              "believing it."),
    # Not runnable here.  These rows are printed, never asserted.
    dict(name="os2",    how="box",
         image="build-ow/os2/atui.exe",
         expected=["get_time", "edit_file", "run_command"],
         note="measured on the box 2026-12-18 (eCS 4.50): run from the telnet "
              "session against a scripted endpoint, it registered exactly "
              "these three tools and get_time answered with the box's clock.  "
              "No PM mark, so screen_none.cpp and appman_none.cpp answer no -- "
              "the derivation and the box agree, which is the outcome the "
              "derivation wanted."),
    dict(name="os2pm",  how="box",
         image="build-ow/os2pm/atui.exe",
         expected=["get_time", "edit_file", "run_command", "screenshot", "windows", "window_wait",
                   "app_launch", "app_close", "app_click", "app_get_text",
                   "app_set_text", "app_send_msg", "app_wait"],
         note="measured on the box 2026-12-18 against a scripted endpoint, "
              "with the desktop watched over VNC while it was driven: thirteen "
              "tools, the same list.  `windows` listed \"atui\", \"CMD.EXE\" "
              "and \"Desktop\" with handle, position and size; app_get_text "
              "read \"CMD.EXE\" off a window this image did not open; "
              "window_wait answered 'cmd' is open after 2 ms and a name nobody "
              "ever used after 439 ms with 5 windows in the listing; "
              "screenshot wrote a 1152x864 BMP that came back over FTP "
              "byte-for-byte and holds the real desktop, not a black frame.  "
              "The hands close on the same run, on E -- app_launch started "
              "\"C:\\OS2\\E.EXE\" (foreground), window_wait found its "
              "'untitled' window and handed back 0x800001fb, app_set_text "
              "wrote \"atui drove this\" into its title, app_get_text read "
              "those words back from the other direction, and app_close sent "
              "WM_CLOSE to a window the desktop's taskbar no longer holds an "
              "entry for.  "
              "It did not read that way to begin with -- every title was empty "
              "until the seam learned that PM only answers a thread owning a "
              "message queue (platform/os2pm.h, tools/os2/probe_title.cpp), so "
              "\"the capability queries answer yes\" was true and the listing "
              "was still useless."),
]

INI = """[app]
provider = matrix

[provider:matrix]
name = matrix
base_url = http://{host}:{port}/v1
model = matrix
temperature = 0.0
{permissions}"""

# What an --act run writes into the config it hands the image, and why it is worth
# two lines.
#
# A desktop act -- a capture, a click, a launch -- asks a person, which is right in
# front of a person and means the act cannot be measured from a pipe at all: the
# run stops at a dialog, the endpoint sees one request, and the row reads as a
# target that never answered.  `[permissions] desktop_acts` is the switch built for
# exactly this: the acts run, and the decision log carries the reason naming the
# switch.  `mode = exact` has to come with it, because `mode = ask_all` is a promise
# to ask about everything and a test switch does not outrank that.
#
# It goes in the file rather than the environment for one reason: atui.ini in the
# run directory is the record of what that image was run with, and a capability
# inherited from whoever typed the command is not a record.
PERMISSIONS_UNLOCKED = """
[permissions]
mode = exact
desktop_acts = true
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
    if name == "screenshot":
        # The pixels are not the evidence; the size the image says it captured is.
        # A shot of a desktop is a rectangle, and a rectangle of the wrong size or
        # of no size at all is a bug worth catching from here.
        m = re.match(r"saved (.+?) \((\d+)x(\d+) BMP\)", result.strip())
        if m:
            return ("%s -> %sx%s" % (m.group(1), m.group(2), m.group(3)), False)
        if "not available on this platform" in result:
            return ("the tool is offered and the platform says no -- a promise "
                    "this target cannot keep: %s" % first, True)
        return ("unexpected answer: %s" % first, True)
    if name == "window_wait":
        # The act asks for a window that does not exist, so "no window matches ...
        # after N ms" is the expected answer, and it is the whole promise at once:
        # the poll ran, the deadline was honoured, and the answer says how much of
        # the desktop it looked through.  A match is accepted too, because what is
        # being measured is that the tool answered about windows in one of its own
        # two shapes rather than the specific one a nameless desktop allows.
        r = result.strip()
        if r.startswith( "window_wait:" ) and ( "no window matches" in r
                                                or "is open" in r ):
            return (first, False)
        if "not available on this platform" in result:
            return ("the tool is offered and the platform says no -- a promise "
                    "this target cannot keep: %s" % first, True)
        return ("unexpected answer: %s" % first, True)
    if name == "app_get_text":
        # Two honest answers and one lie.  A read that names what it read, and the
        # refusal this act's handle is chosen to produce, both mean the tool ran
        # and the seam answered.  "not available" means the registry offered a
        # question the backend cannot ask, which is the defect this row exists to
        # catch: the tool is gated on the same answer that makes the read
        # possible, so that arm should be unreachable.
        r = result.strip()
        if r.startswith( "app_get_text:" ) and ( " says " in r
                                                 or "no such window" in r ):
            return (first, False)
        if "not available on this platform" in result:
            return ("the tool is offered and the platform says no -- a promise "
                    "this target cannot keep: %s" % first, True)
        return ("unexpected answer: %s" % first, True)
    return (first, False)


# Acts --act can play, and what each one proves.  The read-only observations come
# first and on purpose: `windows` and `get_time` change nothing, so they can be run
# anywhere by anybody.  The rest do change something, and running them unattended
# is a decision the operator makes by asking for the act at all -- which is why
# --act now unlocks the desktop acts in the config it writes (see
# PERMISSIONS_UNLOCKED) and says so on the way past.  `--ask-every` puts the
# questions back, for the case where the question is what is being measured.
#
# `windows` is the act parity needed: it is the same user32 the capture path sits
# beside, it changes nothing, and its answer is a listing the image produced.  On a
# quiet desktop it legitimately lists zero windows, so ask it while a window worth
# finding is open -- the row that convinced anything was read with a notepad on the
# screen.
ACTS = {
    "windows": dict(args='{"children":true}',
                    proof="a listing, one window per line, handles included"),
    "get_time": dict(args="{}", proof="a clock reading"),
    # A number sent as a JSON number, which is the spelling that used to be
    # refused: `{"ms":40}` answered `"ms" is required` until the argument reader
    # learned that 150 and "40" are one number -- and, until the same fix, its
    # approval prompt read "wait  ms", because the prompt parsed the argument more
    # strictly than the call did.
    #
    # It no longer asks to sleep. It used to, which meant the only evidence this
    # act could produce in a pipe was a dialog box reading "wait 40 ms": enough to
    # see that the number arrived, and nothing else -- no result, no cap, no
    # timing.  Now the tool's own answer is the evidence.
    "app_wait": dict(args='{"ms":40}',
                     proof="app_wait: waited 40 ms"),
    # The capture is the one act that both proves the seam reaches the screen and
    # puts a picture of it in a file, so it is the act the switch exists for: run
    # unlocked it answers with the size of the desktop it found, and the file is
    # then read back from disk and compared with that answer.
    #
    # {dir} is the target's run directory, spelled the way that image spells a
    # drive. It has to be absolute: atui chdirs to --root at start-up, so a
    # relative path in an argument puts the picture in the repository instead of
    # beside the record of the run that made it -- which is how the first
    # unattended capture of this row's making arrived in the source tree.
    "screenshot": dict(args='{"path":"{dir}/tool_matrix_shot.bmp"}',
                       proof="saved <path> (WxH BMP), and a BMP of that size",
                       unlocks=True),
    # Waiting is the verb a GUI test needs most and the one that can be measured
    # with no witness at all: ask for a window nobody has ever named, with a short
    # deadline, and the answer is the whole promise -- that the poll ran, that the
    # deadline was honoured, and that the answer says how much of the desktop it
    # looked through.  A positive match needs somebody else's window open; this
    # needs a desktop and a clock.
    #
    # Measured with this act on 2026-12-16 on all four rows this host runs: linux
    # answered in 423 ms with 15 windows in the listing, win 405 ms / 1, wincon
    # 402 ms / 0, era 411 ms / 1.  A positive match was measured once by hand,
    # waiting on a class the desktop really had: "'mate' is open: 0x1a00002 (after
    # 5 ms)" -- first poll, handle back, no witness needed beyond the desktop.
    # The children=true arm is not exercised by this act (it asks for a window that
    # is nowhere); it was measured the next day in a nested desktop against a
    # reparented program, and the linux row carries that record.
    #
    # Both arms were measured on the OS/2 PM box on 2026-12-18: this act's own
    # miss came back "no window matches 'atui-no-such-window' after 439 ms; the
    # listing held 5 window(s)", and waiting on a window that really was open
    # answered "'cmd' is open: 0x800001b3 (after 2 ms)" -- first poll, handle
    # back.  On that platform the act is a sharper test than it looks, because
    # a title is exactly what the seam could not read until its thread owned a
    # message queue: the miss is only a miss once a hit is possible.
    "window_wait": dict(
        args='{"window":"atui-no-such-window","timeout_ms":400}',
        proof="no window matches 'atui-no-such-window' after ~400 ms; "
              "the listing held N window(s)"),
    # Reading a window's text, asked of a handle that is not a window.  That is
    # deliberate: the harness runs one call with fixed arguments, and no handle is
    # fixed between desktop sessions, so the arm that can be asked every time is
    # the refusal -- which is still a promise worth re-measuring, that a handle is
    # checked against the live desktop before anything is sent at it.
    #
    # The positive arms need a window somebody else opened, so they were measured
    # by hand on 2026-12-16 with wine's notepad running: all three Windows images
    # read the frame ("0x10064 says \"Untitled - Notepad\""), a foreign control
    # that holds text ("0x20072 says \"Ln 1, Col 1\"" -- the status bar, not a
    # title), and a foreign control that holds none ("0x1006e says (nothing)" --
    # notepad's empty edit, which is the empty-answer arm and not a failure).
    #
    # The OS/2 PM box joined on 2026-12-18 with the frame arm: "0x800001b3 says
    # \"CMD.EXE\"", read out of a window another process owns and reads its own
    # title bar from.  PM has no WM_GETTEXT, so this is not the Windows door
    # with a different handle on it -- PM keeps the text itself, and answers a
    # thread that owns a message queue (platform/os2pm.h).
    "app_get_text": dict(
        args='{"handle":"0x1"}',
        proof="no such window (it may have closed since it was listed)"),
}


def bmp_size(path):
    """The pixel size a BMP's own header states, or None if it is not one.

    Read from the file rather than trusted from the tool's answer: the whole point
    of checking the artifact is that the answer is a sentence and the file is not.
    Height is signed in a DIB header -- negative means top-down rows -- and a
    picture is the same size either way, so only its magnitude is compared.
    """
    try:
        with open(path, "rb") as f:
            head = f.read(26)
    except OSError:
        return None
    if len(head) < 26 or head[:2] != b"BM":
        return None
    w = int.from_bytes(head[18:22], "little", signed=True)
    h = int.from_bytes(head[22:26], "little", signed=True)
    return (w, abs(h))


def check_shot(result, rundir):
    """Compare what the capture said with the file the image left behind.

    Returns (line, bad).  `result` is the tool's answer and `rundir` the host path
    of the directory the image ran in, which is where an absolute {dir} path put
    the picture.
    """
    m = re.search(r"saved (\S+) \((\d+)x(\d+) BMP\)", result or "")
    if not m:
        return ("the answer names no saved file: %s"
                % ((result or "").strip().splitlines() or ["(empty)"])[0], True)
    claimed = (int(m.group(2)), int(m.group(3)))
    path = os.path.join(rundir, os.path.basename(m.group(1)))
    on_disk = bmp_size(path)
    if on_disk is None:
        return ("says it saved %s; no BMP readable at %s"
                % (m.group(1), path), True)
    if on_disk != claimed:
        return ("the file's header says %dx%d and the tool said %dx%d: the answer "
                "and the artifact disagree"
                % (on_disk[0], on_disk[1], claimed[0], claimed[1]), True)
    return ("%s is %dx%d on disk as claimed, %d bytes"
            % (os.path.basename(path), on_disk[0], on_disk[1],
               os.path.getsize(path)), False)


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


def run_one(t, collector, runroot, wait=30, unlock=False):
    """Ask one image and return (names|None, detail).

    One endpoint per target on a port nobody else has, started fresh each time:
    that is what makes a request attributable to an image rather than to
    whichever one talked last.  Without `act` the endpoint answers with plain
    text and no tool_calls, so being asked never becomes being executed; with
    `act` it plays the model and the image performs that one call, which is what
    --act is for, why an act that touches the desktop needs the switch unlocked
    (see PERMISSIONS_UNLOCKED) and what `--ask-every` is for when the question is
    the thing being measured.
    """
    d = os.path.join(runroot, t["name"])
    os.makedirs(d, exist_ok=True)
    port = free_port()
    ini = os.path.join(d, "atui.ini")
    with open(ini, "w") as f:
        f.write(INI.format(host="127.0.0.1", port=port,
                           permissions=PERMISSIONS_UNLOCKED if unlock else ""))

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
    ap.add_argument("--ask-every", action="store_true",
                    help="leave [permissions] desktop_acts off, so an act that "
                         "touches the desktop stops at its approval prompt; the "
                         "default for --act is to unlock it and measure the act")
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
    # Whether this run lets the desktop acts through, and where that is written
    # down.  Said once, out loud, before the table: a run that unlocked something
    # is a different run, and the person reading the rows three days from now has
    # to be able to tell which one this was.
    unlock = bool(a.act) and bool(ACTS[a.act].get("unlocks")) and not a.ask_every
    if a.act and ACTS[a.act].get("unlocks"):
        print("act %s touches the desktop: %s"
              % (a.act,
                 "running unattended -- [permissions] mode = exact and "
                 "desktop_acts = true written into each target's atui.ini in %s"
                 % a.out
                 if unlock else
                 "asking, because --ask-every was given -- the act stops at its "
                 "approval prompt and the operator at the machine is the evidence"))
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
        d = os.path.join(a.out, t["name"])
        # An artifact path spelled the way the image reads a drive: the run
        # directory is on the host, and Z: is how a wine image says the host.
        art = d if t["how"] == "native" else "Z:" + d
        act = (a.act, ACTS[a.act]["args"].replace("{dir}", art)) if a.act else None
        # Only a prompt nobody was asked needs a long window: 30 seconds is not a
        # fair amount of time for a person to read a question and press a key.
        waiting = bool(act) and bool(ACTS[a.act].get("unlocks")) and a.ask_every
        c = Collector(os.path.join(a.out, t["name"] + ".json"), act=act)
        wait = max(a.wait, 120) if waiting else a.wait
        names, detail = run_one(t, c, a.out, wait, unlock=unlock)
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
            if exp is not None and a.act not in exp:
                # The act asks for a tool this image does not offer, and the row
                # above is what proves the table matches what this platform
                # registers.  Asking a hands question of an image with no hands
                # measures the question rather than the target, so it is reported
                # and left alone; a tool that dropped out of the table fails two
                # lines up, which is where that defect belongs.
                print("        act %-10s -> not offered on this target: the tool "
                      "table above is this row's answer" % a.act)
            else:
                line, bad = judge_act(a.act, c.tool_result(),
                                      names is not None and a.act in names,
                                      waiting=waiting)
                print("        act %-10s -> %s" % (a.act, line))
                if bad:
                    rc = 1
                # No artifact to check while a person is being waited for: the point of
                # --ask-every is that the act did not run, and a missing file is that
                # answer, not a second failure on top of it.
                if a.act == "screenshot" and not bad and not waiting:
                    line, bad = check_shot(c.tool_result(), d)
                    print("        shot on disk -> %s" % line)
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
