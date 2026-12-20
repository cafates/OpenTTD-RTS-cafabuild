#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: draw the placeholder unit sprites and build rts.grf.

Usage (from the repository root, needs Pillow and grfcodec):
    python3 media/baseset/rts/make_placeholders.py

Writes media/baseset/rts/sprites/rts.png and media/baseset/rts/rts.nfo,
then runs grfcodec to produce media/baseset/rts.grf (committed to git, so
normal builds do not need grfcodec).

The sprites are 8bpp in the DOS palette. Palette indices 198-205 are the
company colour range: OpenTTD recolours them to the owner's colour.

Sprite order inside rts.grf (must match src/rts/rts_sprites.h):
    0           sprite count (pseudo sprite, loaded but unused)
    1 .. 40     soldier: 8 directions (OpenTTD Direction order N, NE, E, SE, S, SW, W, NW)
                x 5 frames (0 = standing, 1-4 = walking)
    41          selection ring (drawn under a selected soldier)
    42          destination flag (drawn at a selected squad's destination)
"""

import os
import re
import subprocess
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))


def load_dos_palette():
    """Read the DOS palette from src/table/palettes.h so the PNG matches OpenTTD exactly."""
    src = open(os.path.join(ROOT, 'src', 'table', 'palettes.h')).read()
    body = src.split('static const Palette _palette = {')[1].split('};')[0]
    cols = [(0, 0, 255)]  # index 0 is transparent; any colour works
    cols += [tuple(int(v) for v in c) for c in re.findall(r'M\(\s*(\d+),\s*(\d+),\s*(\d+)\)', body)]
    assert len(cols) == 256, len(cols)
    return cols


PAL = load_dos_palette()


def nearest(rgb, lo=1, hi=255):
    """Palette index closest to the given colour, avoiding special ranges."""
    best, best_d = None, None
    for i in range(lo, hi + 1):
        if 198 <= i <= 205:  # company colour range
            continue
        if 227 <= i <= 254:  # animated colours (water, lights)
            continue
        c = PAL[i]
        d = sum((a - b) ** 2 for a, b in zip(c, rgb))
        if best_d is None or d < best_d:
            best, best_d = i, d
    return best


# Colours used by the figures.
T = 0                                # transparent
OUTLINE = nearest((24, 24, 24))
SKIN = nearest((212, 160, 128))
SKIN_DARK = nearest((168, 112, 88))
HELMET = nearest((72, 80, 48))
HELMET_LIGHT = nearest((104, 112, 72))
BOOTS = nearest((40, 32, 24))
TROUSERS = nearest((80, 76, 56))
RIFLE = nearest((96, 64, 32))
CC_DARK, CC_MID, CC_LIGHT = 199, 201, 203   # company colours
RING = nearest((220, 252, 180))
POLE = nearest((64, 56, 48))

SOLDIER_W, SOLDIER_H = 7, 12
FEET_X, FEET_Y = 3, 11               # pixel that stands on the ground point

# Screen-space facing of each OpenTTD direction (N is up on the screen).
DIRECTIONS = [
    ('N', (0, -1)), ('NE', (1, -1)), ('E', (1, 0)), ('SE', (1, 1)),
    ('S', (0, 1)), ('SW', (-1, 1)), ('W', (-1, 0)), ('NW', (-1, -1)),
]


def draw_soldier(facing, frame):
    """Return a SOLDIER_W x SOLDIER_H list of rows with palette indices."""
    fx, fy = facing
    img = [[T] * SOLDIER_W for _ in range(SOLDIER_H)]

    def px(x, y, c):
        if 0 <= x < SOLDIER_W and 0 <= y < SOLDIER_H:
            img[y][x] = c

    profile = (fy == 0)             # pure side view
    back = (fy < 0)                 # looking away from the camera
    side = fx                       # -1 left, 0 centre, 1 right

    # Legs: frames 1..4 are a walk cycle, frame 0 is standing.
    stride = [0, 1, 0, -1, 0][frame]
    lift = [0, 1, 0, 1, 0][frame]
    if profile:
        # Legs swing forwards/backwards along the facing direction.
        lx, rx = 3 - stride * side, 3 + stride * side
        for y in range(8, 11):
            px(lx, y, TROUSERS)
            px(rx, y, TROUSERS)
        px(lx, 11, BOOTS)
        px(rx, 11, BOOTS)
    else:
        # Front/back view: legs apart, one lifted when walking.
        for i, x in enumerate((2, 4)):
            up = lift if (i == (frame // 2) % 2) else 0
            for y in range(8, 11 - up):
                px(x, y, TROUSERS)
            px(x, 11 - up, BOOTS)

    # Torso in company colours, lit from the top-left.
    for y in range(4, 8):
        for x in range(2, 5):
            c = CC_MID
            if x == 2:
                c = CC_LIGHT
            if x == 4 or y == 7:
                c = CC_DARK
            px(x, y, c)

    # Arms swing opposite to the legs.
    swing = stride if frame else 0
    if profile:
        ax = 3 + swing * side
        px(ax, 5, CC_DARK)
        px(ax, 6, SKIN_DARK)
    else:
        px(1, 4 + (1 if swing > 0 else 0), CC_DARK)
        px(1, 5 + (1 if swing > 0 else 0), SKIN_DARK)
        px(5, 4 + (1 if swing < 0 else 0), CC_DARK)
        px(5, 5 + (1 if swing < 0 else 0), SKIN_DARK)

    # Rifle slung over the shoulder, on the side away from the camera.
    rx = 3 - side if side else 5
    if profile:
        rx = 3 - side
    for y in range(1, 7):
        px(rx + (1 if y < 3 and side == 0 else 0), y, RIFLE)

    # Head with helmet.
    for x in range(2, 5):
        px(x, 0, HELMET)
        px(x, 1, HELMET_LIGHT if x == 2 else HELMET)
    px(1, 1, HELMET)
    px(5, 1, HELMET)
    for x in range(2, 5):
        px(x, 2, SKIN)
        px(x, 3, SKIN_DARK)
    if back:
        # Seen from behind: helmet and neck only.
        for x in range(2, 5):
            px(x, 2, HELMET)
    elif profile:
        # Face on the facing side, back of the head darker.
        px(3 - side, 2, HELMET)

    return img


def draw_ring():
    pattern = [
        '...XXXXX...',
        '.XX.....XX.',
        'X.........X',
        '.XX.....XX.',
        '...XXXXX...',
    ]
    img = [[RING if ch == 'X' else T for ch in row] for row in pattern]
    return img, -5, -2


def draw_flag():
    w, h = 6, 10
    img = [[T] * w for _ in range(h)]
    for y in range(h):
        img[y][0] = POLE
    for y in range(0, 4):
        for x in range(1, 6 - y // 2):
            img[y][x] = CC_LIGHT if y == 0 else CC_MID
    return img, 0, -9


def main():
    sprites = []  # (rows, xrel, yrel)
    for _, facing in DIRECTIONS:
        for frame in range(5):
            sprites.append((draw_soldier(facing, frame), -FEET_X, -FEET_Y))
    sprites.append(draw_ring())
    sprites.append(draw_flag())

    # Lay the sprites out in a sheet, one row per direction.
    cell_w, cell_h, pad = 16, 16, 2
    per_row = 5
    rows = (len(sprites) + per_row - 1) // per_row
    sheet = Image.new('P', (per_row * cell_w, rows * cell_h), 0)
    flat = []
    for c in PAL:
        flat.extend(c)
    sheet.putpalette(flat)

    nfo_lines = [
        '// OpenTTD RTS placeholder sprites. Generated by make_placeholders.py, do not edit.',
        '// (Info version 32)',
        '// Format: spritenum imagefile depth xpos ypos xsize ysize xrel yrel zoom flags',
        '    0 * 4\t 00 00 00 00',
    ]
    for i, (rows_px, xrel, yrel) in enumerate(sprites):
        h = len(rows_px)
        w = len(rows_px[0])
        cx = (i % per_row) * cell_w + pad
        cy = (i // per_row) * cell_h + pad
        for y in range(h):
            for x in range(w):
                sheet.putpixel((cx + x, cy + y), rows_px[y][x])
        nfo_lines.append(f'    {i + 1} sprites/rts.png 8bpp {cx} {cy} {w} {h} {xrel} {yrel} normal')

    os.makedirs(os.path.join(HERE, 'sprites'), exist_ok=True)
    sheet.save(os.path.join(HERE, 'sprites', 'rts.png'))
    with open(os.path.join(HERE, 'rts.nfo'), 'w') as f:
        f.write('\n'.join(nfo_lines) + '\n')

    # Preview at 8x for humans.
    grass = (72, 112, 40)
    preview = Image.new('RGB', sheet.size, grass)
    rgb = sheet.convert('RGB')
    for y in range(sheet.height):
        for x in range(sheet.width):
            if sheet.getpixel((x, y)) != 0:
                preview.putpixel((x, y), rgb.getpixel((x, y)))
    preview = preview.resize((sheet.width * 8, sheet.height * 8), Image.NEAREST)
    preview.save(os.path.join(HERE, 'preview.png'))

    # grfcodec wants <name>.nfo inside a "sprites" folder next to the png files.
    work = os.path.join(HERE, 'sprites')
    with open(os.path.join(work, 'rts.nfo'), 'w') as f:
        f.write('\n'.join(nfo_lines) + '\n')
    subprocess.run(['grfcodec', '-e', '-f', '-p', '1', 'rts.grf'], cwd=HERE, check=True)
    os.remove(os.path.join(work, 'rts.nfo'))
    os.replace(os.path.join(HERE, 'rts.grf'), os.path.join(HERE, '..', 'rts.grf'))
    print(f'Wrote {len(sprites)} sprites to media/baseset/rts.grf')


if __name__ == '__main__':
    sys.exit(main())
