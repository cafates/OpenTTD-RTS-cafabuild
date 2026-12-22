#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: placeholder pictures of the military buildings and of the town flag.

The buildings are small models made of boxes, like the vehicles in vehicles.py.
Used by make_placeholders.py.

Model coordinates are world pixels: x and y as on the map (x grows to the bottom left of the
screen, y to the bottom right), z = up. (0, 0, 0) is the northern corner of the building.
A tile is 16 x 16 world pixels. Only the sides towards larger x and larger y are visible.
"""

from vehicles import box, crop, render

DIRECTION_SW = 5                # with this direction the forward axis of a model is x, and its right axis is y
SIZE = (132, 100)               # canvas in pixels
ORIGIN = (66, 32)               # pixel of the northern corner


def gable(material, wall, x0, x1, y0, y1, z0, z1, over=0.8):
    """A gable roof with the ridge along y, and the triangle of wall below it."""
    xm = (x0 + x1) / 2
    drop = over * (z1 - z0) / (xm - x0)
    a, b, c, d = x0 - over, x1 + over, y0 - over, y1 + over
    faces = [
        (material, [(b, c, z0 - drop), (b, d, z0 - drop), (xm, d, z1), (xm, c, z1)]),
        (material, [(a, c, z0 - drop), (a, d, z0 - drop), (xm, d, z1), (xm, c, z1)]),
        (wall, [(x0, y1, z0), (x1, y1, z0), (xm, y1, z1)]),
    ]
    # The edge of the roof, one pixel thick.
    for p, q in (((b, d, z0 - drop), (xm, d, z1)), ((xm, d, z1), (a, d, z0 - drop))):
        faces.append((material, [p, q, (q[0], q[1], q[2] - 1.2), (p[0], p[1], p[2] - 1.2)]))
    return faces


def windows_x(x, ys, z0, z1, width=2.4, material='glass'):
    """Windows in a wall that looks towards larger x."""
    faces = []
    for y in ys:
        faces += [(material, [(x + 0.1, y, z0), (x + 0.1, y + width, z0), (x + 0.1, y + width, z1), (x + 0.1, y, z1)])]
    return faces


def windows_y(y, xs, z0, z1, width=2.4, material='glass'):
    """Windows in a wall that looks towards larger y."""
    faces = []
    for x in xs:
        faces += [(material, [(x, y + 0.1, z0), (x + width, y + 0.1, z0), (x + width, y + 0.1, z1), (x, y + 0.1, z1)])]
    return faces


def crates(x, y, material='crate'):
    """A few boxes piled up."""
    return (box(material, x, x + 3, y, y + 4, 0, 2.6) + box(material, x + 3.4, x + 6, y + 0.5, y + 3.5, 0, 2.2) +
            box(material, x + 0.4, x + 2.8, y + 0.8, y + 3.4, 2.6, 4.6))


def planks(x, y, length=8):
    """A pile of planks."""
    return (box('wood', x, x + 3, y, y + length, 0, 0.9) + box('wood', x + 0.4, x + 2.6, y + 0.5, y + length + 0.6, 0.9, 1.7) +
            box('wood', x + 0.8, x + 2.4, y + 0.2, y + length - 0.6, 1.7, 2.4))


def scaffold(x0, x1, y0, y1, z):
    """Poles and boards along the two visible walls."""
    faces = []
    n = max(1, round((y1 - y0) / 6))
    for i in range(n + 1):
        y = y0 + (y1 - y0) * i / n
        faces += box('wood', x1 + 1.4, x1 + 1.9, y - 0.25, y + 0.25, 0, z + 2)
    n = max(1, round((x1 - x0) / 6))
    for i in range(n + 1):
        x = x0 + (x1 - x0) * i / n
        faces += box('wood', x - 0.25, x + 0.25, y1 + 1.4, y1 + 1.9, 0, z + 2)
    faces += box('wood', x1 + 0.2, x1 + 1.9, y0, y1 + 1.9, z * 0.62, z * 0.62 + 0.5)
    faces += box('wood', x0, x1 + 1.9, y1 + 0.2, y1 + 1.9, z * 0.62, z * 0.62 + 0.5)
    return faces


def foundation(x0, x1, y0, y1):
    """A ditch around a slab of concrete."""
    return (box('earth', x0 - 1.4, x1 + 1.4, y0 - 1.4, y1 + 1.4, 0, 0.3) +
            box('concrete', x0, x1, y0, y1, 0.3, 1.2))


def shell(x0, x1, y0, y1, z, wall):
    """Unfinished walls, open at the top."""
    return (box(wall, x0, x0 + 1, y0, y1, 0, z) + box(wall, x0, x1, y0, y0 + 1, 0, z) +
            box(wall, x1 - 1, x1, y0, y1, 0, z * 0.8) + box(wall, x0, x1, y1 - 1, y1, 0, z * 0.8) +
            box('earth', x0 + 1, x1 - 1, y0 + 1, y1 - 1, 0, 0.4))


def sandbags(x0, x1, y0, y1, z=2.4):
    """A low wall of sandbags along the two visible sides."""
    faces = []
    step = 2.0
    y = y0
    while y < y1 - 0.8:
        faces += box('sand', x1 - 1.4, x1, y + 0.1, min(y + step, y1) - 0.1, 0, z, (0.3, 0, 0.2))
        y += step
    x = x0
    while x < x1 - 0.8:
        faces += box('sand', x + 0.1, min(x + step, x1) - 0.1, y1 - 1.4, y1, 0, z, (0.1, 0.1, 0.3))
        x += step
    return faces


def barracks():
    """Two long huts with a yard and a flag of the owner."""
    slab = box('earth', 1, 31, 1, 31, 0, 0.3)
    first, second = (3, 12, 3, 29), (18, 27, 3, 20)
    finished = list(slab)
    for x0, x1, y0, y1 in (first, second):
        finished += box('wall', x0, x1, y0, y1, 0, 8) + gable('paint', 'wall', x0, x1, y0, y1, 8, 13.5)
        finished += windows_x(x1, [y for y in range(y0 + 2, y1 - 3, 5) if y != y0 + 7], 3.2, 6)
        finished += windows_x(x1, [y0 + 7], 0.3, 6, 2.8, 'door')
        finished += windows_y(y1, (x0 + 1.4, x0 + 5.4), 3.2, 6, 2.2)
    finished += box('steel', 24, 24.6, 26, 26.6, 0, 18) + box('paint', 24.1, 24.5, 26.6, 32.4, 13.6, 17.6)
    finished += sandbags(16, 30, 23, 30.5)
    walls = slab + planks(20, 23)
    for x0, x1, y0, y1 in (first, second):
        walls += shell(x0, x1, y0, y1, 8, 'wall') + scaffold(x0, x1, y0, y1, 8)
    start = slab + foundation(*first) + foundation(*second) + planks(20, 23) + crates(14, 24)
    return start, walls, finished


def workshop():
    """A factory hall with large gates, a chimney and a yard for the finished vehicles."""
    slab = box('concrete', 1, 31, 1, 31, 0, 0.4)
    x0, x1, y0, y1 = 3, 21, 3, 29
    finished = slab + box('brick', x0, x1, y0, y1, 0, 12)
    # Saw-tooth roof: every tooth is a slope with glass on the side towards the viewer.
    for i in range(3):
        a, b = y0 + i * 26 / 3, y0 + (i + 1) * 26 / 3
        finished += [('paint', [(x0, a, 12), (x1, a, 12), (x1, b, 17), (x0, b, 17)]),
                     ('glass', [(x0, b, 12), (x1, b, 12), (x1, b, 17), (x0, b, 17)]),
                     ('brick', [(x1, a, 12), (x1, b, 12), (x1, b, 17)])]
    finished += windows_x(x1, (6, 18), 0.4, 8.5, 8, 'door')
    finished += windows_x(x1, (6, 18), 8.5, 9.6, 8, 'paint')
    finished += windows_y(y1, (5, 10, 15), 4, 8.5, 3)
    finished += box('brick', 4, 7, 4, 7, 12, 26, (0.3, 0.3, 0.3))
    finished += crates(24, 2) + box('steel', 25, 28, 26, 30, 0.4, 2.4) + box('track', 25.4, 27.6, 23, 25, 0.4, 1.8)
    walls = slab + shell(x0, x1, y0, y1, 12, 'brick') + scaffold(x0, x1, y0, y1, 12) + planks(25, 4)
    start = slab + foundation(x0, x1, y0, y1) + planks(25, 4) + crates(24, 20, 'brick')
    return start, walls, finished


def depot():
    """A tent in the owner's colours with a red cross, and crates of ammunition."""
    slab = box('earth', 0.6, 15.4, 0.6, 15.4, 0, 0.3)
    finished = slab + box('canvas', 2, 9, 2, 13, 0, 3.4) + gable('paint', 'canvas', 2, 9, 2, 13, 3.4, 8.6, 0.6)

    def on_roof(material, x0, x1, y0, y1, above):
        """A patch on the visible slope of the roof."""
        def z(x):
            return 8.6 - (x - 5.5) * 5.2 / 3.5 + above
        return [(material, [(x0, y0, z(x0)), (x0, y1, z(x0)), (x1, y1, z(x1)), (x1, y0, z(x1))])]

    finished += on_roof('white', 5.9, 8.9, 4.6, 10.4, 0.2)
    finished += on_roof('red', 6.1, 8.7, 6.8, 8.2, 0.4) + on_roof('red', 7.05, 7.75, 5.1, 9.9, 0.4)
    finished += windows_y(13, (4.2,), 0.3, 4.6, 2.6, 'door')
    finished += crates(10.6, 9.4) + crates(10.4, 2.4)
    walls = (slab + box('wood', 2, 2.5, 2, 2.5, 0, 4) + box('wood', 8.5, 9, 2, 2.5, 0, 4) + box('wood', 2, 2.5, 12.5, 13, 0, 4) +
             box('wood', 8.5, 9, 12.5, 13, 0, 4) + box('wood', 5.3, 5.8, 2, 2.5, 0, 8.4) + box('wood', 5.3, 5.8, 12.5, 13, 0, 8.4) +
             box('wood', 5.3, 5.8, 2, 13, 8, 8.5) + box('wood', 8.5, 9, 2, 13, 3.6, 4) + box('wood', 2, 2.5, 2, 13, 3.6, 4) +
             crates(10.6, 9.4))
    start = slab + planks(3, 3, 7) + crates(9.6, 8)
    return start, walls, finished


def pillbox():
    """A low bunker of concrete with slits, half covered with sandbags."""
    slab = box('earth', 0.6, 15.4, 0.6, 15.4, 0, 0.3)
    body = box('concrete', 2.4, 13.6, 2.4, 13.6, 0, 6.4, (1.0, 1.0, 1.0))
    finished = slab + body + box('concrete', 1.8, 14.2, 1.8, 14.2, 6.4, 8.0, (0.4, 0.4, 0.4))
    finished += box('grass', 3.6, 12.4, 3.6, 12.4, 8.0, 8.9, (0.8, 0.8, 0.8))
    finished += box('slit', 12.9, 13.3, 4.4, 11.6, 3.9, 5.3) + box('slit', 4.4, 11.6, 12.9, 13.3, 3.9, 5.3)
    finished += box('paint', 13.6, 14.3, 7, 9, 6.7, 7.9) + box('paint', 7, 9, 13.6, 14.3, 6.7, 7.9)
    finished += sandbags(1.4, 15.6, 1.4, 15.6, 2.2)
    walls = (slab + shell(2.4, 13.6, 2.4, 13.6, 5, 'concrete') + sandbags(8, 15.6, 8, 15.6, 1.8) +
             box('wood', 2.4, 13.6, 5, 5.6, 5, 5.5) + box('wood', 2.4, 13.6, 10, 10.6, 5, 5.5))
    start = slab + box('pit', 2.4, 13.6, 2.4, 13.6, 0.3, 0.4) + planks(3.5, 3.5, 6) + sandbags(9, 15, 9, 15, 1.6)
    return start, walls, finished


def draw_buildings(nearest):
    """All building sprites: 4 kinds x 3 stages (foundation, walls, finished)."""
    def ramp(*colours):
        return [nearest(c) for c in colours]

    ramps = {
        'paint': [199, 200, 201, 202, 203],             # company colours
        'wall': ramp((104, 92, 68), (128, 112, 84), (152, 136, 104), (176, 160, 124)),
        'brick': ramp((92, 48, 36), (112, 60, 44), (136, 76, 56), (156, 96, 72)),
        'concrete': ramp((88, 88, 88), (108, 108, 108), (132, 132, 132), (152, 152, 152)),
        'canvas': ramp((84, 88, 56), (100, 104, 68), (120, 124, 84)),
        'earth': ramp((100, 72, 40), (120, 88, 52), (132, 100, 60)),
        'pit': ramp((56, 40, 24)),
        'grass': ramp((48, 72, 28), (64, 92, 36), (76, 108, 44)),
        'sand': ramp((112, 92, 56), (144, 124, 80), (176, 156, 108)),
        'wood': ramp((92, 60, 28), (124, 84, 44), (156, 112, 64), (180, 136, 84)),
        'crate': ramp((56, 60, 32), (76, 80, 44), (96, 100, 60)),
        'steel': ramp((40, 40, 44), (68, 68, 72), (100, 100, 104), (132, 132, 132)),
        'track': ramp((20, 20, 20), (40, 38, 34), (60, 56, 48)),
        'glass': ramp((36, 48, 64), (56, 76, 100), (84, 108, 132)),
        'door': ramp((40, 32, 24), (56, 44, 32), (72, 56, 40)),
        'slit': ramp((16, 16, 16)),
        'white': ramp((228, 228, 228)),
        'red': ramp((200, 24, 24)),
    }
    sprites = []
    for model in (barracks, workshop, depot, pillbox):
        for faces in model():
            sprites.append(crop(render(faces, DIRECTION_SW, ramps, SIZE, ORIGIN), ORIGIN))
    return sprites


def draw_town_flag(nearest):
    """A tall pole with a waving flag. The flag is in the company colours."""
    w, h = 20, 32
    pole, light, base = nearest((64, 60, 56)), nearest((148, 144, 136)), nearest((120, 120, 120))
    img = [[0] * w for _ in range(h)]
    for y in range(1, h):
        img[y][1] = light
        img[y][2] = pole
    img[0][1] = img[0][2] = nearest((236, 200, 64))
    for x in range(0, 4):
        img[h - 1][x] = base
    wave = [0, 0, 1, 1, 1, 1, 0, 0, 0, -1, -1, -1, 0, 0, 1, 1]
    shade = [201, 202, 203, 203, 202, 201, 200, 200, 201, 202, 203, 203, 202, 201, 200, 200]
    for i in range(16):
        for y in range(10):
            edge = y == 9 or i == 15
            img[3 + y + wave[i]][3 + i] = 199 if edge else shade[i]
    return img, -1, -(h - 1)
