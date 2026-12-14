# Where a click puts the caret.  Run at 14 rows and 60 columns, which is the
# size the measurements below were taken at: the line types out onto two wrapped
# rows so that "the second row" exists, and each click is followed by a
# character, because a caret nobody typed with proves nothing.
#
# Expected, as measured on 2026-12-13 (atui 5bc98ca):
#   click column 6 of the second wrapped row -> Z lands between `julie` and ` kilo lima`
#   click column 58 of a 19-column row       -> caret at the end of that row
#   click the separator at column 20         -> same column of the first row
#   click in the transcript                  -> keyboard stays in the prompt
#
# Backs: "A click in the prompt puts the caret where it landed".
line = b"alpha bravo charlie delta echo foxtrot golf hotel india juliet kilo lima"
scenario = [
    ("wait", 2.0),
    ("type", line),
    ("wait", 0.6),
    ("show", "two wrapped rows, caret at the end"),
]
scenario += click(6, 13)
scenario += [("type", b"Z"), ("wait", 0.4), ("show", "clicked row 2 at col 6, typed Z")]
scenario += click(58, 13)
scenario += [("show", "clicked past the end of the second row")]
scenario += click(20, 11)
scenario += [("show", "clicked the separator row at col 20"),
             ("type", b"Q"), ("wait", 0.4),
             ("show", "Q landed in the first row, at the clicked column")]
scenario += [
    ("keys", b"\r"),          # submit what is in the box, so the prompt is empty
    ("wait", 2.5),
    ("keys", b"\r"),          # decline the tool the scripted model asks for
    ("wait", 1.5),
    ("show", "a transcript with rows in it"),
]
scenario += click(20, 4)      # a click in the transcript, not in the prompt
scenario += [
    ("type", b"type after the click"), ("wait", 0.6),
    ("show", "the keyboard still reaches the prompt"),
]
