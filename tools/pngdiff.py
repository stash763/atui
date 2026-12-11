#!/usr/bin/env python3
"""Where two screenshots disagree, and whether one of them shows a focus rectangle.

    pngdiff.py diff    a.png b.png              differing pixels, and their box
    pngdiff.py focus   shot.png 45-68,74-97     dark pixels just inside each button

Both verbs exist for one reason: `GetGUIThreadInfo` says the keyboard is in a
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


if __name__ == '__main__':
    if len(sys.argv) >= 4 and sys.argv[1] == 'diff':
        sys.exit(diff(sys.argv[2], sys.argv[3]))
    if len(sys.argv) >= 4 and sys.argv[1] == 'focus':
        sys.exit(focus(sys.argv[2], [tuple(int(v) for v in e.split('-'))
                                     for e in sys.argv[3].split(',')]))
    print(__doc__)
