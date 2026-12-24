# Writes font.h: a 5x7 pixel font for the player's own screens.
# Each glyph is 7 rows of 5 columns; '#' is a lit pixel.
# The font has capitals only: the player draws small letters as capitals.
# It covers every other printable ASCII character.
import sys

G = {
' ': ["     "]*7,
'A': [" ### ","#   #","#   #","#####","#   #","#   #","#   #"],
'B': ["#### ","#   #","#   #","#### ","#   #","#   #","#### "],
'C': [" ### ","#   #","#    ","#    ","#    ","#   #"," ### "],
'D': ["#### ","#   #","#   #","#   #","#   #","#   #","#### "],
'E': ["#####","#    ","#    ","#### ","#    ","#    ","#####"],
'F': ["#####","#    ","#    ","#### ","#    ","#    ","#    "],
'G': [" ### ","#   #","#    ","# ###","#   #","#   #"," ####"],
'H': ["#   #","#   #","#   #","#####","#   #","#   #","#   #"],
'I': [" ### ","  #  ","  #  ","  #  ","  #  ","  #  "," ### "],
'J': ["  ###","   # ","   # ","   # ","   # ","#  # "," ##  "],
'K': ["#   #","#  # ","# #  ","##   ","# #  ","#  # ","#   #"],
'L': ["#    ","#    ","#    ","#    ","#    ","#    ","#####"],
'M': ["#   #","## ##","# # #","# # #","#   #","#   #","#   #"],
'N': ["#   #","##  #","# # #","#  ##","#   #","#   #","#   #"],
'O': [" ### ","#   #","#   #","#   #","#   #","#   #"," ### "],
'P': ["#### ","#   #","#   #","#### ","#    ","#    ","#    "],
'Q': [" ### ","#   #","#   #","#   #","# # #","#  # "," ## #"],
'R': ["#### ","#   #","#   #","#### ","# #  ","#  # ","#   #"],
'S': [" ####","#    ","#    "," ### ","    #","    #","#### "],
'T': ["#####","  #  ","  #  ","  #  ","  #  ","  #  ","  #  "],
'U': ["#   #","#   #","#   #","#   #","#   #","#   #"," ### "],
'V': ["#   #","#   #","#   #","#   #","#   #"," # # ","  #  "],
'W': ["#   #","#   #","#   #","# # #","# # #","# # #"," # # "],
'X': ["#   #","#   #"," # # ","  #  "," # # ","#   #","#   #"],
'Y': ["#   #","#   #"," # # ","  #  ","  #  ","  #  ","  #  "],
'Z': ["#####","    #","   # ","  #  "," #   ","#    ","#####"],
'0': [" ### ","#   #","#  ##","# # #","##  #","#   #"," ### "],
'1': ["  #  "," ##  ","  #  ","  #  ","  #  ","  #  "," ### "],
'2': [" ### ","#   #","    #","   # ","  #  "," #   ","#####"],
'3': ["#####","   # ","  #  ","   # ","    #","#   #"," ### "],
'4': ["   # ","  ## "," # # ","#  # ","#####","   # ","   # "],
'5': ["#####","#    ","#### ","    #","    #","#   #"," ### "],
'6': ["  ## "," #   ","#    ","#### ","#   #","#   #"," ### "],
'7': ["#####","    #","   # ","  #  "," #   "," #   "," #   "],
'8': [" ### ","#   #","#   #"," ### ","#   #","#   #"," ### "],
'9': [" ### ","#   #","#   #"," ####","    #","   # "," ##  "],
'.': ["     ","     ","     ","     ","     "," ##  "," ##  "],
',': ["     ","     ","     ","     "," ##  ","  #  "," #   "],
':': ["     "," ##  "," ##  ","     "," ##  "," ##  ","     "],
'-': ["     ","     ","     ","#####","     ","     ","     "],
'+': ["     ","  #  ","  #  ","#####","  #  ","  #  ","     "],
'/': ["     ","    #","   # ","  #  "," #   ","#    ","     "],
'!': ["  #  ","  #  ","  #  ","  #  ","  #  ","     ","  #  "],
'?': [" ### ","#   #","    #","   # ","  #  ","     ","  #  "],
"'": ["  #  ","  #  "," #   ","     ","     ","     ","     "],
'"': [" # # "," # # ","     ","     ","     ","     ","     "],
'(': ["   # ","  #  "," #   "," #   "," #   ","  #  ","   # "],
')': [" #   ","  #  ","   # ","   # ","   # ","  #  "," #   "],
'&': [" ##  ","#  # ","# #  "," #   ","# # #","#  # "," ## #"],
'_': ["     ","     ","     ","     ","     ","     ","#####"],
'#': [" # # "," # # ","#####"," # # ","#####"," # # "," # # "],
'%': ["##   ","##  #","   # ","  #  "," #   ","#  ##","   ##"],
'$': ["  #  "," ####","# #  "," ### ","  # #","#### ","  #  "],
'*': ["     ","# # #"," ### ","#####"," ### ","# # #","     "],
';': ["     "," ##  "," ##  ","     "," ##  ","  #  "," #   "],
'<': ["   # ","  #  "," #   ","#    "," #   ","  #  ","   # "],
'=': ["     ","     ","#####","     ","#####","     ","     "],
'>': [" #   ","  #  ","   # ","    #","   # ","  #  "," #   "],
'@': [" ### ","#   #","# ###","# # #","# ###","#    "," ####"],
'[': [" ### "," #   "," #   "," #   "," #   "," #   "," ### "],
'\\': ["     ","#    "," #   ","  #  ","   # ","    #","     "],
']': [" ### ","   # ","   # ","   # ","   # ","   # "," ### "],
'^': ["  #  "," # # ","#   #","     ","     ","     ","     "],
'`': [" #   ","  #  ","   # ","     ","     ","     ","     "],
'{': ["   ##","  #  ","  #  "," #   ","  #  ","  #  ","   ##"],
'|': ["  #  ","  #  ","  #  ","  #  ","  #  ","  #  ","  #  "],
'}': ["##   ","  #  ","  #  ","   # ","  #  ","  #  ","##   "],
'~': ["     ","     "," #   ","# # #","   # ","     ","     "],
'\x7f': ["     ","     ","     ","     ","     ","     ","# # #"],   # "..." where a name is cut
# icons, stored at the control-code slots the player uses
'\x01': ["#    ","##   ","###  ","#### ","###  ","##   ","#    "],   # play
'\x02': ["## ##","## ##","## ##","## ##","## ##","## ##","## ##"],   # pause
'\x03': ["   # ","  ## ","#### ","#### ","#### ","  ## ","   # "],   # speaker
'\x04': ["  #  "," ### ","#####","     ","     ","     ","     "],   # up arrow
'\x05': ["     ","     ","     ","     ","#####"," ### ","  #  "],   # down arrow
}

# ---------- icons ----------
# Nine rows each, up to 11 columns; drawn by text() for the bytes 0x80 and up
# (icons.h has a string macro for each: I_SD " INSERT CARD"). The first
# LOADER_ICONS of them are all the loader has.
#
# The controls: the joystick is a cross, the knob a ring, the other button
# (back, and held: power) a bar. A filled part is what is pushed.
JOY = ["   ###   ","   # #   ","   # #   ","#### ####","#       #","#### ####","   # #   ","   # #   ","   ###   "]
def joy(up=0, down=0, left=0, right=0, press=0):
    """a pushed arm is a solid arrow head, wider than the arm; pressed, the middle is solid"""
    g = [list(r) for r in JOY]
    for d in range(3):                          # d: 0 at the tip; the head is 1, 3, 5 wide
        for k in range(4 - d, 5 + d):
            if up: g[d][k] = '#'
            if down: g[8 - d][k] = '#'
            if left: g[k][d] = '#'
            if right: g[k][8 - d] = '#'
        for k in list(range(0, 4 - d)) + list(range(5 + d, 9)):   # nothing beside the head
            if up: g[d][k] = ' '
            if down: g[8 - d][k] = ' '
            if left: g[k][d] = ' '
            if right: g[k][8 - d] = ' '
    for y in range(3, 6):
        for x in range(3, 6):
            if press: g[y][x] = '#'
    return ["".join(r) for r in g]
def flip(g): return [r[::-1] for r in g]

ICONS = [
('SD', 'the microSD card', [
 ' ######  ',
 '## # # # ',
 '## # # # ',
 '######## ',
 '######## ',
 '####### ',
 '####### ',
 '######## ',
 '######## ',
]),
('JOY', 'the joystick, seen from the front: its round cap in its collar; alone it comes with PRESS or HOLD', [
 '  ###  ',
 ' #   # ',
 '# ### #',
 '# ### #',
 '# ### #',
 ' #   # ',
 '  ###  ',
]),
('POWER', 'off', [
 '    #    ',
 '  # # #  ',
 ' #  #  # ',
 '#   #   #',
 '#   #   #',
 '#       #',
 ' #     # ',
 '  #####  ',
 '         ',
]),
('LR', 'the joystick pushed left or right', [
 '      ###      ',
 '  #  #   #  #  ',
 ' ## # ### # ## ',
 '### # ### # ###',
 ' ## # ### # ## ',
 '  #  #   #  #  ',
 '      ###      ',
]),
('UD', 'the joystick pushed up or down', [
 '   #   ',
 '  ###  ',
 ' ##### ',
 '       ',
 '  ###  ',
 ' #   # ',
 '# ### #',
 '# ### #',
 '# ### #',
 ' #   # ',
 '  ###  ',
 '       ',
 ' ##### ',
 '  ###  ',
 '   #   ',
]),
('BACK', 'the Back button: an arrow that turns back', [
 '           ',
 '   #       ',
 '  ##       ',
 ' ######### ',
 '########## ',
 ' #########',
 '  ##    ##',
 '   #    ##',
 '        ##',
 '  ########',
 '  ####### ',
]),
('PLAY', 'play', [
 '     ',
 '#    ',
 '##   ',
 '###  ',
 '#### ',
 '###  ',
 '##   ',
 '#    ',
 '     ',
]),
('PAUSE', 'pause', [
 '     ',
 '## ##',
 '## ##',
 '## ##',
 '## ##',
 '## ##',
 '## ##',
 '## ##',
 '     ',
]),
('STOP', 'stop', [
 '       ',
 '       ',
 '#####  ',
 '#####  ',
 '#####  ',
 '#####  ',
 '#####  ',
 '       ',
 '       ',
]),
('MOON', 'the sleep timer', [
 '   ###  ',
 '  ##    ',
 ' ##     ',
 ' ##     ',
 ' ##     ',
 ' ###   #',
 '  ##### ',
 '   ###  ',
 '        ',
]),
('VOL', 'the volume', [
 '    #    ',
 '   ##  # ',
 '#####   #',
 '##### # #',
 '##### # #',
 '#####   #',
 '   ##  # ',
 '    #    ',
 '         ',
]),
('MUTE', 'muted', [
 '    #     ',
 '   ##     ',
 '##### # # ',
 '#####  #  ',
 '##### # # ',
 '#####     ',
 '   ##     ',
 '    #     ',
 '          ',
]),
]
# every icon is 15 rows, the middle of them on the middle of a line of letters (shorter ones get empty rows)
ROWS = 15
ICONS = [(n, w, [""] * ((ROWS - len(g)) // 2) + g + [""] * (ROWS - len(g) - (ROWS - len(g)) // 2)) for n, w, g in ICONS]
LOADER_ICONS = 3

def icons_h(out):
    with open(out, "w") as f:
        f.write("/* generated by font.py: icons, drawn by text() for the bytes 0x80.. */\n")
        for i, (name, what, g) in enumerate(ICONS):
            assert len(g) == ROWS and max(len(r) for r in g) <= 15, name
            f.write('#define I_%s "\\x%02x"   /* %s */\n' % (name, 0x80 + i, what))
        f.write("#define ICON_ROWS %d\n" % ROWS)
        f.write("#ifdef LOADER\n#define N_ICONS %d\n#else\n#define N_ICONS %d\n#endif\n" % (LOADER_ICONS, len(ICONS)))
        f.write("/* the width, then the rows, bit 0 at the left */\nstatic const unsigned short icons[N_ICONS][1 + ICON_ROWS] = {\n")
        for i, (name, what, g) in enumerate(ICONS):
            if i == LOADER_ICONS:
                f.write("#ifndef LOADER\n")
            rows = [sum(1 << x for x in range(len(r)) if r[x] == '#') for r in g]
            f.write("  {%d,%s},\n" % (max(len(r.rstrip()) for r in g), ",".join("0x%03x" % v for v in rows)))
        f.write("#endif\n};\n")

def main(out):
    # table covers the icons 0x00..0x03, then 0x20..0x60 and 0x7b..0x7f (the
    # player upper-cases a..z); 5 column bytes per glyph, bit0 = top row
    tab = []
    for c in list(range(4)) + list(range(0x20, 0x61)) + list(range(0x7b, 0x80)):
        g = G.get(chr(c))
        cols = [0]*5
        assert g or c < 4, hex(c)
        if g:
            assert len(g) == 7 and all(len(r) == 5 for r in g), repr(chr(c))
            for x in range(5):
                for y in range(7):
                    if g[y][x] == '#':
                        cols[x] |= 1 << y
        tab += cols
    with open(out, "w") as f:
        f.write("/* generated by font.py */\nstatic const unsigned char font5x7[74*5] = {\n")
        for i in range(0, len(tab), 20):
            f.write("  " + ",".join("0x%02x" % v for v in tab[i:i+20]) + ",\n")
        f.write("};\n")

if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "font.h"
    main(out)
    icons_h(out[:-len("font.h")] + "icons.h")
