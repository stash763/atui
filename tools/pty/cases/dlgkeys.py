# Keys at a dialog that is standing in front of the prompt.  The scripted model's
# tool call brings the box up; the ten letters are the ones some button somewhere
# is named for (Yes, Remember, No) plus letters nothing claims.
#
# Measured on 2026-12-13 (tvision b798fdf): before, a bare `n` pressed `~N~o` and
# dismissed the box, and a bare `r` pressed `~R~ember`, which approves AND
# permanently allows the command.  After: the box is still asking after all ten,
# and Alt-Y is what answers it.  `Space` still presses the focused button, which
# here is `No` -- the safe direction, and what Space has always done in a TVision
# dialog (cases/dlgkeys_space.py is that one step, kept separate because it ends
# the dialog).
#
# Backs: "A dialog button answers its hot key only as an Alt chord".
scenario = [
    ("wait", 2.0),
    ("type", b"go"), ("wait", 0.3), ("keys", b"\r"),
    ("wait", 2.5),
    ("show", "box up: Yes, Remember, No, and the question"),
]
for ch in [b"a", b"d", b"e", b"k", b"n", b"o", b"r", b"s", b"w", b"y"]:
    scenario += [("keys", ch), ("wait", 0.35)]
scenario += [
    ("show", "after the ten letters (want: still asking)"),
    ("keys", b"\x1by"), ("wait", 2.5),
    ("show", "Alt-Y answers it (want: the record says you allowed it)"),
]
