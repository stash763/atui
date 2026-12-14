# A tool record and the box that asks for it, at the size the bug needed: 24
# rows, where the old box showed ten rows of script and no question.  Run with
# tools/pty/pass.sh, which starts the scripted model this expects.
#
# Backs: "A record of a tool call shows the command" and the box's three-part
# layout (TESTING.md, 2026-12-13).
scenario = [
    ("wait", 2.0),
    ("type", b"run a card"),
    ("wait", 0.4),
    ("keys", b"\r"),
    ("wait", 3.0),
    ("show", "approval box: command hung under $, question and keys on screen"),
    ("keys", b"\x1by"),
    ("wait", 2.0),
    ("show", "the record: whole command, continuation lines indented"),
    ("wait", 3.5),
    ("show", "after the answer"),
]
