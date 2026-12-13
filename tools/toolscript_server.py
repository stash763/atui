#!/usr/bin/env python3
"""A scripted model server: plays the model so the desktop seam can be tested
deterministically.

    python3 tools/toolscript_server.py --listen 0.0.0.0 --port 8812 \
        --dir /tmp/opencode/reqbox

    # the box (or wine): point atui at this endpoint, start it, and type
    # anything and Enter via entrydrive; the acts below then run in order.

Every POST is dumped to <dir>/NNN.json first -- that dump is a witness in its
own right: it carries the `tools` array the front registered, which is the
statement "the capability queries answered yes and the model was told", and it
carries every tool result the seam produced, in the model's own transcript.
The response is the next act of the script, streamed as the SSE the front
parses (delta.tool_calls fragments and finish_reason, the shape json_extract
reads).

The script:

    1  screenshot the screen to "seam_shot" (no extension -- ensures the
       path rule that appends .bmp runs too)
    2  app_launch notepad (the box's own notepad; hands, act one)
    3  app_wait, so the window exists before anyone looks
    4  windows, with children (the listing that has to contain notepad, and
       the atui frame's own edit/status children in one dump)
    5  app_close on the handle parsed out of act 4's result (hands, act two)
    6  a plain content answer: "seam-pass-done"

Six requests because that is what the front's tool-round ceiling is: a turn
whose sixth round asks for tools gets its seventh refused ("asked for tools 6
times without answering", chat_turn.cpp), so the script performs five tool
calls and lets the sixth round carry the closing answer.

Anything after act 6 answers "script-exhausted" with a stop, so a front that
retries cannot hang waiting for a seventh act: exhaustion is visible in the
dump.  Acts 1-5 answer their tool call even if an earlier tool failed -- a
failure is a measurement too, and the dumped results are what read it.

This server never reaches the desktop itself; that is the point.  Every fact
it reports comes from the front's own bytes, and every fact about the acts
came back from the front's own tools.
"""
import argparse
import json
import os
import re
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CFG = {}
# Acts and judge requests get separate counters: a permission question must not
# renumber the script, and one is expected in the middle of act 3.
COUNT = [0]
JCOUNT = [0]


def sse_tool_call(call_id, name, arguments):
    """The three-chunk shape: fragment with name, fragment with arguments,
    finish with tool_calls."""
    out = b""
    out += b"data: " + json.dumps(
        {"choices": [{"index": 0, "delta": {"role": "assistant", "tool_calls": [
            {"index": 0, "id": call_id, "type": "function",
             "function": {"name": name}}]}}]}).encode() + b"\n\n"
    out += b"data: " + json.dumps(
        {"choices": [{"index": 0, "delta": {"tool_calls": [
            {"index": 0, "function": {"arguments": arguments}}]}}]}).encode() + b"\n\n"
    out += b"data: " + json.dumps(
        {"choices": [{"index": 0, "delta": {},
                      "finish_reason": "tool_calls"}]}).encode() + b"\n\n"
    out += b"data: [DONE]\n\n"
    return out


def sse_content(text):
    out = b"data: " + json.dumps(
        {"choices": [{"index": 0, "delta": {"role": "assistant",
                                            "content": text}}]}).encode() + b"\n\n"
    out += b"data: " + json.dumps(
        {"choices": [{"index": 0, "delta": {},
                      "finish_reason": "stop"}]}).encode() + b"\n\n"
    out += b"data: [DONE]\n\n"
    return out


def notepad_handle(body_text):
    """The handle of the window whose line mentions Notepad, from the tool
    results embedded in the request body.  The listing line is
    `0x.... <x> <y> <w> <h> ... [class] title`, so the nearest 0x token
    before the word is the handle."""
    hits = [m.start() for m in
            re.finditer(r"[Nn]otepad", body_text)]
    for pos in reversed(hits):          # act 5's listing beats any older mention
        region = body_text[max(0, pos - 240):pos]
        hs = re.findall(r"0x[0-9a-fA-F]{4,12}", region)
        if hs:
            return hs[-1]
    return None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        body = json.dumps({"object": "list",
                           "data": [{"id": "toolscript", "object": "model"}]}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        raw = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        text = raw.decode("utf-8", "replace")

        # The permission judge's request carries "Project directory:" and
        # "Tool: " (buildJudgeRequest); it is not one of the acts.  The
        # scripted verdict is a description with nothing to be afraid of --
        # which is honest for a scripted witness: what is under test is
        # whether the seam runs the act, not whether the judge can judge.
        if "Project directory:" in text and "Tool:" in text:
            JCOUNT[0] += 1
            path = os.path.join(CFG["dir"], "judge-%03d.json" % JCOUNT[0])
            with open(path, "wb") as f:
                f.write(raw)
            print("judge: dumped %s (%d bytes)" % (path, len(raw)), flush=True)
            sse = sse_content("SUMMARY: scripted judge, seam test only\n"
                              "NET: no\nEXEC: no\nELEVATED: no\nSENSITIVE: no")
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Content-Length", str(len(sse)))
            self.end_headers()
            self.wfile.write(sse)
            return

        self.act(raw)

    def act(self, raw):
        COUNT[0] += 1
        n = COUNT[0]
        path = os.path.join(CFG["dir"], "%03d.json" % n)
        with open(path, "wb") as f:
            f.write(raw)
        print("act %d: dumped %s (%d bytes)" % (n, path, len(raw)), flush=True)

        if n == 1:
            sse = sse_tool_call("seam1", "screenshot",
                                json.dumps({"target": "screen",
                                            "path": "seam_shot"}))
        elif n == 2:
            sse = sse_tool_call("seam2", "app_launch",
                                json.dumps({"program": r"C:\Windows\System32\notepad.exe"}))
        elif n == 3:
            sse = sse_tool_call("seam3", "app_wait", json.dumps({"ms": "2000"}))
        elif n == 4:
            sse = sse_tool_call("seam4", "windows",
                                json.dumps({"children": True}))
        elif n == 5:
            h = notepad_handle(raw.decode("utf-8", "replace"))
            if h:
                print("act 5: closing notepad at %s" % h, flush=True)
                sse = sse_tool_call("seam5", "app_close",
                                    json.dumps({"handle": h}))
            else:
                sse = sse_content("notepad-handle-missing")
        elif n == 6:
            sse = sse_content("seam-pass-done")
        else:
            sse = sse_content("script-exhausted")

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(sse)))
        self.end_headers()
        self.wfile.write(sse)

    def log_message(self, *args):
        pass


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--port", type=int, default=8812)
    p.add_argument("--dir", default="/tmp/opencode/req")
    p.add_argument("--listen", default="127.0.0.1")
    a = p.parse_args()
    os.makedirs(a.dir, exist_ok=True)
    CFG.update(dir=a.dir)
    print("toolscript server dumping to %s, listening on %s:%d"
          % (a.dir, a.listen, a.port), flush=True)
    ThreadingHTTPServer((a.listen, a.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
