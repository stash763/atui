# The command bigger than the budgets: 90 shell lines from the scripted model.
# What to look for is that the box still asks its question -- the command gives
# up rows, with "..." saying so, and never the closing "Allow this to run?" --
# and that the record shows the command wrapped under its marker rather than
# half a UTF-8 character where the byte cap fell.
#
# Backs: the same section as cases/card.py, the kMaxPreview / kMaxApprovalPreview
# half of it.
scenario = [
    ("wait", 2.0),
    ("type", b"run the long one"),
    ("wait", 0.3),
    ("keys", b"\r"),
    ("wait", 3.0),
    ("show", "box with a 90-line command: question still on the last rows"),
    ("keys", b"\x1by"),
    ("wait", 2.5),
    ("show", "the record of it, collapsed"),
    ("wait", 3.0),
    ("show", "after the answer"),
]
