#!/usr/bin/env python3
"""Writes looplanes.svg.make: looplanes's page picture, made on the unit from the head and tail of its own tempo.svg.

Every word on looplanes's page is a text part of this picture, so it is set in the unit's own letters
(op1f_text_set). The lines, notes and playheads are painted over it on the frame's canvas. The layout numbers
here must agree with the enum "Layout" near the top of looplanes.cpp.

    python3 -I examples/looplanes/picture.py
"""
import os

HEAD, TAIL = 371, 7                 # tempo.svg's own head (xml, svg element) and its "</svg>\n"
STOCK = "from tempo.svg 43996 eb050950\nfrom tbuttons.svg 9734 162160ac"
# The play mark of the unit's tbuttons.svg: its path's geometry (from the space before `d="` to the tag's end),
# copied by an `m` line and moved to the top right of the page, about (456, 10) to (466, 21). PLAY_MADE is what
# the unit's map makes of it, checked by tools/picture_make.py against the unit's own pictures.
PLAY_AT, PLAY_LEN, PLAY_DX, PLAY_DY, PLAY_MADE = 9552, 174, 421500, -194680, 175
PLAY_DIM, PLAY_LIT = "#331C29", "#E52817"     # stopped: a shadow of red; playing: the orange knob's red

# Must match looplanes.cpp.
ROWS = 9
STAFF_Y, ROW_H = 44, 14
KNOB_X = (52, 160, 268, 376)        # the knob strip, moved left of the play mark
FOOT_X = (60, 180, 300, 420)        # the footer, over T1-T4
LABEL_Y, VALUE_Y = 6, 20
FOOT_TEXT_Y = 200
HEAD_LINE_Y, FOOT_Y = 38, 192
STATUS_Y = STAFF_Y + ROWS * ROW_H + 4
# Letter heights: knob labels, knob values, lane rows, status and footer, hints.
LABEL_H, VALUE_H, ROW_TEXT_H, SMALL_H, HINT_H = 7, 11, 8, 7, 10

GREY = "#A2A4A6"
LIGHT = "#CDD0C2"
DARK = "#4A5157"
KNOB = ("#4C7DA8", "#DDBD86", "#CDD0C2", "#E52817")   # blue, ochre, grey, orange: the four knobs
RED = "#E52817"
OCHRE = "#DDBD86"
ARROW_X, ARROW_BLUE = 53, "#5383EC"   # the out-of-view arrows: left edge, triangle colour


def part(name, x, y, colour, h):
    """A text placeholder: its top-left at (x, y); the stroke's height `h` is the letters' height."""
    return ('<g id="%s"><path fill="none" stroke="%s" stroke-width="1.3" stroke-linecap="square" d="M%d,%dV%d"/></g>\n'
            % (name, colour, x, y + h, y))


def body():
    out = ['<rect fill="#000000" width="480" height="224"/>\n',
           # The selected lane's dark band, moved to its row by op1f_move; under the row's letters.
           # The rules under the knob strip and over the footer.
           '<rect fill="#252A2D" x="8" y="%d" width="464" height="1"/>\n' % HEAD_LINE_Y,
           '<rect fill="#252A2D" x="8" y="%d" width="464" height="1"/>\n' % FOOT_Y,
           '<g id="ll_sel"><rect fill="#101318" x="8" y="%d" width="464" height="%d"/></g>\n' % (STAFF_Y - 1, ROW_H)]
    for i, x in enumerate(KNOB_X):
        out.append(part("ll_k%d" % i, x, LABEL_Y, GREY, LABEL_H))
        out.append(part("ll_v%d" % i, x, VALUE_Y, KNOB[i], VALUE_H))
    for r in range(ROWS):
        y = STAFF_Y + r * ROW_H + 2
        out.append(part("ll_n%d" % r, 12, y, LIGHT, ROW_TEXT_H))
        out.append(part("ll_d%d" % r, 12, y, DARK, ROW_TEXT_H))
        out.append(part("ll_m%d" % r, 42, y, GREY, ROW_TEXT_H))
        out.append(part("ll_s%d" % r, 470, y, LIGHT, ROW_TEXT_H))
        out.append(part("ll_t%d" % r, 470, y, GREY, ROW_TEXT_H))
    # Arrows for lanes out of view, above and below: a white box with its corners
    # cut by a pixel (just rounded) and a blue triangle, in the mark column.
    for name, row, up in (("ll_up", 0, True), ("ll_dn", ROWS - 1, False)):
        x, y = ARROW_X, STAFF_Y + row * ROW_H + 2
        box = ("M%d,%dH%dL%d,%dV%dL%d,%dH%dL%d,%dV%dZ"
               % (x + 1, y, x + 8, x + 9, y + 1, y + 8, x + 8, y + 9, x + 1, x, y + 8, y + 1))
        if up:
            tri = "M%d,%dL%d,%dL%.1f,%dZ" % (x + 2, y + 7, x + 7, y + 7, x + 4.5, y + 2)
        else:
            tri = "M%d,%dL%d,%dL%.1f,%dZ" % (x + 2, y + 2, x + 7, y + 2, x + 4.5, y + 7)
        out.append('<g id="%s"><path fill="#FFFFFF" d="%s"/><path fill="%s" d="%s"/></g>\n' % (name, box, ARROW_BLUE, tri))
    out.append(part("ll_st", 470, STATUS_Y, GREY, SMALL_H))
    out.append(part("ll_sr", 470, STATUS_Y, RED, SMALL_H))
    out.append(part("ll_so", 470, STATUS_Y, OCHRE, SMALL_H))
    out.append(part("ll_h1", 240, 96, GREY, HINT_H))
    out.append(part("ll_h2", 240, 114, GREY, SMALL_H))
    for i, x in enumerate(FOOT_X):
        out.append(part("ll_f%d" % i, x, FOOT_TEXT_Y, GREY, SMALL_H))
    return "".join(out).encode()


def play(name, colour):
    """The unit's play mark as a part of ours: (our tag's head, the stock geometry, our tag's end)."""
    return ('<g id="%s"><path fill="%s"' % (name, colour)).encode(), "</g>\n".encode()


def main():
    literal = body()
    pieces = [literal]
    for name, colour in (("ll_play0", PLAY_DIM), ("ll_play1", PLAY_LIT)):
        pieces += list(play(name, colour))
    own = sum(len(p) for p in pieces)
    size = HEAD + own + 2 * PLAY_MADE + TAIL
    text = ("op1f picture 2\nsize %d\n%s\nc 0 0 %d\n" % (size, STOCK, HEAD)).encode()
    text += b"a %d\n" % len(literal) + literal + b"\n"
    for i in range(2):
        head, end = pieces[1 + 2 * i], pieces[2 + 2 * i]
        text += b"a %d\n" % len(head) + head + b"\n"
        text += b"m 1 %d %d 1000 %d %d\n" % (PLAY_AT, PLAY_LEN, PLAY_DX, PLAY_DY)
        text += b"a %d\n" % len(end) + end + b"\n"
    text += ("c 0 %d %d\n" % (43996 - TAIL, TAIL)).encode()
    literal = b"".join(pieces)
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(here, "looplanes.svg.make"), "wb") as f:
        f.write(text)
    print("looplanes.svg.make: picture of %d bytes, %d of them its own" % (size, len(literal)))


if __name__ == "__main__":
    main()
