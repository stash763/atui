# The burst, the paste, and the Enter at the end of one.  ORDER IS THE CASE: the
# terminal retires the queue's timing guess the first time it sends a
# bracketed-paste marker, so step 1 has to happen before any marker has been
# seen.  Do not re-shuffle this file without re-reading what each step is for.
#
# Measured on 2026-12-13 (tvision b755755), and what each step shows:
#   1  text + Enter in one write(), before any marker -> the text sits in the
#      box.  This is the old behaviour kept on purpose for terminals that never
#      answer `?2004h`; it is the hole this fix leaves, and it is written down.
#   2  a two-line bracketed paste                -> inserted, nothing submitted
#   3  the same burst as step 1, after the marker -> submits
#   4  Enter typed after a paste                  -> submits
#
# `keys` is one write(); `type` is a byte at a time.  That difference is the
# whole experiment: three or more text events already in the queue is what the
# event queue calls a paste, and Enter counts as one of them on purpose.
#
# Backs: "A terminal that delimits its own pastes stops being second-guessed".
scenario = [
    ("wait", 2.0),
    ("keys", b"AAA burst\r"), ("wait", 1.5),
    ("show", "1 burst-typed Enter, no marker seen yet (want: not submitted)"),
    ("keys", b"\x1b[200~first pasted line\nsecond pasted line\x1b[201~"),
    ("wait", 1.5),
    ("show", "2 bracketed paste of two lines (want: in the box, not submitted)"),
    ("keys", b"\r"), ("wait", 1.5),
    ("show", "3 Enter typed after the paste (want: submitted)"),
    ("keys", b"\x1b[200~a line pasted\x1b[201~"), ("wait", 1.0),
    ("keys", b"BBB burst\r"), ("wait", 1.5),
    ("show", "4 burst-typed Enter again (want: submitted)"),
]
