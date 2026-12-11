#!/usr/bin/env python3
"""Where two screenshots disagree, and whether one of them shows a focus rectangle.

    pngdiff.py diff      a.png b.png              differing pixels, and their box
    pngdiff.py focus     shot.png 45-68,74-97     dark pixels just inside each button
    pngdiff.py bars      shot.png 15-98@335,...   dark runs under each button's own label
    pngdiff.py underlines shot.png [min-width]   every isolated short run in the picture

All three verbs exist for one reason: `GetGUIThreadInfo` says the keyboard is in a
control, and `keybd_event` is the same operating system agreeing with itself.  A
claim about what a key did deserves a witness that did not answer the same call,
and a window that draws a dotted rectangle inside whatever it has focused is a
window that leaves evidence in pixels.  Three photographs of a column of buttons,
one per Tab stop, either show the rectangle moving down by exactly one button
pitch or they do not.

Measured that way on the Windows 10 box on 2026-12-10, over the Providers dialog's
three top buttons (`TESTING.md`, same date): the difference between consecutive
photographs was the same 105x53 block shifted by exactly the 29 px pitch, and the
dark-pixel count just inside each button's edges read 255, 231 and 235 for the
photographed button against 16 to 40 for its two neighbours.

`bars` answers the other question a screenshot is good for: an accelerator is a claim
about ink before it is a claim about behaviour, because `&New` in a template only means
anything once the dialog manager has eaten the ampersand and drawn a line under the N.
WM_GETTEXT hands back the ampersand untouched -- that is what a template text is -- so
the outside reader cannot tell a mnemonic from a control whose caption happens to hold
one.  A button's own label ends at a known row and the two rows below it belong to
nothing else: an underlined letter leaves a solid run of 8 to 10 pixels there and an
unlettered caption leaves none.  Boxes are given as `x0-x1@bottom`, the bottom being the
button's lower border, which the picture's own dark-row profile shows.

Why the decoder is written out here rather than imported: a measurement carried
by a library that resamples, colour-corrects or alpha-blends is a measurement of
the library.  What follows is the PNG format -- inflate plus the four scanline
filters -- which for a file written by .NET's `System.Drawing` (8-bit, no
interlace) is the whole of it, and 150x130 pixels are cheap enough to decode in
Python even when the answer is "count the dark ones".  Every answer prints the
colour count of the picture it decoded, because a picture of one colour and a
picture of a dialog are not the same evidence and a log should be able to tell.

Run with two paths; exit status is 0 when the pictures have the same size, since
a size mismatch means the comparison was asked the wrong question.
"""
import struct
import sys
import zlib


def load(path):
    """Decode a non-interlaced 8-bit PNG.  Returns (w, h, channels, pixels, colours).

    `pixels` is the filtered-out byte array, row-major, `channels` bytes a pixel.
    Depth, interlace and palette types other than the ones System.Drawing writes
    are refused rather than guessed at: a wrong guess here looks like a picture.
    """
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise SystemExit('%s is not a PNG' % path)
    pos, idat = 8, bytearray()
    w = h = depth = color = interlace = None
    while pos < len(data) - 8:
        n, typ = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if typ == b'IHDR':
            w, h, depth, color, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif typ == b'IDAT':
            idat += body
        elif typ == b'IEND':
            break
        pos += 12 + n
    if depth != 8 or interlace:
        raise SystemExit('%s: depth %s, interlace %s -- not the shape this decodes'
                         % (path, depth, interlace))
    chan = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    raw = zlib.decompress(bytes(idat))
    stride = w * chan
    out = bytearray(w * h * chan)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        f = raw[p]
        line = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for i in range(stride):
            a = line[i - chan] if i >= chan else 0
            b = prev[i]
            c = prev[i - chan] if i >= chan else 0
            x = line[i]
            if f == 1:
                line[i] = (x + a) & 0xFF
            elif f == 2:
                line[i] = (x + b) & 0xFF
            elif f == 3:
                line[i] = (x + ((a + b) >> 1)) & 0xFF
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (x + pred) & 0xFF
        out[y * stride:(y + 1) * stride] = line
        prev = line
    colours = len({bytes(out[i:i + chan]) for i in range(0, len(out), chan)})
    return w, h, chan, out, colours


def diff(a, b):
    """Print how much the two pictures disagree, and where."""
    wa, ha, ca, pa, nca = load(a)
    wb, hb, cb, pb, ncb = load(b)
    print('%s: %dx%d %dch %d colours   %s: %dx%d %dch %d colours'
          % (a, wa, ha, ca, nca, b, wb, hb, cb, ncb))
    if (wa, ha) != (wb, hb):
        print('different sizes: no pixel map, and no claim either')
        return 1
    if nca == 1 or ncb == 1:
        print('one of them has a single colour: a blank capture, not a screenshot')
    stride = wa * ca
    n = 0
    minx = miny = 10 ** 9
    maxx = maxy = -1
    for y in range(ha):
        base = y * stride
        for x in range(wa):
            i = base + x * ca
            if pa[i] != pb[i] or pa[i + 1] != pb[i + 1] or pa[i + 2] != pb[i + 2]:
                n += 1
                minx, miny = min(minx, x), min(miny, y)
                maxx, maxy = max(maxx, x), max(maxy, y)
    if not n:
        print('no differing pixel at all: the same picture, so this says nothing')
        return 0
    print('%d of %d pixels differ (%.1f%%); bounding box x %d..%d y %d..%d, %dx%d'
          % (n, wa * ha, 100.0 * n / (wa * ha), minx, maxx, miny, maxy,
             maxx - minx + 1, maxy - miny + 1))
    return 0


def focus(path, edges, dark_below=128):
    """Count dark pixels just inside each button's border: a focus rectangle, as ink.

    `edges` is a list of (top, bottom) rows for the buttons in the crop, read off
    the picture's own dark-row profile -- the rows that run the width of a button
    are its borders -- rather than guessed beside it.  A button's border and its
    label are deliberately outside the counted bands: the four rows under the top
    edge and the four above the bottom edge are where the focus rectangle's dotted
    runs sit and where nothing else of the button lives.
    """
    w, h, chan, px, colours = load(path)
    stride = w * chan
    print('%s: %dx%d, %d colours' % (path, w, h, colours))
    for (y0, y1) in edges:
        n = 0
        for y in list(range(y0 + 1, y0 + 5)) + list(range(y1 - 4, y1)):
            if not (0 <= y < h):
                continue
            for x in range(2, w - 1):
                i = y * stride + x * chan
                if (px[i] + px[i + 1] + px[i + 2]) / 3.0 < dark_below:
                    n += 1
        print('  button rows %d..%d: %d dark pixel(s) just inside its edges' % (y0, y1, n))
    return 0


def bars(path, boxes, dark_below=128):
    """The ink under a caption: a mnemonic's underline, counted rather than admired.

    Each box is (x0, x1, ybot): the caption's columns and the row of the button's own
    bottom border.  Every row in the box above that border is reported with its ink and
    its longest run, because the judgement has to be visible: the underline is a row of
    ink in ONE run that sits below a BLANK row, the gap being the leading the label was
    drawn with.  A caption's own strokes are several runs and never qualify, and a row
    whose ink continues into the next row is a descender, not an underline.  What the
    verb prints per box is therefore the isolated runs it found, and the rows around
    them, which is the whole of the evidence and nothing else.
    """
    w, h, chan, px, colours = load(path)
    stride = w * chan
    print('%s: %dx%d, %d colours' % (path, w, h, colours))

    def row(y, x0, x1):
        """(ink, runs, longest, x of the longest) for one row of a box."""
        if y < 0:
            return 0, 0, 0, 0
        ink = runs = run = best = at = 0
        for x in range(x0, x1 + 1):
            i = y * stride + x * chan
            if y < h and (px[i] + px[i + 1] + px[i + 2]) / 3.0 < dark_below:
                ink += 1
                if run == 0:
                    runs += 1
                run += 1
                if run > best:
                    best, at = run, x - run + 1
                continue
            run = 0
        return ink, runs, best, at

    for (x0, x1, ybot) in boxes:
        found = []
        profile = []
        top = max(0, ybot - 14)
        for y in range(top, ybot - 1):
            ink, runs, best, at = row(y, x0 + 2, x1 - 2)
            above = row(y - 1, x0 + 2, x1 - 2)
            # Four rows into the band at the earliest: an isolated run in the band's own
            # first rows is the top edge of something (a check box's square does this),
            # and an underline is by definition ink under other ink.
            if ink >= 6 and runs == 1 and above[0] == 0 and y - top >= 4:
                found.append('row %d: one run of %d at x=%d (row %d above is blank)'
                             % (y, best, at, y - 1))
            if ink:
                profile.append('%d:%d/%d' % (y, ink, runs))
        print('  box x %d..%d bottom %d -- ink:row/runs: %s' % (x0, x1, ybot, ' '.join(profile)))
        if found:
            for f in found:
                print('      underline: ' + f)
        else:
            print('      no underline: no single run below a blank row')
    return 0


def underlines(path, min_width=6, dark_below=128):
    """Every isolated short run in the picture: candidates, widths, and nothing decided.

    `bars` needs to be told where the buttons are.  This verb is the version that does
    not: it walks the whole frame and reports each run of dark pixels, between 6 px and
    12 px wide, whose own span is blank on the row immediately above.  That is the shape
    a mnemonic underline has -- ink belonging to nothing, hanging under a label with a
    row of leading between -- and stating it as a filter is the only way to find the
    underlines without already knowing which captions were expected to have them.

    The candidate list is printed in full on purpose.  Most of it is not underlines: a
    glyph with a gap in it (the inside of a `t`, the stem of a `j` clear of its bowl) is
    a short run under a blank row, and the honest way to separate them is the width,
    which for the font Windows drew these dialogs in is 9 px for the line and 6 or 7 px
    for the glyph gaps, plus one 10 px candidate that is the top edge of a check box.
    Whoever reads this decides with the widths in front of them, which is why the verb
    reports a width rather than an answer.
    """
    w, h, chan, px, colours = load(path)
    stride = w * chan

    def dark(x, y):
        if x < 0 or x >= w or y < 0 or y >= h:
            return False
        i = y * stride + x * chan
        return (px[i] + px[i + 1] + px[i + 2]) / 3.0 < dark_below

    print('%s: %dx%d, %d colours -- runs of %d..12 px with their own span blank above'
          % (path, w, h, colours, min_width))
    found = []
    for y in range(1, h):
        x = 0
        while x < w:
            if not dark(x, y):
                x += 1
                continue
            s = x
            while x < w and dark(x, y):
                x += 1
            width = x - s
            if width < min_width or width > 12:
                continue
            if any(dark(xx, y - 1) for xx in range(s - 1, x + 1)):
                continue
            found.append((y, s, x - 1, width))
    for (y, s, e, width) in found:
        print('  row %d: x %d..%d (%d px)' % (y, s, e, width))
    print('  %d candidate(s); the widths are the discriminator, and these are all of them'
          % len(found))
    return 0


if __name__ == '__main__':
    if len(sys.argv) >= 4 and sys.argv[1] == 'diff':
        sys.exit(diff(sys.argv[2], sys.argv[3]))
    if len(sys.argv) >= 4 and sys.argv[1] == 'focus':
        sys.exit(focus(sys.argv[2], [tuple(int(v) for v in e.split('-'))
                                     for e in sys.argv[3].split(',')]))
    if len(sys.argv) >= 4 and sys.argv[1] == 'bars':
        sys.exit(bars(sys.argv[2], [(int(b.split('-')[0]), int(b.split('-')[1].split('@')[0]),
                                    int(b.split('@')[1]))
                                    for b in sys.argv[3].split(',')]))
    if len(sys.argv) >= 3 and sys.argv[1] == 'underlines':
        sys.exit(underlines(sys.argv[2],
                            int(sys.argv[3]) if len(sys.argv) >= 4 else 6))
    print(__doc__)
