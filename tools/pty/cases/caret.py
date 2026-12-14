# The caret sweep: the places a caret can be wrong, walked in one run.  This is
# the instrument that came out of a caret complaint and found nothing wrong with
# the caret on the Linux front, so what it is for is keeping it that way -- every
# label below says what has to be true, and every one of them was true on
# 2026-12-13.
#
# The four things that can each put the caret in a different cell from where the
# next character goes: a wrapped row, a character two cells wide at the wrap
# boundary, a prompt taller than its panel (the view scrolls internally, `top_`),
# and a resize that rewraps everything under the caret.
#
# Backs: the caret half of the 2026-12-13 section, and the click fix's claim that
# the click uses the same column walk the caret is measured with.
para = b" ".join(b"word%02d" % n for n in range(1, 41))
wide = "漢字語".encode("utf-8")

scenario = [
    ("wait", 2.0),
    # A row's width minus one, then a two-cell character: it has to move to the
    # next row and the caret has to land after it, not after its first cell.
    ("type", b"0123456789" * 5 + b"abc"),
    ("wait", 0.5),
    ("show", "53 cells on the first row, caret after c"),
    ("type", wide),
    ("wait", 0.6),
    ("show", "wide characters after the boundary"),
    ("keys", b"\x1b[D"), ("wait", 0.4),
    ("show", "left once (a two-cell character is one step)"),
    ("keys", b"\x1b[A"), ("wait", 0.4),
    ("show", "up a wrapped row (column kept, clamped to that row)"),

    # Home/end and vertical moves across wrapped rows.
    ("keys", b"\x1b[H"), ("wait", 0.4),
    ("show", "home (want: first text row, col 1)"),
    ("keys", b"\x1b[B" * 3), ("wait", 0.6),
    ("show", "down three (want: same column, three rows down in the text)"),
    ("keys", b"\x1b[F"), ("wait", 0.4),
    ("show", "end (want: after the last character)"),

    # A prompt much taller than the panel: the view scrolls and the caret has to
    # stay on a row the panel actually shows.
    ("type", para), ("wait", 1.0),
    ("show", "a prompt taller than the panel, caret at the end"),
    ("keys", b"\x1b[H"), ("wait", 0.5),
    ("show", "home while scrolled (want: the top visible text row)"),

    # Typing while the answer streams: the transcript grows above, the panel is
    # re-shared under the caret, and what is typed still arrives in the box.
    ("keys", b"\x1b[F"), ("wait", 0.3), ("keys", b"\r"),
    ("wait", 1.2),
    ("type", b"typed while it answers"), ("wait", 0.6),
    ("show", "typed during the stream (want: in the box, caret after it)"),
    ("wait", 2.0),
    ("show", "settled"),
]
