# Writes font.h and icons.h: the letters and the pictures of the player's own
# screens.
#
# The letters are Old Wake by Antimagic (CC0,
# https://antimagic-software.itch.io/old-wake), as it comes: a Playdate font
# file, which is a picture of all glyphs in 12x12 cells, the width of each,
# and pairs that stand closer together. FONT=<another .fnt> builds with that.
import base64, os, re, struct, sys, zlib

FONT = os.environ.get("FONT") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "fonts", "Old Wake v1-2.fnt")
ROWS = 12       # of a glyph: 0 accents, 1-9 capitals, 10 and 11 what hangs under the line

def png(data):
    """The rows of an 8-bit RGBA PNG, each a list of (r, g, b, a)."""
    at, idat = 8, b""
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + n]
        if kind == b"IHDR":
            w, h, depth, colour, _, _, lace = struct.unpack(">IIBBBBB", body)
            assert (depth, colour, lace) == (8, 6, 0), "not an 8-bit RGBA PNG"
        elif kind == b"IDAT":
            idat += body
        at += 12 + n
    raw, rows, last = zlib.decompress(idat), [], bytes(w * 4)
    for y in range(h):
        line = bytearray(raw[y * (w * 4 + 1):(y + 1) * (w * 4 + 1)])
        how = line.pop(0)
        for x in range(w * 4):
            a, b, c = line[x - 4] if x > 3 else 0, last[x], last[x - 4] if x > 3 else 0
            p = a + b - c
            pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            paeth = a if pa <= pb and pa <= pc else b if pb <= pc else c
            line[x] = (line[x] + (0, a, b, (a + b) // 2, paeth)[how]) & 255
        rows.append([tuple(line[x:x + 4]) for x in range(0, w * 4, 4)])
        last = bytes(line)
    return rows

def load(path):
    """{character: its columns, bit 0 the top row}, {pair: how much closer}, the gap between glyphs."""
    text = open(path, encoding="utf-8").read()
    def value(key):
        return re.search(r"^%s=(.*)$" % key, text, re.M)[1]
    sheet, w, h = png(base64.b64decode(value("data"))), int(value("width")), int(value("height"))
    glyphs, pairs = {}, {}
    assert h <= ROWS
    for m in re.finditer(r"^(space|..?)\t+(-?\d+)$", text, re.M):
        name, n = m[1].replace("space", " "), int(m[2])
        if len(name) == 2:
            pairs[name] = n
            continue
        i = len(glyphs)
        x0, y0 = i % (len(sheet[0]) // w) * w, i // (len(sheet[0]) // w) * h
        ink = lambda x, y: x < w and sheet[y0 + y][x0 + x][3] > 127
        glyphs[name] = [sum(1 << y for y in range(h) if ink(x, y)) for x in range(n)]
    return glyphs, pairs, int(value("tracking"))

# ---------- icons ----------
# One size: every icon is SIZE x SIZE and touches the edges of that box, at
# least top and bottom or left and right. Drawn by text() for the bytes 0x80
# and up (icons.h has a string macro for each: I_SD " INSERT CARD"). The
# first LOADER_ICONS of them are all the loader has.
#
# The controls: the joystick is a cross when it is pressed, and two arrows
# with the stick between them when it is pushed; the knob is a solid disc with
# its mark, the Back button an arrow that turns back.
SIZE = 11
ICONS = [
('SD', 'the microSD card', """
 ########..
 #.#.#.##..
 #.#.#.###.
 #.#.#.###.
 #########.
 ########..
 ########..
 #########.
 ##########
 ##########
 ##########
"""),
('JOY', 'the joystick: a cross; it comes with PRESS or HOLD', """
 ...#####...
 ...#####...
 ...#####...
 ###########
 ###########
 ###########
 ###########
 ###########
 ...#####...
 ...#####...
 ...#####...
"""),
('POWER', 'off', """
 .....#.....
 ..#..#..#..
 .##..#..##.
 ##...#...##
 #....#....#
 #....#....#
 #.........#
 ##.......##
 .##.....##.
 ..#######..
 ...#####...
"""),
('BACK', 'the Back button: an arrow that turns back', """
 ...#.......
 ..##.......
 .########..
 ##########.
 .##########
 ..##....###
 ...#.....##
 .........##
 ........###
 ..########.
 ..#######..
"""),
('LR', 'the joystick pushed left or right: the two arrows, and the stick between them', """
 ...........
 ...........
 ..#.....#..
 .##.....##.
 .##.###.##.
 ###.###.###
 .##.###.##.
 .##.....##.
 ..#.....#..
 ...........
 ...........
"""),
('UD', 'the joystick pushed up or down', """
 .....#.....
 ...#####...
 ..#######..
 ...........
 ....###....
 ....###....
 ....###....
 ...........
 ..#######..
 ...#####...
 .....#.....
"""),
('KNOB', 'the knob: a solid disc with a nick in its rim', """
 ...##.##...
 .####.####.
 .####.####.
 #####.#####
 ###########
 ###########
 ###########
 ###########
 .#########.
 .#########.
 ...#####...
"""),
('MOON', 'the sleep timer', """
 ....###....
 ..####.....
 .####......
 ####.......
 ####.......
 ####.......
 #####......
 ######...##
 .#########.
 ..#######..
 ....###....
"""),
('VOL', 'the volume', """
 ....#......
 ...##....#.
 ..###.....#
 #####..#..#
 #####...#.#
 #####...#.#
 #####...#.#
 #####..#..#
 ..###.....#
 ...##....#.
 ....#......
"""),
('MUTE', 'muted', """
 ....#......
 ...##......
 ..###......
 #####.#...#
 #####..#.#.
 #####...#..
 #####..#.#.
 #####.#...#
 ..###......
 ...##......
 ....#......
"""),
('PLAY', 'it plays', """
 .##........
 .####......
 .#####.....
 .#######...
 .#########.
 .##########
 .#########.
 .#######...
 .#####.....
 .####......
 .##........
"""),
('PAUSE', 'it is paused', """
 .###...###.
 .###...###.
 .###...###.
 .###...###.
 .###...###.
 .###...###.
 .###...###.
 .###...###.
 .###...###.
 .###...###.
 .###...###.
"""),
]
ICONS = [(n, w, [r.strip().ljust(SIZE, '.') for r in g.strip().split("\n")]) for n, w, g in ICONS]
LOADER_ICONS = 4

# The microSD card of a whole-screen message (panel() in toovii.h), drawn at
# its own size: # white, o the cheeks.
CARD = """
 ...###################........
 ..#####################.......
 .#######################......
 .###..###..###..###..###......
 ####..###..###..###..####.....
 ####..###..###..###..####.....
 ####..###..###..###..####.....
 ####..###..###..###..####.....
 #########################.....
 ###########################...
 ############################..
 #############################.
 #############################.
 ##############################
 ##############################
 ##############################
 ##############################
 #######..############..#######
 ######.#..##########.#..######
 ######....##########....######
 ######....##########....######
 #######..############..#######
 ############.####.############
 ###oooo#####.####.#####oooo###
 ###oooo######....######oooo###
 ##############################
 ##############################
 ##############################
 ##############################
 ##############################
 ##############################
 ##############################
 .############################.
 .############################.
 ..##########################..
 ...########################...
 .......####........####.......
 .......####........####.......
 ......#####........#####......
""".split()

def icons_h(out):
    with open(out, "w") as f:
        f.write("/* generated by font.py: icons, drawn by text() for the bytes 0x80.. */\n")
        for i, (name, what, g) in enumerate(ICONS):
            assert len(g) == SIZE and all(len(r) == SIZE for r in g), name
            across = [any(r[x] == '#' for r in g) for x in range(SIZE)]
            assert ("#" in g[0] and "#" in g[-1]) or (across[0] and across[-1]), name
            f.write('#define I_%s "\\x%02x"   /* %s */\n' % (name, 0x80 + i, what))
        f.write("#define ICON %d   /* every icon is this wide and this high */\n" % SIZE)
        f.write("#ifdef LOADER\n#define N_ICONS %d\n#else\n#define N_ICONS %d\n#endif\n" % (LOADER_ICONS, len(ICONS)))
        f.write("/* the columns, bit 0 the top row */\nstatic const unsigned short icons[N_ICONS][ICON] = {\n")
        for i, (name, what, g) in enumerate(ICONS):
            if i == LOADER_ICONS:
                f.write("#ifndef LOADER\n")
            cols = [sum(1 << y for y in range(SIZE) if g[y][x] == '#') for x in range(SIZE)]
            f.write("  {%s},\n" % ",".join("0x%03x" % v for v in cols))
        f.write("#endif\n};\n")
        assert all(len(r) == len(CARD[0]) <= 32 for r in CARD)
        f.write("/* the large card: its rows, bit 0 at the left, and those of its cheeks */\n")
        f.write("#define CARD_W %d\n#define CARD_H %d\n" % (len(CARD[0]), len(CARD)))
        cheeks = [y for y, r in enumerate(CARD) if "o" in r]
        f.write("#define CARD_CHEEKS %d   /* the first row with them; all such rows are the same */\n#define CARD_CHEEKS_H %d\n" % (cheeks[0], len(cheeks)))
        bits = lambda r, c: sum(1 << x for x, v in enumerate(r) if v == c)
        assert len({bits(CARD[y], "o") for y in cheeks}) == 1 and cheeks[-1] - cheeks[0] + 1 == len(cheeks)
        f.write("#define CARD_CHEEKS_X 0x%xu\n" % bits(CARD[cheeks[0]], "o"))
        f.write("static const unsigned big_card[CARD_H] = {\n")
        for i in range(0, len(CARD), 8):
            f.write("  " + ",".join("0x%x" % bits(r, "#") for r in CARD[i:i+8]) + ",\n")
        f.write("};\n")

def loader_chars():
    """The characters of the loader's messages: its strings in loader.c."""
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "loader.c")).read()
    src = re.sub(r"/\*.*?\*/|^#.*?$", "", src, flags=re.S | re.M)
    return set("".join(re.sub(r"\\.", "", s) for s in re.findall(r'"((?:[^"\\]|\\.)*)"', src))) | {" "}

def main(out):
    glyphs, pairs, gap = load(FONT)
    # "..." where a name is cut: three full stops, closer together
    dot = [c for c in glyphs["."] if c]
    glyphs["\x7f"] = (dot + [0, 0]) * 2 + dot
    few = loader_chars()
    chars = [chr(c) for c in list(range(32, 128)) + list(range(0xa1, 0x100)) if chr(c) in glyphs]
    assert all(c in glyphs for c in few) and not [c for c in map(chr, range(32, 127)) if c not in glyphs]
    chars = sorted(few) + [c for c in chars if c not in few]
    ascii = [chr(c) for c in range(32, 127)]
    kern = [sum(1 << b for b in range(8) if a + chr(32 + i * 8 + b) in pairs and pairs[a + chr(32 + i * 8 + b)] < 0)
            for a in ascii for i in range(12)]
    def table(f, typ, name, parts):
        """The loader has the first of the two parts only."""
        f.write("static const unsigned %s %s[] = {\n" % (typ, name))
        for part, vals in enumerate(parts):
            if part:
                f.write("#ifndef LOADER\n")
            for i in range(0, len(vals), 20):
                f.write("  " + ",".join("%d" % v if typ == "char" else "0x%x" % v for v in vals[i:i+20]) + ",\n")
            if part:
                f.write("#endif\n")
        f.write("};\n")
    halves = chars[:len(few)], chars[len(few):]
    with open(out, "w") as f:
        f.write("/* generated by font.py from %s */\n" % os.path.basename(FONT))
        f.write("#define FONT_GAP %d   /* between two glyphs */\n" % gap)
        f.write("#define FONT_ROWS %d\n" % ROWS)
        f.write("/* the characters there are, the loader's first */\n")
        table(f, "char", "font_ch", [[ord(c) for c in h] for h in halves])
        f.write("/* how many columns each has, and those of all of them, bit 0 the top row */\n")
        table(f, "char", "font_w", [[len(glyphs[c]) for c in h] for h in halves])
        table(f, "short", "font_cols", [[v for c in h for v in glyphs[c]] for h in halves])
        f.write("#ifndef LOADER\n/* pairs that stand one pixel closer: a bit for the second, 12 bytes for the first */\n")
        table(f, "char", "font_kern", [kern])
        f.write("#endif\n")

if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "font.h"
    main(out)
    icons_h(out[:-len("font.h")] + "icons.h")
