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
in the style of the original graphics. Soldiers, civilians and effects are still simple placeholders.

Usage (from the repository root, needs Pillow, numpy and grfcodec):
    python3 media/baseset/rts/make_placeholders.py

Writes media/baseset/rts/sprites/rts.png and media/baseset/rts/rts.nfo,
then runs grfcodec to produce media/baseset/rts.grf (committed to git, so
normal builds do not need grfcodec).

The sprites are 8bpp in the DOS palette. Palette indices 198-205 are the
company colour range: OpenTTD recolours them to the owner's colour.

Sprite order inside rts.grf (must match src/rts/rts_sprites.h):
    0           sprite count (pseudo sprite, loaded but unused)
    1 .. 280    soldiers: 5 weapons (rifle, smg, mg, at = rocket launcher, eng = engineer with a pistol)
                x 8 directions (OpenTTD Direction order N, NE, E, SE, S, SW, W, NW)
                x 7 frames (0 = standing, 1-4 = walking, 5 = aiming, 6 = shooting)
    281         selection ring (drawn under a selected soldier)
    282         destination flag (drawn at a selected squad's destination)
    283 .. 306  falling soldier: 8 directions x 3 frames (hit, falling, lying)
    307 .. 309  blood pools (3 variants)
    310 .. 311  blood spurt (2 frames)
    312 .. 314  dust of a bullet hitting the ground (3 frames)
    315 .. 316  spark of a bullet hitting a building or vehicle (2 frames)
    317         attack marker (above an attacked squad)
    318 .. 333  digging soldier: 8 directions x 2 frames (shovel up, shovel in the ground)
    334         pit of a trench (several are drawn along the trench line)
    335         parapet drawn in front of a soldier standing in a trench
    336 .. 479  civilians: 2 bodies (man, woman) x 8 directions
                x 9 frames (0 = standing, 1-4 = walking, 5-8 = running in panic)
    480 .. 527  falling civilians: 2 bodies x 8 directions x 3 frames (hit, falling, lying)
    528 .. 551  hulls of vehicles: 3 kinds (tank, armoured car, armoured personnel carrier) x 8 directions
    552 .. 575  turrets of the same vehicles, drawn on top of the hull
    576 .. 599  burnt out wrecks of the same vehicles
    600         selection ring of vehicles
    601         flag in the centre of a town
    602 .. 613  buildings: 4 kinds (barracks, workshop, depot, pillbox)
                x 3 stages (foundation, walls, finished), anchored at the northern corner
    614 .. 621  icons above the units: 5 weapons of infantry, 3 kinds of vehicles; drawn in the size of the interface
    622 .. 623  what a squad rides on, right of its icon: train, road vehicle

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
METAL = nearest((48, 48, 52))
METAL_LIGHT = nearest((96, 96, 104))
TUBE_LIGHT = nearest((120, 128, 84))
FLASH_WHITE = nearest((255, 255, 220))
FLASH_YELLOW = nearest((255, 208, 48))
FLASH_ORANGE = nearest((240, 128, 24))
BLOOD = nearest((152, 8, 8))
BLOOD_DARK = nearest((100, 0, 0))
DUST = nearest((168, 152, 120))
DUST_DARK = nearest((128, 112, 88))
MARKER = nearest((236, 28, 28))
DIRT = nearest((150, 112, 68))
DIRT_DARK = nearest((100, 72, 40))
PIT = nearest((48, 36, 24))
HAT = nearest((72, 56, 44))
HAT_DARK = nearest((40, 32, 28))
HAIR = nearest((112, 72, 36))
HAIR_DARK = nearest((72, 44, 20))
CIV_TROUSERS = nearest((60, 60, 68))
STOCKINGS = nearest((176, 128, 104))
SHOES = nearest((36, 28, 20))

WEAPONS = ['rifle', 'smg', 'mg', 'at', 'eng']

# The figure is drawn on a 7 x 12 grid (as in M1) inside a wider canvas,
# so a weapon held to the side fits.
FIG_W = 7
SOLDIER_W, SOLDIER_H = 13, 12
SHIFT_X = (SOLDIER_W - FIG_W) // 2
FEET_X, FEET_Y = 3 + SHIFT_X, 11     # pixel that stands on the ground point

# Screen-space facing of each OpenTTD direction (N is up on the screen).
DIRECTIONS = [
    ('N', (0, -1)), ('NE', (1, -1)), ('E', (1, 0)), ('SE', (1, 1)),
    ('S', (0, 1)), ('SW', (-1, 1)), ('W', (-1, 0)), ('NW', (-1, -1)),
]


def draw_soldier(facing, frame, weapon='rifle', pose='normal'):
    """Return a SOLDIER_W x SOLDIER_H list of rows with palette indices.

    frame: 0 standing, 1-4 walking, 5 aiming, 6 shooting.
    pose: 'normal', or 'hit' (struck, leaning back) for the first dying frame.
    """
    fx, fy = facing
    img = [[T] * SOLDIER_W for _ in range(SOLDIER_H)]
    aiming = frame >= 5
    walk_frame = frame if frame <= 4 else 0

    def px(x, y, c):
        x += SHIFT_X
        if 0 <= x < SOLDIER_W and 0 <= y < SOLDIER_H:
            img[y][x] = c

    profile = (fy == 0)             # pure side view
    back = (fy < 0)                 # looking away from the camera
    side = fx                       # -1 left, 0 centre, 1 right

    # Legs: frames 1..4 are a walk cycle, the others stand.
    stride = [0, 1, 0, -1, 0][walk_frame]
    lift = [0, 1, 0, 1, 0][walk_frame]
    if profile:
        # Legs swing forwards/backwards along the facing direction.
        lx, rx = 3 - stride * side, 3 + stride * side
        if aiming:
            lx, rx = 3 - side, 3 + side   # firm stance
        for y in range(8, 11):
            px(lx, y, TROUSERS)
            px(rx, y, TROUSERS)
        px(lx, 11, BOOTS)
        px(rx, 11, BOOTS)
    else:
        # Front/back view: legs apart, one lifted when walking.
        for i, x in enumerate((2, 4)):
            up = lift if (i == (walk_frame // 2) % 2) else 0
            for y in range(8, 11 - up):
                px(x, y, TROUSERS)
            px(x, 11 - up, BOOTS)

    # Upper body is one pixel back when hit.
    hx = -side if pose == 'hit' else 0
    hy = 1 if pose == 'hit' and side == 0 else 0

    # Torso in company colours, lit from the top-left.
    for y in range(4, 8):
        for x in range(2, 5):
            c = CC_MID
            if x == 2:
                c = CC_LIGHT
            if x == 4 or y == 7:
                c = CC_DARK
            px(x + hx, y, c)
    if pose == 'hit':
        px(3 + hx, 5, BLOOD)

    def weapon_colours():
        if weapon == 'rifle':
            return RIFLE, METAL
        if weapon == 'at':
            return HELMET, TUBE_LIGHT
        return METAL, METAL_LIGHT

    body_c, tip_c = weapon_colours()
    length = {'rifle': 5, 'smg': 3, 'mg': 6, 'at': 4, 'eng': 2}[weapon]

    if aiming and pose == 'normal':
        # Arms forward, weapon pointing where the soldier looks.
        muzzle = None
        if profile:
            for k in range(1, length + 1):
                px(3 + side * (1 + k), 5, body_c if k < length else tip_c)
                if weapon == 'at':
                    px(3 + side * (1 + k), 4, tip_c)
                if weapon == 'mg' and k < length - 1:
                    px(3 + side * (1 + k), 6, METAL)
            px(3 + side, 5, SKIN_DARK)
            px(3 + side * 2, 6, SKIN_DARK)
            if weapon == 'mg':
                px(3 + side * (length - 1), 7, METAL)   # bipod
            muzzle = (3 + side * (2 + length), 5)
        elif fy > 0 and side != 0:
            # Towards the camera, diagonally.
            for k in range(1, length + 1):
                px(3 + side * (1 + k), 5 + k // 2, body_c if k < length else tip_c)
            px(3 + side, 5, SKIN_DARK)
            muzzle = (3 + side * (2 + length), 5 + (length + 1) // 2)
        elif fy < 0 and side != 0:
            # Away from the camera, diagonally.
            for k in range(1, length + 1):
                px(3 + side * (1 + k), 5 - k // 2, body_c if k < length else tip_c)
            px(3 + side, 5, SKIN_DARK)
            muzzle = (3 + side * (2 + length), 5 - (length + 1) // 2)
        elif fy > 0:
            # Straight at the camera: a short stub in front of the chest.
            px(3, 6, tip_c)
            px(3, 5, body_c)
            px(2, 6, SKIN_DARK)
            px(4, 6, SKIN_DARK)
            muzzle = (3, 7)
        else:
            # Straight away from the camera: the weapon is hidden by the body.
            px(1, 5, SKIN_DARK)
            px(5, 5, SKIN_DARK)
            muzzle = (3, 2)
        if weapon == 'at' and side != 0:
            # The tube lies on the shoulder and sticks out behind.
            for k in range(1, 4):
                px(3 - side * k, 4 + (0 if fy == 0 else -(k // 2) if fy > 0 else k // 2), tip_c)
        if frame == 6 and muzzle is not None:
            mx, my = muzzle
            px(mx, my, FLASH_WHITE)
            for ddx, ddy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                if (ddx, ddy) != (-side, 0) or side == 0:
                    px(mx + ddx, my + ddy, FLASH_YELLOW)
            px(mx + (side if side else 1) * 2, my, FLASH_ORANGE)
    else:
        # Arms swing opposite to the legs.
        swing = stride if walk_frame else 0
        if profile:
            ax = 3 + swing * side + hx
            px(ax, 5, CC_DARK)
            px(ax, 6, SKIN_DARK)
        else:
            px(1 + hx, 4 + (1 if swing > 0 else 0), CC_DARK)
            px(1 + hx, 5 + (1 if swing > 0 else 0), SKIN_DARK)
            px(5 + hx, 4 + (1 if swing < 0 else 0), CC_DARK)
            px(5 + hx, 5 + (1 if swing < 0 else 0), SKIN_DARK)

        if pose == 'normal':
            if weapon == 'eng':
                # The pistol is in its holster: a knapsack with a shovel on the back instead.
                if back:
                    for y in range(4, 7):
                        for x in range(2, 5):
                            px(x, y, DIRT if y == 4 else DIRT_DARK)
                    px(3, 3, METAL_LIGHT)
                    px(3, 5, RIFLE)
                elif profile:
                    for y in range(4, 7):
                        px(3 - side * 2, y, DIRT if y == 4 else DIRT_DARK)
                    px(3 - side * 2, 3, METAL_LIGHT)
                else:
                    px(4, 4, DIRT_DARK)
                    px(3, 5, DIRT_DARK)
                    px(2, 6, DIRT_DARK)
            elif weapon == 'smg':
                # Held across the chest.
                if profile:
                    for k in range(0, 3):
                        px(3 + side * k, 6, METAL if k < 2 else METAL_LIGHT)
                else:
                    px(2, 7, METAL)
                    px(3, 6, METAL)
                    px(4, 5, METAL_LIGHT)
            else:
                # Rifle or machine gun slung over the shoulder, away from the camera.
                rx = 3 - side if side else 5
                if profile:
                    rx = 3 - side
                top = 1 if weapon == 'rifle' else 2
                for y in range(top, 7):
                    px(rx + (1 if y < 3 and side == 0 else 0), y, body_c)
                    if weapon == 'mg' and 2 < y < 6:
                        px(rx + (1 if side == 0 else -side), y, METAL)
                    if weapon == 'at' and y > 2:
                        px(rx + (1 if side == 0 else -side), y, TUBE_LIGHT)

    # Head with helmet. Engineers have sand-coloured ones, to tell them apart.
    helmet, helmet_light = (DUST_DARK, DUST) if weapon == 'eng' else (HELMET, HELMET_LIGHT)
    for x in range(2, 5):
        px(x + hx, 0 + hy, helmet)
        px(x + hx, 1 + hy, helmet_light if x == 2 else helmet)
    px(1 + hx, 1 + hy, helmet)
    px(5 + hx, 1 + hy, helmet)
    for x in range(2, 5):
        px(x + hx, 2 + hy, SKIN)
        px(x + hx, 3 + hy, SKIN_DARK)
    if back:
        # Seen from behind: helmet and neck only.
        for x in range(2, 5):
            px(x + hx, 2 + hy, helmet)
    elif profile:
        # Face on the facing side, back of the head darker.
        px(3 - side + hx, 2 + hy, helmet)

    return img


def draw_digger(facing, frame):
    """A soldier digging with a shovel. frame 0: shovel raised, 1: bent over, shovel in the ground."""
    fx, fy = facing
    img = [[T] * SOLDIER_W for _ in range(SOLDIER_H)]

    def px(x, y, c):
        x += SHIFT_X
        if 0 <= x < SOLDIER_W and 0 <= y < SOLDIER_H:
            img[y][x] = c

    side = fx if fx != 0 else (1 if fy >= 0 else -1)   # the shovel is on this side
    back = fy < 0
    bent = frame == 1
    ox = side if bent else 0                           # upper body leans towards the shovel
    oy = 1 if bent else 0

    # Legs apart, firm stance.
    for x in (2, 4):
        for y in range(8, 11):
            px(x, y, TROUSERS)
        px(x, 11, BOOTS)

    # Torso in company colours.
    for y in range(4 + oy, 8):
        for x in range(2, 5):
            c = CC_MID
            if x == 2:
                c = CC_LIGHT
            if x == 4 or y == 7:
                c = CC_DARK
            px(x + (ox if y < 6 else 0), y, c)

    # Shovel and the hands holding it.
    if not bent:
        hx, hy = 3 + side * 2, 5
        px(hx, hy, SKIN_DARK)
        px(3 + side * 2, 4, RIFLE)
        px(3 + side * 3, 3, RIFLE)
        px(3 + side * 3, 2, METAL_LIGHT)
        px(3 + side * 4, 2, METAL)
        px(3 + side * 4, 1, METAL_LIGHT)
    else:
        px(3 + side * 2, 7, SKIN_DARK)
        px(3 + side * 3, 8, RIFLE)
        px(3 + side * 4, 9, RIFLE)
        px(3 + side * 4, 10, METAL)
        px(3 + side * 5, 11, METAL_LIGHT)
        px(3 + side * 5, 10, DIRT)
        px(3 + side * 6, 9, DIRT_DARK)

    # Head with helmet, leaning forward when bent.
    hx, hy = ox, oy
    for x in range(2, 5):
        px(x + hx, 0 + hy, HELMET)
        px(x + hx, 1 + hy, HELMET_LIGHT if x == 2 else HELMET)
    px(1 + hx, 1 + hy, HELMET)
    px(5 + hx, 1 + hy, HELMET)
    for x in range(2, 5):
        px(x + hx, 2 + hy, HELMET if back else SKIN)
        px(x + hx, 3 + hy, SKIN_DARK)
    return img


def draw_trench_pit():
    """A pit of the trench: dark earth with a lighter rim of thrown-up dirt."""
    rows = [
        '..ooooo..',
        '.oDDDDDo.',
        'oDDKKKDDo',
        '.dDDDDDd.',
        '..ddddd..',
    ]
    colours = {'o': DIRT, 'd': DIRT_DARK, 'D': DIRT_DARK, 'K': PIT}
    img = [[colours.get(ch, T) for ch in row] for row in rows]
    return img, -4, -2


def draw_trench_parapet():
    """Earth in front of a soldier in a trench, hiding his legs."""
    rows = [
        '.ooooo.',
        'oooDooo',
        '.ddddd.',
    ]
    colours = {'o': DIRT, 'd': DIRT_DARK, 'D': DIRT_DARK}
    img = [[colours.get(ch, T) for ch in row] for row in rows]
    return img, -3, -2


def draw_falling(facing):
    """Second dying frame: the soldier sinks to his knees."""
    fx, fy = facing
    img = [[T] * SOLDIER_W for _ in range(SOLDIER_H)]

    def px(x, y, c):
        x += SHIFT_X
        if 0 <= x < SOLDIER_W and 0 <= y < SOLDIER_H:
            img[y][x] = c

    side = fx
    back = -side
    # Knees on the ground, legs folded.
    for x in (2, 4):
        px(x, 10, TROUSERS)
        px(x, 11, TROUSERS)
    px(3 - side * 2, 11, BOOTS)
    # Torso leaning back.
    for y in range(6, 10):
        for x in range(2, 5):
            c = CC_MID if x != 4 else CC_DARK
            px(x + (back if y < 8 else 0), y, c)
    px(3 + back, 7, BLOOD)
    # Arms hanging.
    px(1 + back, 7, CC_DARK)
    px(5 + back, 8, SKIN_DARK)
    # Head thrown back.
    for x in range(2, 5):
        px(x + back * 2, 4, HELMET)
        px(x + back * 2, 5, SKIN if fy >= 0 else HELMET)
    return img


def draw_lying(facing):
    """Last dying frame: the body lies on the ground, head away from where he looked."""
    fx, fy = facing
    w, h = 15, 9
    img = [[T] * w for _ in range(h)]
    cx, cy = 7, 5

    def px(x, y, c):
        if 0 <= x < w and 0 <= y < h:
            img[y][x] = c

    # Screen direction from feet to head (falls backwards), flattened by the iso view.
    dx, dy = -fx, -fy
    if dx == 0:
        # Straight up or down the screen would look too short: lie diagonally instead.
        dx = -dy
    # Steps along the body: boots, trousers, torso, head.
    parts = [BOOTS, TROUSERS, TROUSERS, TROUSERS, CC_DARK, CC_MID, CC_LIGHT, SKIN, HELMET]
    n = len(parts)
    for i, c in enumerate(parts):
        t = i - n // 2
        x = cx + round(t * dx * (0.9 if dy == 0 else 0.7))
        y = cy + round(t * dy * 0.45)
        px(x, y, c)
        # Body is two pixels thick (seen from above).
        if c in (CC_DARK, CC_MID, CC_LIGHT, TROUSERS):
            px(x, y + 1, CC_DARK if c != TROUSERS else TROUSERS)
    return img, -cx, -cy


def draw_civilian(facing, frame, woman, pose='normal'):
    """Return a SOLDIER_W x SOLDIER_H list of rows with palette indices.

    frame: 0 standing, 1-4 walking, 5-8 running in panic (arms up).
    pose: 'normal', or 'hit' for the first dying frame.
    """
    fx, fy = facing
    img = [[T] * SOLDIER_W for _ in range(SOLDIER_H)]
    running = frame >= 5
    walk_frame = frame - 4 if running else frame

    def px(x, y, c):
        x += SHIFT_X
        if 0 <= x < SOLDIER_W and 0 <= y < SOLDIER_H:
            img[y][x] = c

    profile = (fy == 0)
    back = (fy < 0)
    side = fx

    stride = [0, 1, 0, -1, 0][walk_frame] * (2 if running else 1)
    lift = [0, 1, 0, 1, 0][walk_frame]
    leg_c = STOCKINGS if woman else CIV_TROUSERS
    leg_top = 9 if woman else 8

    # Legs.
    if profile:
        lx, rx = 3 - stride * side, 3 + stride * side
        for y in range(leg_top, 11):
            px(lx, y, leg_c)
            px(rx, y, leg_c)
        px(lx, 11, SHOES)
        px(rx, 11, SHOES)
    else:
        for i, x in enumerate((2, 4)):
            up = (lift + (1 if running else 0)) if (i == (walk_frame // 2) % 2) and walk_frame else 0
            for y in range(leg_top, 11 - up):
                px(x, y, leg_c)
            px(x, 11 - up, SHOES)

    hx = -side if pose == 'hit' else 0
    hy = 1 if pose == 'hit' and side == 0 else 0

    # Coat or dress in the colour of the clothes, lit from the top-left.
    rows = range(4, 9) if woman else range(4, 8)
    for y in rows:
        xs = range(1, 6) if (woman and y >= 7) else range(2, 5)
        for x in xs:
            c = CC_MID
            if x == min(xs):
                c = CC_LIGHT
            if x == max(xs) or y == max(rows):
                c = CC_DARK
            px(x + (hx if y < 7 else 0), y, c)
    if pose == 'hit':
        px(3 + hx, 5, BLOOD)

    # Arms: swinging when walking, raised when running in panic.
    if running and pose == 'normal':
        if profile:
            px(3 + side, 3, CC_DARK)
            px(3 + side, 2, SKIN_DARK)
            px(3, 4, CC_DARK)
        else:
            px(1, 3, CC_DARK)
            px(1, 2, SKIN_DARK)
            px(5, 3, CC_DARK)
            px(5, 2, SKIN_DARK)
    else:
        swing = stride if walk_frame else 0
        if profile:
            ax = 3 + swing * side + hx
            px(ax, 5, CC_DARK)
            px(ax, 6, SKIN_DARK)
        else:
            px(1 + hx, 4 + (1 if swing > 0 else 0), CC_DARK)
            px(1 + hx, 5 + (1 if swing > 0 else 0), SKIN_DARK)
            px(5 + hx, 4 + (1 if swing < 0 else 0), CC_DARK)
            px(5 + hx, 5 + (1 if swing < 0 else 0), SKIN_DARK)

    # Head: a hat for men, hair for women.
    for x in range(2, 5):
        px(x + hx, 2 + hy, SKIN)
        px(x + hx, 3 + hy, SKIN_DARK)
    if woman:
        for x in range(2, 5):
            px(x + hx, 0 + hy, HAIR)
            px(x + hx, 1 + hy, HAIR if x != 4 else HAIR_DARK)
        px(1 + hx, 2 + hy, HAIR_DARK)
        px(5 + hx, 2 + hy, HAIR_DARK)
        if back:
            for x in range(2, 5):
                px(x + hx, 2 + hy, HAIR)
                px(x + hx, 3 + hy, HAIR_DARK)
        elif profile:
            px(3 - side + hx, 2 + hy, HAIR)
            px(3 - side + hx, 3 + hy, HAIR_DARK)
    else:
        for x in range(2, 5):
            px(x + hx, 0 + hy, HAT)
        for x in range(1, 6):
            px(x + hx, 1 + hy, HAT_DARK)
        if back:
            for x in range(2, 5):
                px(x + hx, 2 + hy, HAIR_DARK)
        elif profile:
            px(3 - side + hx, 2 + hy, HAIR_DARK)
    return img


def draw_civilian_falling(facing, woman):
    """Second dying frame of a civilian: sinking to the knees."""
    fx, fy = facing
    img = [[T] * SOLDIER_W for _ in range(SOLDIER_H)]

    def px(x, y, c):
        x += SHIFT_X
        if 0 <= x < SOLDIER_W and 0 <= y < SOLDIER_H:
            img[y][x] = c

    side = fx
    back = -side
    leg_c = STOCKINGS if woman else CIV_TROUSERS
    for x in (2, 4):
        px(x, 10, leg_c)
        px(x, 11, leg_c)
    px(3 - side * 2, 11, SHOES)
    for y in range(6, 10 if not woman else 11):
        for x in range(2, 5):
            c = CC_MID if x != 4 else CC_DARK
            px(x + (back if y < 8 else 0), y, c)
    px(3 + back, 7, BLOOD)
    px(1 + back, 7, CC_DARK)
    px(5 + back, 8, SKIN_DARK)
    top = HAIR if woman else HAT
    for x in range(2, 5):
        px(x + back * 2, 4, top)
        px(x + back * 2, 5, SKIN if fy >= 0 else top)
    return img


def draw_civilian_lying(facing, woman):
    """Last dying frame of a civilian: lying on the ground."""
    fx, fy = facing
    w, h = 15, 9
    img = [[T] * w for _ in range(h)]
    cx, cy = 7, 5

    def px(x, y, c):
        if 0 <= x < w and 0 <= y < h:
            img[y][x] = c

    dx, dy = -fx, -fy
    if dx == 0:
        dx = -dy
    leg_c = STOCKINGS if woman else CIV_TROUSERS
    head = HAIR if woman else HAT
    parts = [SHOES, leg_c, leg_c, CC_DARK if woman else leg_c, CC_DARK, CC_MID, CC_LIGHT, SKIN, head]
    n = len(parts)
    for i, c in enumerate(parts):
        t = i - n // 2
        x = cx + round(t * dx * (0.9 if dy == 0 else 0.7))
        y = cy + round(t * dy * 0.45)
        px(x, y, c)
        if c in (CC_DARK, CC_MID, CC_LIGHT, leg_c):
            px(x, y + 1, CC_DARK if c != leg_c else leg_c)
    return img, -cx, -cy


def draw_blood_pool(variant):
    shapes = [
        ['.XXX.', 'XXOXX', '.XXX.'],
        ['..XXX..', '.XXOXXX', 'XXXXOX.', '.XXX...'],
        ['.XX..X', 'XXOXXX', '.XXXX.'],
    ]
    rows = shapes[variant]
    img = [[(BLOOD if ch == 'X' else BLOOD_DARK if ch == 'O' else T) for ch in row] for row in rows]
    return img, -(len(rows[0]) // 2), -(len(rows) // 2)


def draw_blood_spurt(frame):
    if frame == 0:
        rows = ['.X.', 'XOX', '.X.']
    else:
        rows = ['X...X', '..X..', '.X.X.', 'X...X']
    img = [[(BLOOD if ch == 'X' else BLOOD_DARK if ch == 'O' else T) for ch in row] for row in rows]
    return img, -(len(rows[0]) // 2), -7


def draw_dust(frame):
    shapes = [
        ['.X.', 'XOX'],
        ['.XX.', 'XOOX', '.XX.'],
        ['X..X', '.X..', 'X.X.'],
    ]
    rows = shapes[frame]
    img = [[(DUST if ch == 'X' else DUST_DARK if ch == 'O' else T) for ch in row] for row in rows]
    return img, -(len(rows[0]) // 2), -len(rows)


def draw_spark(frame):
    if frame == 0:
        rows = ['.Y.', 'YWY', '.Y.']
    else:
        rows = ['Y.Y', '...', 'Y.Y']
    colours = {'Y': FLASH_YELLOW, 'W': FLASH_WHITE}
    img = [[colours.get(ch, T) for ch in row] for row in rows]
    return img, -1, -7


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
    sprites = []  # (rows, xrel, yrel)
    for weapon in WEAPONS:
        for _, facing in DIRECTIONS:
            for frame in range(7):
                sprites.append((draw_soldier(facing, frame, weapon), -FEET_X, -FEET_Y))
    sprites.append(draw_ring())
    sprites.append(draw_flag())
    for _, facing in DIRECTIONS:
        sprites.append((draw_soldier(facing, 0, 'rifle', 'hit'), -FEET_X, -FEET_Y))
        sprites.append((draw_falling(facing), -FEET_X, -FEET_Y))
        sprites.append(draw_lying(facing))
    for variant in range(3):
        sprites.append(draw_blood_pool(variant))
    for frame in range(2):
        sprites.append(draw_blood_spurt(frame))
    for frame in range(3):
        sprites.append(draw_dust(frame))
    for frame in range(2):
        sprites.append(draw_spark(frame))
    sprites.append(draw_attack_marker())
    for _, facing in DIRECTIONS:
        for frame in range(2):
            sprites.append((draw_digger(facing, frame), -FEET_X, -FEET_Y))
    sprites.append(draw_trench_pit())
    sprites.append(draw_trench_parapet())
    assert len(sprites) == 335, len(sprites)
    for woman in (False, True):
        for _, facing in DIRECTIONS:
            for frame in range(9):
                sprites.append((draw_civilian(facing, frame, woman), -FEET_X, -FEET_Y))
    for woman in (False, True):
        for _, facing in DIRECTIONS:
            sprites.append((draw_civilian(facing, 0, woman, 'hit'), -FEET_X, -FEET_Y))
            sprites.append((draw_civilian_falling(facing, woman), -FEET_X, -FEET_Y))
            sprites.append(draw_civilian_lying(facing, woman))
    assert len(sprites) == 527, len(sprites)
    sprites += draw_vehicles()
    sprites.append(draw_vehicle_ring())
    sprites.append(draw_town_flag(nearest))
    sprites += draw_buildings()
    assert len(sprites) == 613, len(sprites)
    sprites += draw_icons(nearest)
    assert len(sprites) == 623, len(sprites)

    # Lay the sprites out in a sheet, one row per direction. The buildings need larger cells, below the others,
    # and the icons are below the buildings.
    cell_w, cell_h, pad = 50, 34, 1
    per_row = 7
    large = 4 * 3
    icons = 5 + 3 + 2
    small = len(sprites) - large - icons
    rows = (small + per_row - 1) // per_row
    large_w, large_h, large_per_row = 130, 92, 3
    sheet = Image.new('P', (large_per_row * large_w, rows * cell_h + large // large_per_row * large_h + (icons + per_row - 1) // per_row * cell_h), 0)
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
        if i < small:
            cx = (i % per_row) * cell_w + pad
            cy = (i // per_row) * cell_h + pad
            assert w < cell_w and h < cell_h, (i, w, h)
        elif i >= small + large:
            cx = ((i - small - large) % per_row) * cell_w + pad
            cy = rows * cell_h + large // large_per_row * large_h + (i - small - large) // per_row * cell_h + pad
            assert w < cell_w and h < cell_h, (i, w, h)
        else:
            cx = ((i - small) % large_per_row) * large_w + pad
            cy = rows * cell_h + ((i - small) // large_per_row) * large_h + pad
            assert w < large_w and h < large_h, (i, w, h)
        for y in range(h):
            for x in range(w):
                sheet.putpixel((cx + x, cy + y), rows_px[y][x])
        nfo_lines.append(f'    {i + 1} sprites/rts.png 8bpp {cx} {cy} {w} {h} {xrel} {yrel} normal')

    os.makedirs(os.path.join(HERE, 'sprites'), exist_ok=True)
    sheet.save(os.path.join(HERE, 'sprites', 'rts.png'))
    with open(os.path.join(HERE, 'rts.nfo'), 'w') as f:
        f.write('\n'.join(nfo_lines) + '\n')

    # Preview at 4x for humans.
    grass = (72, 112, 40)
    preview = Image.new('RGB', sheet.size, grass)
    rgb = sheet.convert('RGB')
    for y in range(sheet.height):
        for x in range(sheet.width):
            if sheet.getpixel((x, y)) != 0:
                preview.putpixel((x, y), rgb.getpixel((x, y)))
    preview = preview.resize((sheet.width * 4, sheet.height * 4), Image.NEAREST)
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
