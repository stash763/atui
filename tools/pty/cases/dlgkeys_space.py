# One step of the same measurement as cases/dlgkeys.py, in its own file because
# it ends the dialog: `Space` presses the button that has focus, and in the
# confirmation box focus lands on `No` (the buttons are inserted Yes-then-No and
# TGroup prepends), so Space declines.  That is the direction this wants.
#
# Backs: the Space sentence of "A dialog button answers its hot key only as an
# Alt chord".
scenario = [
    ("wait", 2.0),
    ("type", b"go"), ("wait", 0.3), ("keys", b"\r"),
    ("wait", 2.5),
    ("show", "box up"),
    ("keys", b" "), ("wait", 1.5),
    ("show", "after Space (want: box gone, record says you declined)"),
]
