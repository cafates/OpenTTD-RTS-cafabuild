#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: draw the sprites of the units and buildings and build rts.grf.

Vehicles and buildings are rendered from small models (vehicles.py, buildings.py, renderer in model.py)
in the style of the original graphics. Soldiers and civilians are jointed dolls (figures.py), the
explosions, smoke, fire and blood are in effects.py. Only the markers and the trenches are drawn here.

Usage (from the repository root, needs Pillow, numpy and grfcodec):
    python3 media/baseset/rts/make_placeholders.py

Writes media/baseset/rts/sprites/rts.png and media/baseset/rts/rts.nfo,
then runs grfcodec to produce media/baseset/rts.grf (committed to git, so
normal builds do not need grfcodec).

The sprites are 8bpp in the DOS palette. Palette indices 198-205 are the
company colour range: OpenTTD recolours them to the owner's colour.

Sprite order inside rts.grf (must match src/rts/rts_sprites.h):
    0             sprite count (pseudo sprite, loaded but unused)
    1 .. 440      soldiers: 5 weapons (rifle, smg, mg, at = rocket launcher, eng = engineer with a pistol)
                  x 8 directions (OpenTTD Direction order N, NE, E, SE, S, SW, W, NW)
                  x 11 frames (0 = standing, 1-8 = walking, 9 = aiming, 10 = shooting)
    441           selection ring (drawn under a selected soldier)
    442           destination flag (drawn at a selected squad's destination)
    443 .. 506    falling soldier: 8 directions x 2 ways (on the back, on the face) x 4 frames (hit, falling, falling, lying)
    507 .. 510    blood pools (4 variants)
    511 .. 513    blood spurt (3 frames)
    514 .. 517    dust of a bullet hitting the ground (4 frames)
    518 .. 520    spark of a bullet hitting a building or vehicle (3 frames)
    521           attack marker (above an attacked squad)
    522 .. 553    digging soldier: 8 directions x 4 frames
    554           earth around a trench (several are drawn along the trench line)
    555           pit of a trench, on top of the earth
    556           parapet drawn in front of a soldier standing in a trench
    557 .. 1100   civilians: 4 bodies (man with a hat, woman, man with a cap, woman with a headscarf) x 8 directions
                  x 17 frames (0 = standing, 1-8 = walking, 9-16 = running in panic)
    1101 .. 1356  falling civilians: 4 bodies x 8 directions x 2 ways x 4 frames, like the soldiers
    1357 .. 1428  hulls of vehicles: 9 kinds (tank, armoured car, armoured personnel carrier, towed gun, self-propelled gun,
                  and of the armoured train: locomotive, gun car, machine gun car, troop car)
                  x 8 directions; the guns are complete, on the way
    1429 .. 1500  turrets of the same vehicles, drawn on top of the hull; the guns are complete again, ready to fire;
                  empty for the locomotive and the troop car
    1501 .. 1572  burnt out wrecks of the same vehicles
    1573          selection ring of vehicles
    1574          flag in the centre of a town
    1575 .. 1586  buildings: 4 kinds (barracks, workshop, depot, pillbox)
                  x 3 stages (foundation, walls, finished), anchored at the northern corner
    1587 .. 1597  icons above the units: 5 weapons of infantry, 5 kinds of vehicles, armoured train; drawn in the size of the interface
    1598 .. 1599  what a squad rides on, right of its icon: train, road vehicle
    1600 .. 1613  explosion of a shell (14 frames)
    1614 .. 1633  explosion of a vehicle (20 frames)
    1634 .. 1641  smoke of a wreck (8 frames)
    1642 .. 1647  fire on a wreck (6 frames, a loop)
    1648 .. 1653  flash and smoke of the gun of a vehicle (6 frames)
    1654 .. 1658  burnt earth: 3 variants for shells, 2 for vehicles

Civilians wear clothes in the company colour range too: the game recolours them
with a different quiet colour for each civilian.
"""

import math
import os
import re
import subprocess
import sys

from PIL import Image

from buildings import draw_buildings, draw_town_flag
from effects import blood_pool, blood_spurt, draw_effects, dust, spark
from figures import draw_civilians, draw_diggers, draw_falling_civilians, draw_falling_soldiers, draw_soldiers
from icons import draw_icons
from vehicles import draw_vehicles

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


# Colours of the simple pictures below.
T = 0                                # transparent
CC_MID, CC_LIGHT = 201, 203          # company colours
RING = nearest((220, 252, 180))
POLE = nearest((64, 56, 48))
MARKER = nearest((236, 28, 28))
TRENCH = {'l': 109, 'o': 108, 'd': 107, 'D': 105, 'P': 104, 'K': 1}      # earth, from light to dark

WEAPONS = ['rifle', 'smg', 'mg', 'at', 'eng']


def draw_trench_bank():
    """The earth thrown up around a trench. The pits are drawn on top, so the banks run into one line."""
    rows = [
        '....lolol....',
        '..llolololo..',
        '.oloooooooll.',
        'loooooooooood',
        '.ododooododd.',
        '..dDodoDodd..',
        '....dDdDd....',
    ]
    return [[TRENCH.get(ch, T) for ch in row] for row in rows], -6, -3


def draw_trench_pit():
    """The bottom of a trench; several overlap along its line."""
    rows = [
        '..PPKPPKP..',
        '.PKKPKKKPP.',
        'PDDPDDPDDPD',
        '..DdDDdDD..',
    ]
    return [[TRENCH.get(ch, T) for ch in row] for row in rows], -5, -2


def draw_trench_parapet():
    """Earth in front of a soldier in a trench, hiding his legs."""
    rows = [
        '..lol.lo..',
        '.lololool.',
        'loodoooodo',
        '.dDododDd.',
    ]
    return [[TRENCH.get(ch, T) for ch in row] for row in rows], -5, -2


def draw_attack_marker():
    rows = [
        'XXXXXXX',
        '.XXXXX.',
        '..XXX..',
        '...X...',
    ]
    img = [[MARKER if ch == 'X' else T for ch in row] for row in rows]
    return img, -3, -4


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


def draw_vehicle_ring():
    """Ring under a selected vehicle: an ellipse twice as wide as high."""
    rx, ry = 21, 10.5
    w, h = 43, 22
    img = [[T] * w for _ in range(h)]
    for i in range(720):
        a = i * math.pi / 360
        img[round(10.5 + ry * math.sin(a))][round(21 + rx * math.cos(a))] = RING
    return img, -21, -11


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
    # Each sprite is (rows, xrel, yrel). The layout is written to rts.nfo; the numbers of the groups are in the description above.
    groups = [
        draw_soldiers(WEAPONS),
        [draw_ring(), draw_flag()],
        draw_falling_soldiers(),
        [blood_pool(variant) for variant in range(4)],
        [blood_spurt(frame) for frame in range(3)],
        [dust(frame) for frame in range(4)],
        [spark(frame) for frame in range(3)],
        [draw_attack_marker()],
        draw_diggers(),
        [draw_trench_bank(), draw_trench_pit(), draw_trench_parapet()],
        draw_civilians(),
        draw_falling_civilians(),
        draw_vehicles(),
        [draw_vehicle_ring(), draw_town_flag(nearest)],
        draw_buildings(),
        draw_icons(nearest),
        draw_effects(),
    ]
    sprites = [sprite for group in groups for sprite in group]
    if '--numbers' in sys.argv:
        first = 1
        for group in groups:
            print(first, '..', first + len(group) - 1)
            first += len(group)

    # Lay the sprites out in a sheet, in rows from left to right.
    sheet_w, pad = 640, 1
    places, x, y, row_h = [], pad, pad, 0
    for rows, _, _ in sprites:
        w, h = len(rows[0]), len(rows)
        if x + w + pad > sheet_w:
            x, y, row_h = pad, y + row_h + pad, 0
        places.append((x, y, w, h))
        x += w + pad
        row_h = max(row_h, h)
    sheet = Image.new('P', (sheet_w, y + row_h + pad), 0)
    sheet.putpalette([v for c in PAL for v in c])

    nfo_lines = [
        '// OpenTTD RTS sprites. Generated by make_placeholders.py, do not edit.',
        '// (Info version 32)',
        '// Format: spritenum imagefile depth xpos ypos xsize ysize xrel yrel zoom flags',
        '    0 * 4\t 00 00 00 00',
    ]
    for i, ((rows, xrel, yrel), (cx, cy, w, h)) in enumerate(zip(sprites, places)):
        for y in range(h):
            for x in range(w):
                sheet.putpixel((cx + x, cy + y), rows[y][x])
        nfo_lines.append(f'    {i + 1} sprites/rts.png 8bpp {cx} {cy} {w} {h} {xrel} {yrel} normal')

    os.makedirs(os.path.join(HERE, 'sprites'), exist_ok=True)
    sheet.save(os.path.join(HERE, 'sprites', 'rts.png'))
    with open(os.path.join(HERE, 'rts.nfo'), 'w') as f:
        f.write('\n'.join(nfo_lines) + '\n')

    # Preview at 2x for humans.
    grass = (72, 112, 40)
    preview = Image.new('RGB', sheet.size, grass)
    rgb = sheet.convert('RGB')
    for y in range(sheet.height):
        for x in range(sheet.width):
            if sheet.getpixel((x, y)) != 0:
                preview.putpixel((x, y), rgb.getpixel((x, y)))
    preview = preview.resize((sheet.width * 2, sheet.height * 2), Image.NEAREST)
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
