#!/usr/bin/env python3
"""A stand-in for the chat server that answers with a tool call, so a tool
record and an approval box can be measured without a model, a key or a network.

    python3 tools/pty/model.py [port]        # loopback only

The reply is chosen from what the request's own history contains, so one script
answers every turn of a scripted session in the same order every run:

  * no tool result in the history -> stream a `run_command` tool call, streamed
    as the deltas a real server sends (name and arguments arriving in pieces).
    Three lines of shell, the third longer than any terminal, so a record has to
    wrap one of its lines and keep its indent on the next.  Ask for "long" and
    the command is bigger than the preview budget, which is the case that used
    to be cut mid-character.
  * a tool result in the history -> stream a long markdown answer, 40 bytes per
    delta, with a heading, a wrapped paragraph, a list and a fenced block.

Deterministic on purpose: measuring a layout against a live model compares two
different answers, which measures nothing (the same reason as
`tools/fake_stream.py`).  Everything else is a 404.
"""
import json
import os
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8123

# Two knobs for the one case that measures a stream instead of a screen, and both
# default to what every other case has always been given: an answer 256 characters
# long, arriving in 40-byte chunks 10 ms apart, is over in 70 ms, which is a window
# too short to count bytes in.  `MODEL_CHUNK_MS` slows the arrival and
# `MODEL_REPEAT` makes the answer longer; nothing else sets them, so a plain
# tools/pty/pass.sh run is byte-for-byte the run it always was.
CHUNK_MS = int(os.environ.get("MODEL_CHUNK_MS", "10"))
REPEAT = int(os.environ.get("MODEL_REPEAT", "1"))

# Three lines of shell, the third longer than any terminal, so a card has to
# wrap one of its lines and keep the indent on the next.
CMD_SHORT = ('echo one\ncd /tmp && ls -la\nprintf "a rather long line %s\\n" '
             '"$(seq 1 60 | tr -d "\\n")"\n')
CMD_LONG = "echo " + "; echo ".join(
    "line-%d-a-fairly-long-shell-command-body" % n for n in range(90)) + "\n"

ANSWER = ("## A heading\n\n"
          "A paragraph that goes on long enough that it has to be wrapped by the "
          "transcript at whatever width the terminal offers, and then another "
          "sentence to make sure the wrap is not just at the end.\n\n"
          "- one\n- two\n\n"
          "```sh\nmake -j8\nmake test\n```\n\n"
          "Done.\n")


def sse(handler, payloads):
    handler.send_response(200)
    handler.send_header("Content-Type", "text/event-stream")
    handler.send_header("Connection", "close")
    handler.end_headers()
    for p in payloads:
        handler.wfile.write(b"data: " + p.encode() + b"\n\n")
        handler.wfile.flush()
        time.sleep(CHUNK_MS / 1000.0)
    handler.wfile.write(b"data: [DONE]\n\n")
    handler.wfile.flush()


def last_user(msgs):
    for m in reversed(msgs):
        if m.get("role") == "user":
            return str(m.get("content", "")).lower()
    return ""


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(n)
        if not self.path.endswith("/chat/completions"):
            self.send_response(404)
            self.end_headers()
            return
        try:
            req = json.loads(body.decode("utf-8", "replace"))
        except Exception:
            self.send_response(400)
            self.end_headers()
            return

        msgs = req.get("messages", [])
        if not any(m.get("role") == "tool" for m in msgs):
            cmd = CMD_LONG if "long" in last_user(msgs) else CMD_SHORT
            frag = {"choices": [{"index": 0, "delta": {"role": "assistant", "tool_calls": [
                {"index": 0, "id": "call1", "type": "function",
                 "function": {"name": "run_command",
                              "arguments": json.dumps({"command": cmd})}}]}}]}
            fin = {"choices": [{"index": 0, "delta": {},
                                "finish_reason": "tool_calls"}]}
            sse(self, [json.dumps(frag), json.dumps(fin)])
            return

        payloads = [json.dumps({"choices": [{"index": 0, "delta": {"content": p}}]})
                    for p in re.findall(".{1,40}", ANSWER * REPEAT, re.S)]
        payloads.append(json.dumps(
            {"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]}))
        sse(self, payloads)

    def do_GET(self):
        self.send_response(404)
        self.end_headers()


if __name__ == "__main__":
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
