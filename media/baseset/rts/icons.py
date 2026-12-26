#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: icons that float above the squads and vehicles.

An icon is a plate in the company colour with a white picture of the weapon or vehicle
and a small tip that points at the unit. Used by make_placeholders.py.
"""

T = 0
PLATE_W, PLATE_H, TIP_H = 27, 17, 4

# In the order of RtsWeapon (infantry), then RtsUnitType (vehicles).
PICTURES = [
    # Rifle.
    [
        '..............X......',
        '..XXXXXXXXXXXXXXXXXXX',
        '.XXXXXXXXXXXXXX......',
        'XXXXX..X.............',
        'XXX...XX.............',
        'XX...................',
    ],
    # Submachine gun, with its long magazine.
    [
        'XX.............X.',
        '.XX.XXXXXXXXXXXXX',
        '..XXXXXXXXXXXX...',
        '....XX...XX......',
        '...XX....XX......',
        '...XX....XX......',
        '.........XX......',
        '.........XX......',
    ],
    # Machine gun on a bipod, with a drum on top.
    [
        '.......XXXX..........',
        '.......XXXX..........',
        'XX..XXXXXXXXXXX......',
        'XXXXXXXXXXXXXXXXXXXXX',
        'XXXXXXXXXXXXXXX......',
        'XX...XX......XX......',
        '....XX......X..X.....',
        '...........X....X....',
        '..........X......X...',
    ],
    # Rocket launcher.
    [
        '..............XX.....',
        '..............XXXX...',
        'XXXXXXXXXXXX.XXXXXXX.',
        'XXXXXXXXXXXX.XXXXXXXX',
        'XXXXXXXXXXXX.XXXXXXX.',
        '....XX..XX....XXXX...',
        '...XX...XX....XX.....',
        '...XX................',
    ],
    # Engineers: a spanner.
    [
        '..XXX..........XX.',
        '.XXX..........XX..',
        'XXX...........XX.X',
        'XXX..X........XXXX',
        'XXXXXXXXXXXXXXXXX.',
        '.XXXXXXXXXXXXXXX..',
        '..XX.........X....',
    ],
    # Tank.
    [
        '......XXXXXX.........',
        '.....XXXXXXXXXXXXXXXX',
        '.....XXXXXXXX........',
        '..XXXXXXXXXXXXXXX....',
        '.XXXXXXXXXXXXXXXXXX..',
        '.....................',
        '.XXXXXXXXXXXXXXXXXX..',
        'XX.XX.XX.XX.XX.XX.XX.',
        '.XXXXXXXXXXXXXXXXXX..',
    ],
    # Armoured car: two big wheels and a small turret with a machine gun.
    [
        '......XXXXX..........',
        '......XXXXXXXXXXXX...',
        '......XXXXX..........',
        '...XXXXXXXXXXXXX.....',
        '.XXXXXXXXXXXXXXXXXXX.',
        'XXXXXXXXXXXXXXXXXXXXX',
        'XXX....XXXXXXX....XXX',
        '....XX.........XX....',
        '...XXXX.......XXXX...',
        '...XXXX.......XXXX...',
        '....XX.........XX....',
    ],
    # Armoured personnel carrier: a box for the squad, a wheel in front and tracks behind.
    [
        '..X..X..X............',
        '.XXXXXXXXXX..........',
        '.XXXXXXXXXXXXXX......',
        'XXXXXXXXXXXXXXXXXXXX.',
        'XXXXXXXXXXXXXXXXXXXXX',
        'XXXXXXXXXXXXXX....XXX',
        '...............XX....',
        '.XXXXXXXXXXX..XXXX...',
        'XX.XX.XX.XXXX.XXXX...',
        '.XXXXXXXXXXX...XX....',
    ],
    # Towed gun: a big wheel, the barrel up, the trail on the ground.
    [
        '...................XX',
        '................XXXXX',
        '......XX.....XXXXXX..',
        '......XX..XXXXXX.....',
        '......XXXXXXX........',
        '....XXXXXXXX.........',
        '...XXX....XXX........',
        '.XXXX......XX........',
        'XX.XX..XX..XX........',
        'X..XXX....XXX........',
        '.....XXXXXX..........',
    ],
    # Self-propelled gun: the same barrel on tracks.
    [
        '...................XX',
        '................XXXXX',
        '..XXXXXX.....XXXXXX..',
        '..XXXXXXXXXXXXXX.....',
        '..XXXXXXXXXXX........',
        '..XXXXXXXXXXXXXXXX...',
        '.....................',
        '.XXXXXXXXXXXXXXXXXX..',
        'XX.XX.XX.XX.XX.XX.XX.',
        '.XXXXXXXXXXXXXXXXXX..',
    ],
    # Armoured train: a gun car and the locomotive.
    [
        '.....XX..............',
        '...XXX...............',
        '..XXXXX.....XX....XX.',
        '..XXXXX.....XX....XX.',
        'XXXXXXXXX.XXXXXXXXXXX',
        'XXXXXXXXX.XXXXXXXXXXX',
        'XXXXXXXXX.XXXXXXXXXXX',
        'XXXXXXXXXXXXXXXXXXXXX',
        '..XX.XX....XX.XX.XX..',
        '..XX.XX....XX.XX.XX..',
    ],
]


# What a squad rides on, drawn on a second plate right of the icon: train, road vehicle.
RIDE_PICTURES = [
    # Steam engine.
    [
        '.XXXXXX....XX....XX..',
        '..X..X.....XX....XX..',
        '..X..XXXXXXXXXXXXXXX.',
        '..X..XXXXXXXXXXXXXXXX',
        '..XXXXXXXXXXXXXXXXXXX',
        '..XXXXXXXXXXXXXXXXXX.',
        '...XX...XX..XX..XX...',
        '..XXXX.XXXXXXXXXXXX..',
        '...XX...XX..XX..XX...',
    ],
    # Bus.
    [
        '.XXXXXXXXXXXXXXXXXX..',
        'XXXXXXXXXXXXXXXXXXXX.',
        'XX..XX..XX..XX..XX.X.',
        'XX..XX..XX..XX..XX.X.',
        'XXXXXXXXXXXXXXXXXXXXX',
        'XXXXXXXXXXXXXXXXXXXXX',
        'XXXXXXXXXXXXXXXXXXXXX',
        '...XXX........XXX....',
        '...XXX........XXX....',
    ],
]


def draw_icon(picture, white, black, plate_top, plate, plate_bottom, ride=False):
    """One icon. Its anchor is the end of the tip; the second plate of a ride has the same anchor, but no tip."""
    w, h = PLATE_W, PLATE_H + TIP_H
    img = [[T] * w for _ in range(h)]
    middle = w // 2

    # The plate with clipped corners.
    for y in range(PLATE_H):
        for x in range(w):
            edge_x, edge_y = min(x, w - 1 - x), min(y, PLATE_H - 1 - y)
            if edge_x + edge_y < 1:
                continue
            if edge_x == 0 or edge_y == 0 or edge_x + edge_y == 2 and edge_x == 1:
                img[y][x] = black
            else:
                img[y][x] = plate_top if y == 1 else plate_bottom if y == PLATE_H - 2 else plate

    # The tip, open towards the plate.
    for i in range(0 if ride else TIP_H):
        half = TIP_H - 1 - i
        for x in range(middle - half, middle + half + 1):
            img[PLATE_H + i][x] = black if abs(x - middle) == half else plate_bottom
    if not ride:
        for x in range(middle - TIP_H + 2, middle + TIP_H - 1):
            img[PLATE_H - 1][x] = plate_bottom

    # The picture with a dark outline, so it can be read on every company colour.
    pw, ph = max(len(row) for row in picture), len(picture)
    left, top = (w - pw + 1) // 2, (PLATE_H - ph + 1) // 2
    pixels = {(left + x, top + y) for y, row in enumerate(picture) for x, ch in enumerate(row) if ch == 'X'}
    for x, y in pixels:
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            assert 0 < x + dx < w - 1 and 0 < y + dy < PLATE_H - 1, (x, y)
            img[y + dy][x + dx] = black
    for x, y in pixels:
        img[y][x] = white
    if ride:
        return img[:PLATE_H], w - 1 - middle, -(h - 1)
    return img, -middle, -(h - 1)


def draw_icons(nearest):
    """All icons as (rows, xrel, yrel)."""
    colours = nearest((252, 252, 252)), nearest((16, 16, 16)), 203, 201, 200
    return [draw_icon(p, *colours) for p in PICTURES] + [draw_icon(p, *colours, ride=True) for p in RIDE_PICTURES]
