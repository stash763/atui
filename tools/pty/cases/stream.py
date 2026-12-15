# How much screen a streamed answer pushes, counted rather than watched.  This is
# the only case in the kit that measures bytes instead of cells, because the thing
# it looks at -- a response area that flashes while an answer arrives -- is not a
# state a grid can show.  What a grid cannot show, the wire can: the classic writer
# draws a view by filling it with background and writing the text over it, so a
# driver that forwards every cell it is handed puts BOTH states on the screen, once
# per repaint, which is the flicker.  A driver that diffs against what the screen
# already holds sends the difference and the fill is never seen.
#
# Run it with the scripted model slowed down, since an answer that streams in 70 ms
# is a window too short to count in:
#
#     MODEL_REPEAT=6 MODEL_CHUNK_MS=60  ... tools/pty/drive.py ... \
#         --scenario tools/pty/cases/stream.py --record /tmp/stream.raw
#
# What to look for in the numbers, per front: bytes per second while the answer
# streams, and bytes per second afterwards with nothing happening.  The idle number
# matters as much as the streaming one -- a repaint that changes nothing should cost
# nothing (hardwvos2.cpp's shadow is documented at 0 B/s idle, against 6.2 KB/s
# before it).  And the raw recording answers the question the byte count only
# implies: whether runs of blank cells arrive at the screen with text written over
# them, which is two states and a flash, or whether what arrives is text alone.
#
# Backs: "a streamed answer costs what changed, not what was drawn".
scenario = [
    ("wait", 2.0),
    ("type", b"tell me a story"),
    ("keys", b"\r"),
    ("wait", 2.5),
    ("keys", b"\x1by"),
    ("do", lambda: traffic("while the answer streams", 4.0)),
    ("do", lambda: traffic("after it settled, idle", 2.0)),
    ("show", "the streamed answer on screen"),
]
