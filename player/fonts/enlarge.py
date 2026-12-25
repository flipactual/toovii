# Draws the large sizes of Old Wake from the 12 px one, as Playdate fonts:
#   Old Wake 24.fnt          every glyph, twice as large
#   Old Wake 48 Digits.fnt   0-9 . : four times as large
# Needs Pillow and numpy. The build does not run this: it reads the .fnt
# files, so a glyph can be touched up in them by hand (but not run this then).
#
# 24 px: the outline of each 12 px glyph is followed, and the steps of a slope
# or a curve in it become a curve; square ends and corners stay square.
# The digits, in both sizes, are drawn anew: with a nib that is as wide as
# Old Wake's upright strokes and as high as its thin ones.
import base64, io, os, sys
import numpy as np
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import font

SS = 8          # drawn this much larger, then averaged

# ---- 24 px ----
def contours(a):
    """The corners of every edge of a bitmap, the ink at the right hand."""
    a = np.pad(a, 1)
    ahead = {}
    for y, x in zip(*np.nonzero(a)):
        for dx, dy, p, q in ((0, -1, (x, y), (x + 1, y)), (1, 0, (x + 1, y), (x + 1, y + 1)),
                             (0, 1, (x + 1, y + 1), (x, y + 1)), (-1, 0, (x, y + 1), (x, y))):
            if not a[y + dy, x + dx]:
                ahead.setdefault(p, []).append(q)
    while ahead:
        start = p = next(iter(ahead))
        path, d = [p], None
        while True:
            c = ahead[p]
            q = c[0]
            if len(c) > 1 and d:            # two pixels that touch at a corner stay joined
                q = next((q for q in c if (q[0] - p[0], q[1] - p[1]) == (d[1], -d[0])), q)
            c.remove(q)
            if not c:
                del ahead[p]
            d, p = (q[0] - p[0], q[1] - p[1]), q
            if p == start:
                break
            path.append(p)
        n = len(path)
        way = lambda i: (path[(i + 1) % n][0] - path[i % n][0], path[(i + 1) % n][1] - path[i % n][1])
        yield [(path[i][0] - 1, path[i][1] - 1) for i in range(n) if way(i - 1) != way(i)]

def outline(corners, reach=1.5, step=3):
    n = len(corners)
    p = [np.array(c, float) for c in corners]
    edge = [p[(i + 1) % n] - p[i] for i in range(n)]
    size = [abs(e).sum() for e in edge]
    turn = [np.sign(edge[i - 1][0] * edge[i][1] - edge[i - 1][1] * edge[i][0]) for i in range(n)]
    for i in range(n):
        before, after = turn[i - 1], turn[(i + 1) % n]
        curve = (before == -turn[i] and size[i - 1] <= step) or (after == -turn[i] and size[i] <= step)
        if turn[i] > 0 and ((before > 0 and size[i - 1] <= 1) or (after > 0 and size[i] <= 1)):
            curve = False                   # the end of a thin stroke
        if not curve:
            yield p[i]
            continue
        a = p[i] - edge[i - 1] / size[i - 1] * min(size[i - 1] / 2, reach)
        b = p[i] + edge[i] / size[i] * min(size[i] / 2, reach)
        for u in np.linspace(0, 1, 7):
            yield (1 - u) ** 2 * a + 2 * u * (1 - u) * p[i] + u * u * b

def average(big, n):
    return big.reshape(big.shape[0] // n, n, -1, n).mean((1, 3)) >= .5

def twice(cols):
    a = np.array([[c >> y & 1 for c in cols] for y in range(font.ROWS)], bool)
    k = 2 * SS
    big = np.zeros((a.shape[0] * k, a.shape[1] * k), bool)
    for c in contours(a):
        im = Image.new("1", big.shape[::-1])
        ImageDraw.Draw(im).polygon([(x * k - .5, y * k - .5) for x, y in outline(c)], fill=1)
        big ^= np.asarray(im)
    return average(big, SS)

# ---- digits, in pixels of the 48 px size: 0 the top of a capital, 36 the line ----
def bez(*p):
    p, u = np.array(p, float), np.linspace(0, 1, 60)[:, None]
    if len(p) == 2:
        return (1 - u) * p[0] + u * p[1]
    return (1 - u) ** 3 * p[0] + 3 * u * (1 - u) ** 2 * p[1] + 3 * u * u * (1 - u) * p[2] + u ** 3 * p[3]

def arc(cx, cy, rx, ry, a, b):
    """Quarters of an ellipse from a to b: 0 its right, 1 bottom, 2 left, 3 top."""
    at = lambda q: np.array([(1, 0), (0, 1), (-1, 0), (0, -1)][q % 4], float) * (rx, ry) + (cx, cy)
    to = lambda q: np.array([(0, 1), (-1, 0), (0, -1), (1, 0)][q % 4], float) * (rx, ry) * .5523 * s
    s = 1 if b > a else -1
    return np.vstack([bez(at(q), at(q) + to(q), at(q + s) - to(q + s), at(q + s)) for q in range(a, b, s)])

class Glyph:
    def __init__(self, w):
        self.im = Image.new("1", (w * SS, 48 * SS))
        self.d = ImageDraw.Draw(self.im)
    def area(self, *pts):
        self.d.polygon([(x * SS - .5, (y + 4) * SS - .5) for x, y in pts], fill=1)
        return self
    def nib(self, path, rx=4, ry=2):
        for x, y in path:
            self.d.ellipse(((x - rx) * SS, (y + 4 - ry) * SS, (x + rx) * SS - 1, (y + 4 + ry) * SS - 1), fill=1)
        return self
    def rows(self, scale):
        return average(np.asarray(self.im), SS * 4 // scale)

DIGITS = {
    "0": Glyph(28).nib(arc(14, 18, 10, 16, 0, 4)).nib(bez((10.5, 26), (17.5, 10)), 1.6, 1.6),
    "1": Glyph(16).area((4, 36), (4, 9), (0, 9), (0, 6.5), (4, 5), (7.5, 0), (12, 0), (12, 36))
        .area((0, 36), (0, 32.5), (3, 32), (4, 29), (12, 29), (13, 32), (16, 32.5), (16, 36)),
    "2": Glyph(24).nib(arc(11.7, 11, 8.3, 9, 2, 4)).nib(bez((20, 11), (20, 19), (8, 22), (4, 33)), 4, 2.4)
        .nib([(4.4, 9)], 4.4, 3.6).area((0, 36), (0, 31.5), (19.5, 31.5), (21, 27), (24, 27), (24, 36)),
    "3": Glyph(24).nib(arc(11.5, 10, 8.2, 8, 2, 5)).nib(arc(11.5, 25.5, 8.5, 8.5, -1, 2))
        .nib(bez((8, 17.4), (12, 17.4)), 2, 1.8).nib([(4.2, 8.8)], 4.2, 3.6).nib([(4.2, 26.8)], 4.2, 3.8),
    "4": Glyph(28).area((15, 0), (23, 0), (23, 36), (15, 36))
        .area((0, 28), (0, 24), (15.5, 0), (19.5, 0), (4.5, 24), (28, 24), (28, 28))
        .area((11, 36), (11, 32.5), (14, 32), (15, 30), (23, 30), (24, 32), (27, 32.5), (27, 36)),
    "5": Glyph(24).area((3, 0), (22, 0), (20.5, 6.5), (6, 6.5), (5.5, 17), (2.5, 19)).nib(arc(11.5, 24, 8.5, 10, -1, 2))
        .nib(bez((4.5, 17.5), (6.5, 15.5), (9, 14), (11.5, 14)), 2, 2).nib([(4.2, 26.5)], 4.2, 3.8),
    "6": Glyph(24).nib(arc(12, 24, 8, 10, 0, 4)).nib(bez((4, 24), (4, 12), (10, 2.5), (20, 2))).nib([(20, 3.4)], 2.5, 2),
    "7": Glyph(24).area((0, 0), (24, 0), (24, 6), (14.5, 24), (13.5, 36), (5, 36), (6, 25), (17, 6.5), (4.5, 6.5), (3, 11), (0, 11)),
    "8": Glyph(24).nib(arc(12, 9.6, 7.4, 7.6, 0, 4), 3.8).nib(arc(12, 25.6, 8, 8.4, 0, 4)),
    "9": Glyph(24).nib(arc(12, 12, 8, 10, 0, 4)).nib(bez((20, 12), (20, 24), (14, 33.5), (4, 34))).nib([(4, 32.6)], 2.5, 2),
    ".": Glyph(8).area((0, 28), (8, 28), (8, 36), (0, 36)),
    ":": Glyph(8).area((0, 28), (8, 28), (8, 36), (0, 36)).area((0, 12), (8, 12), (8, 20), (0, 20)),
}

def save(name, glyphs, pairs, gap):
    w, h = max(g.shape[1] for g in glyphs.values()), len(glyphs[next(iter(glyphs))])
    sheet = Image.new("RGBA", (w * 16, -(-len(glyphs) // 16) * h))
    for i, g in enumerate(glyphs.values()):
        ink = np.zeros(g.shape + (4,), np.uint8)
        ink[g] = (0, 0, 0, 255)
        sheet.paste(Image.fromarray(ink), (i % 16 * w, i // 16 * h))
    data = io.BytesIO()
    sheet.save(data, "png")
    data = base64.b64encode(data.getvalue()).decode()
    with open(os.path.join(HERE, name), "w", encoding="utf-8") as f:
        f.write("datalen=%d\ndata=%s\nwidth=%d\nheight=%d\n\ntracking=%d\n\n" % (len(data), data, w, h, gap))
        for c, g in glyphs.items():
            f.write("%s\t%d\n" % ("space" if c == " " else c, g.shape[1]))
        for p, n in pairs.items():
            f.write("%s\t%d\n" % (p, n))

if __name__ == "__main__":
    small, pairs, gap = font.load(font.FONT)
    for c, g in DIGITS.items():
        assert g.im.width == len(small[c]) * 4 * SS, c      # so the 12 px pairs hold
    save("Old Wake 24.fnt", {c: DIGITS[c].rows(2) if c in "0123456789" else twice(cols) for c, cols in small.items()},
         {p: n * 2 for p, n in pairs.items()}, gap * 2)
    save("Old Wake 48 Digits.fnt", {c: g.rows(4) for c, g in DIGITS.items()}, {}, gap * 4)
