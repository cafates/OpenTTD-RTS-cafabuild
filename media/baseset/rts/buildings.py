#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: pictures of the military buildings and of the town flag.

The buildings are small models (see model.py), in the style of the industries of the game.
Used by make_placeholders.py.

Model coordinates are world pixels: x and y as on the map (x grows to the bottom left of the
screen, y to the bottom right), z = up. (0, 0, 0) is the northern corner of the building.
A tile is 16 x 16 world pixels. Only the sides towards larger x and larger y are visible,
and the sides towards larger y are in the sun.
"""

from model import box, crop, cylinder, loft, render

DIRECTION_SW = 5                # with this direction the forward axis of a model is x, and its right axis is y
SIZE = (132, 104)               # canvas in pixels
ORIGIN = (66, 36)               # pixel of the northern corner


def ground(material, x0, x1, y0, y1, z=0.0):
    return [(material, [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)])]


def gable(roof, wall, x0, x1, y0, y1, z0, z1, over=0.8):
    """A gable roof with the ridge along y, and the triangle of wall below it."""
    xm = (x0 + x1) / 2
    drop = over * (z1 - z0) / (xm - x0)
    a, b, c, d = x0 - over, x1 + over, y0 - over, y1 + over
    faces = [
        (roof, [(b, c, z0 - drop), (b, d, z0 - drop), (xm, d, z1), (xm, c, z1)]),
        (roof, [(a, c, z0 - drop), (a, d, z0 - drop), (xm, d, z1), (xm, c, z1)]),
        (wall, [(x0, y1, z0), (x1, y1, z0), (xm, y1, z1)]),
    ]
    # The edge of the roof, one pixel thick.
    for p, q in (((b, d, z0 - drop), (xm, d, z1)), ((xm, d, z1), (a, d, z0 - drop))):
        faces.append((roof, [p, q, (q[0], q[1], q[2] - 1.2), (p[0], p[1], p[2] - 1.2)]))
    return faces


def panel_x(material, x, y0, y1, z0, z1, out=0.1):
    """A flat thing on a wall that looks towards larger x."""
    return [(material, [(x + out, y0, z0), (x + out, y1, z0), (x + out, y1, z1), (x + out, y0, z1)])]


def panel_y(material, y, x0, x1, z0, z1, out=0.1):
    """A flat thing on a wall that looks towards larger y."""
    return [(material, [(x0, y + out, z0), (x1, y + out, z0), (x1, y + out, z1), (x0, y + out, z1)])]


def windows_x(x, ys, z0, z1, width=1.6):
    faces = []
    for y in ys:
        faces += panel_x('trim', x, y - 0.1, y + width + 0.1, z0 - 0.9, z0) + panel_x('glass', x, y, y + width, z0, z1)
    return faces


def windows_y(y, xs, z0, z1, width=1.6):
    faces = []
    for x in xs:
        faces += panel_y('trim', y, x - 0.1, x + width + 0.1, z0 - 0.9, z0) + panel_y('glass', y, x, x + width, z0, z1)
    return faces


def crates(x, y):
    """A few boxes piled up."""
    return (box('crate', x, x + 2.6, y, y + 3.4, 0, 2.4) + box('box', x + 3.1, x + 5.4, y + 0.4, y + 3.0, 0, 2.0) +
            box('crate', x + 0.4, x + 2.2, y + 0.6, y + 2.8, 2.4, 4.2))


def barrels(x, y, n=3):
    faces = []
    for i in range(n):
        faces += cylinder('cloth_cc' if i % 2 else 'steel', 'z', (x + (i % 2) * 1.7, y + i * 1.3), 0.8, 0, 2.4, 8)
    return faces


def planks(x, y, length=8):
    """A pile of planks."""
    return (box('beam', x, x + 3, y, y + length, 0, 0.9) + box('beam', x + 0.4, x + 2.6, y + 0.5, y + length + 0.6, 0.9, 1.7) +
            box('beam', x + 0.8, x + 2.4, y + 0.2, y + length - 0.6, 1.7, 2.4))


def rubble(x, y, material):
    """A heap of bricks or earth."""
    return (box(material, x - 2.2, x + 2.2, y - 2.6, y + 2.6, 0, 2.2, (1.4, 1.4, 1.7)) +
            box(material, x + 1.2, x + 3.0, y - 1, y + 1.6, 0, 1.2, (0.6, 0.6, 0.8)))


def fence(x0, x1, y0, y1, sides, gate=None):
    """
    Posts with two wires around a yard. sides: 'n' = along y at x0, 's' = along y at x1,
    'w' = along x at y0, 'e' = along x at y1. gate: (y from, y to), a gap in the side 's'.
    """
    faces = []

    def run(along_y, fixed, a, b):
        n = max(1, round((b - a) / 3.2))
        for i in range(n + 1):
            u = a + (b - a) * i / n
            faces.extend(box('beam', *((fixed - 0.3, fixed + 0.3, u - 0.3, u + 0.3) if along_y else (u - 0.3, u + 0.3, fixed - 0.3, fixed + 0.3)), 0, 3.0))
        for z in (1.0, 2.3):
            faces.extend(panel_x('beam', fixed, a, b, z, z + 0.6) if along_y else panel_y('beam', fixed, a, b, z, z + 0.6))

    if 'n' in sides:
        run(True, x0, y0, y1)
    if 'w' in sides:
        run(False, y0, x0, x1)
    if 'e' in sides:
        run(False, y1, x0, x1)
    if 's' in sides:
        if gate is None:
            run(True, x1, y0, y1)
        else:
            run(True, x1, y0, gate[0])
            run(True, x1, gate[1], y1)
    return faces


def scaffold(x0, x1, y0, y1, z):
    """Poles and boards along the two visible walls."""
    faces = []
    n = max(1, round((y1 - y0) / 5))
    for i in range(n + 1):
        y = y0 + (y1 - y0) * i / n
        faces += box('beam', x1 + 1.4, x1 + 2.0, y - 0.3, y + 0.3, 0, z + 2)
    n = max(1, round((x1 - x0) / 5))
    for i in range(n + 1):
        x = x0 + (x1 - x0) * i / n
        faces += box('beam', x - 0.3, x + 0.3, y1 + 1.4, y1 + 2.0, 0, z + 2)
    faces += box('beam', x1 + 0.2, x1 + 2.0, y0, y1 + 2.0, z * 0.62, z * 0.62 + 0.7)
    faces += box('beam', x0, x1 + 2.0, y1 + 0.2, y1 + 2.0, z * 0.62, z * 0.62 + 0.7)
    return faces


def foundation(x0, x1, y0, y1, wall):
    """A pit with a slab of concrete and the first courses of the walls."""
    return (ground('pit', x0 - 1.4, x1 + 1.4, y0 - 1.4, y1 + 1.4, 0.1) + box('concrete', x0, x1, y0, y1, 0.1, 0.6) +
            ragged(x0, x1, y0, y1, (1.5, 3, 1, 2.4, 1.6, 2.8), wall))


def ragged(x0, x1, y0, y1, heights, wall, thick=0.9):
    """Unfinished walls: every part of a wall ends at another height."""
    faces = []
    n = len(heights)
    for k in range(n):
        a, b = y0 + (y1 - y0) * k / n, y0 + (y1 - y0) * (k + 1) / n
        faces += box(wall, x0, x0 + thick, a, b, 0, heights[k]) + box(wall, x1 - thick, x1, a, b, 0, heights[(k + 2) % n])
        a, b = x0 + (x1 - x0) * k / n, x0 + (x1 - x0) * (k + 1) / n
        faces += box(wall, a, b, y0, y0 + thick, 0, heights[(k + 1) % n]) + box(wall, a, b, y1 - thick, y1, 0, heights[(k + 3) % n])
    return faces


def shell(x0, x1, y0, y1, z, wall, window=(2.6, 5.6)):
    """Walls without a roof, with the holes of the windows."""
    h = [z, z - 1.5, z, z - 0.5, z - 2.5, z - 1]
    faces = ground('gravel', x0, x1, y0, y1, 0.2) + ragged(x0, x1, y0, y1, h, wall)
    y = y0 + 2
    while y < y1 - 2.5:
        faces += panel_x('dark', x1, y, y + 1.8, *window)
        y += 4.2
    x = x0 + 1.6
    while x < x1 - 2:
        faces += panel_y('dark', y1, x, x + 1.8, *window)
        x += 4.2
    return faces


def sandbags(x0, x1, y0, y1, z=2.6, sides='se'):
    """A low wall of sandbags along the two visible sides: two layers, shifted by half a bag."""
    faces = []
    step = 2.0
    for layer in range(2):
        a, b = z * layer / 2, z * (layer + 1) / 2
        shift = step / 2 * layer
        inset = 0.25 * layer
        y = y0 + shift
        while 's' in sides and y < y1 - 0.8:
            faces += box('sand', x1 - 1.5 + inset, x1 - inset, y + 0.12, min(y + step, y1) - 0.12, a, b, (0.3, 0.1, 0.25))
            y += step
        x = x0 + shift
        while 'e' in sides and x < x1 - 0.8:
            faces += box('sand', x + 0.12, min(x + step, x1) - 0.12, y1 - 1.5 + inset, y1 - inset, a, b, (0.25, 0.25, 0.2))
            x += step
    return faces


def chimney(x, y, z0, z1, size=1.0):
    return box('brick', x - size, x + size, y - size, y + size, z0, z1) + box('dark', x - size * 0.5, x + size * 0.5, y - size * 0.5, y + size * 0.5, z1, z1 + 0.1)


def flag(x, y, z0, z1, length):
    """A flag in the colour of the owner that waves towards larger y."""
    faces = []
    bend = [(0, 0), (0.35, -0.5), (0.7, 0.3), (1, 0)]
    for (a, da), (b, db) in zip(bend, bend[1:]):
        ya, yb = y + a * length, y + b * length
        faces.append(('flag', [(x, ya, z0 + da), (x, yb, z0 + db), (x, yb, z1 + db), (x, ya, z1 + da)]))
    return faces


def barracks():
    """Two long huts with roofs in the colour of the owner, a drill yard, a fence and a flag."""
    lot = ground('earth', 0, 32, 0, 32) + ground('gravel', 13.2, 17, 2, 30, 0.05) + ground('gravel', 17, 31, 21.5, 30, 0.05)
    first, second = (3, 12, 2.5, 29), (18, 27, 2.5, 20)
    finished = lot + fence(0.7, 31.3, 0.7, 31.3, 'nw')
    for x0, x1, y0, y1 in (first, second):
        finished += box('concrete', x0 - 0.3, x1 + 0.3, y0 - 0.3, y1 + 0.3, 0, 1.0)
        finished += box('plaster', x0, x1, y0, y1, 1.0, 8.4) + gable('roof', 'plaster', x0, x1, y0, y1, 8.4, 13.4, 0.6)
        door = y0 + 8
        finished += windows_x(x1, [y for y in (y0 + 1.4, y0 + 4.6, y0 + 11.6, y0 + 14.8, y0 + 18, y0 + 21.2, y0 + 24.4) if y < y1 - 1.6], 3.8, 6.4)
        finished += panel_x('trim', x1, door - 0.4, door + 2.2, 1, 6.3, 0.05) + panel_x('door', x1, door, door + 1.8, 1, 5.8, 0.15)
        finished += box('concrete', x1 + 0.3, x1 + 1.3, door - 0.3, door + 2.1, 0, 0.8)
        finished += windows_y(y1, (x0 + 1.2, x0 + 6.2), 3.6, 6)
        finished += panel_y('trim', y1, x0 + 3.4, x0 + 5.6, 1, 6.6, 0.05) + panel_y('door', y1, x0 + 3.7, x0 + 5.3, 1, 6.1, 0.15)
        finished += chimney((x0 + x1) / 2 - 1.8, y0 + 5, 11, 16)
    # The flag of the owner, sandbags at the gate, boxes.
    finished += box('trim', 27.8, 28.2, 22.8, 23.2, 0, 19.5) + box('concrete', 27.2, 28.8, 22.2, 23.8, 0, 1)
    finished += flag(28, 23.2, 13.8, 19, 5.2)
    finished += fence(0.7, 31.3, 0.7, 31.3, 'e') + fence(0.7, 31.3, 0.7, 31.3, 's', (21, 27))
    finished += sandbags(24, 31, 18, 21, 2.6, 's') + sandbags(24, 31, 27, 30.4, 2.6, 'se') + barrels(14, 3)
    walls = lot + planks(20, 23) + rubble(25.5, 26.5, 'sand')
    for x0, x1, y0, y1 in (first, second):
        walls += shell(x0, x1, y0, y1, 7.6, 'plaster') + scaffold(x0, x1, y0, y1, 7.6)
    start = lot + foundation(*first, 'plaster') + foundation(*second, 'plaster') + planks(20, 23) + rubble(25.5, 26.5, 'earth') + crates(13.8, 24)
    return start, walls, finished


def workshop():
    """A factory hall with a saw-tooth roof, large gates, a chimney and a yard for the finished vehicles."""
    lot = ground('yard', 0, 32, 0, 32)
    x0, x1, y0, y1 = 2.5, 21, 2.5, 29
    top = 11.5
    finished = lot + box('concrete', x0 - 0.2, x1 + 0.2, y0 - 0.2, y1 + 0.2, 0, 1) + box('brick', x0, x1, y0, y1, 1, top, top='slate')
    # Every tooth of the roof is a slope, with a row of windows on the side towards the sun.
    teeth = 4
    for i in range(teeth):
        a, b = y0 + i * (y1 - y0) / teeth, y0 + (i + 1) * (y1 - y0) / teeth
        ridge = b - 1.6
        finished += [('slate', [(x0, a, top), (x1, a, top), (x1, ridge, top + 4.6), (x0, ridge, top + 4.6)]),
                     ('glass', [(x0, b, top), (x1, b, top), (x1, ridge, top + 4.6), (x0, ridge, top + 4.6)]),
                     ('brick', [(x1, a, top), (x1, b, top), (x1, ridge, top + 4.6)])]
        for k in range(8):                          # bars between the panes, and the frame
            x = x0 + (x1 - x0) * k / 7
            w = 0.25
            finished += [('trim', [(x - w, b + 0.08, top), (x + w, b + 0.08, top), (x + w, ridge + 0.08, top + 4.6), (x - w, ridge + 0.08, top + 4.6)])]
        finished += box('trim', x0, x1, ridge - 0.3, ridge + 0.3, top + 4.2, top + 4.9)
    # A band in the colour of the owner around the hall.
    finished += panel_x('cloth_cc', x1, y0, y1, top - 2.4, top, 0.2) + panel_y('cloth_cc', y1, x0, x1, top - 2.4, top, 0.2)
    # Pillars, gates and windows.
    for y in (y0 + 0.5, y0 + 9.2, y0 + 17.8, y1 - 0.5):
        finished += box('brick', x1, x1 + 0.6, y - 0.5, y + 0.5, 0, top - 2.4)
    for y in (y0 + 1.6, y0 + 10.3):
        finished += panel_x('trim', x1, y, y + 6.8, 0, 8.2, 0.1) + panel_x('gate', x1, y + 0.5, y + 6.3, 0, 7.6, 0.2)
    finished += windows_x(x1, (y0 + 19.2, y0 + 21.6, y0 + 24), 4.6, 8, 1.5)
    finished += windows_y(y1, [x0 + 1.4 + 2.5 * k for k in range(7)], 5, 8.6, 1.5) + windows_y(y1, [x0 + 1.4 + 2.5 * k for k in range(2, 7)], 1.6, 3.4, 1.5)
    finished += panel_y('door', y1, x0 + 1.4, x0 + 3.6, 0.4, 4)
    # The chimney with the bands of the owner.
    finished += cylinder('brick', 'z', (6.5, 5.5), 1.6, 10, 21, 12) + cylinder('cloth_cc', 'z', (6.5, 5.5), 1.65, 21, 23, 12)
    finished += cylinder('brick', 'z', (6.5, 5.5), 1.55, 23, 25, 12) + cylinder('cloth_cc', 'z', (6.5, 5.5), 1.6, 25, 27, 12) + cylinder('brick', 'z', (6.5, 5.5), 1.5, 27, 28.5, 12) + cylinder('dark', 'z', (6.5, 5.5), 0.8, 28.5, 28.6, 10)
    # The yard: a tank body without a turret, tracks, barrels, crates.
    finished += (box('track', 25, 30.2, 20.2, 21.4, 0, 1.8) + box('track', 25, 30.2, 24, 25.2, 0, 1.8) + box('dull', 24.9, 30.3, 20.6, 24.8, 1.2, 3.0, (1.2, 0.4, 0.5)) +
                 cylinder('dark', 'z', (27.4, 22.7), 1.2, 3.0, 3.1, 10))
    finished += crates(25, 2) + barrels(24, 8, 4) + fence(0.4, 31.5, 0.4, 31.5, 'nw')
    walls = lot + shell(x0, x1, y0, y1, top, 'brick', (4, 8)) + scaffold(x0, x1, y0, y1, top) + planks(26, 4) + rubble(27.5, 24, 'brick')
    start = lot + foundation(x0, x1, y0, y1, 'brick') + planks(26, 4) + rubble(27.5, 24, 'brick') + crates(24.6, 15)
    return start, walls, finished


def depot():
    """A large tent with a red cross, stripes in the colour of the owner, and crates of ammunition."""
    lot = ground('earth', 0, 16, 0, 16) + ground('gravel', 9.5, 16, 1, 15, 0.05)
    x0, x1, y0, y1, low, high = 1.8, 9.2, 1.8, 13.2, 3.4, 9.0
    xm = (x0 + x1) / 2
    finished = lot + box('canvas', x0, x1, y0, y1, 0, low) + gable('canvas', 'canvas', x0, x1, y0, y1, low, high, 0.6)

    def on_roof(material, xa, xb, ya, yb, above):
        """A patch on the visible slope of the roof."""
        def z(x):
            return high - (x - xm) * (high - low) / (x1 - xm) + above
        return [(material, [(xa, ya, z(xa)), (xa, yb, z(xa)), (xb, yb, z(xb)), (xb, ya, z(xb))])]

    finished += on_roof('cloth_cc', xm, x1 + 0.6, y0 - 0.6, y0 + 2.0, 0.15) + on_roof('cloth_cc', xm, x1 + 0.6, y1 - 2.0, y1 + 0.6, 0.15)
    finished += on_roof('white', xm + 0.2, x1 - 0.1, 4.6, 10.4, 0.15)
    finished += on_roof('red', xm + 0.55, x1 - 0.45, 6.75, 8.25, 0.3) + on_roof('red', xm + 1.4, xm + 2.3, 5.25, 9.75, 0.3)
    finished += [('dark', [(xm - 1.5, y1 + 0.1, 0), (xm + 1.5, y1 + 0.1, 0), (xm + 0.3, y1 + 0.1, 5.4), (xm - 0.3, y1 + 0.1, 5.4)])]
    for y in (y0, (y0 + y1) / 2, y1):               # guy ropes with pegs
        finished += [('trim', [(x1 + 0.6, y - 0.15, low - 0.4), (x1 + 0.6, y + 0.15, low - 0.4), (x1 + 2.2, y + 0.15, 0), (x1 + 2.2, y - 0.15, 0)])]
    finished += crates(11.4, 9.6) + crates(11.0, 2.0) + barrels(12.6, 6.4, 2) + sandbags(9.6, 15.6, 13.6, 15.6, 2.6, 'e')
    walls = (lot + box('beam', x0, x0 + 0.6, y0, y0 + 0.6, 0, low) + box('beam', x1 - 0.6, x1, y0, y0 + 0.6, 0, low) + box('beam', x0, x0 + 0.6, y1 - 0.6, y1, 0, low) +
             box('beam', x1 - 0.6, x1, y1 - 0.6, y1, 0, low) + box('beam', xm - 0.3, xm + 0.3, y0, y0 + 0.6, 0, high) + box('beam', xm - 0.3, xm + 0.3, y1 - 0.6, y1, 0, high) +
             box('beam', xm - 0.3, xm + 0.3, y0, y1, high - 0.6, high) + box('beam', x1 - 0.6, x1, y0, y1, low - 0.6, low) + box('beam', x0, x0 + 0.6, y0, y1, low - 0.6, low) +
             [('canvas', [(x1, y0, low), (xm, y0, high), (xm, y0 + 5, high), (x1, y0 + 5, low)])] + crates(11.4, 9.6))
    start = lot + planks(3, 3, 7) + crates(10.4, 8) + box('canvas', 3, 7, 11.6, 13.6, 0, 1.4, (0.5, 0.5, 0.4))
    return start, walls, finished


def pillbox():
    """A low bunker of concrete with slits, turf on the roof and a bank of earth and sandbags around it."""
    lot = ground('earth', 0, 16, 0, 16)
    # The same outline for the walls and the roof: a square with cut corners.
    def outline(a, b, cut):
        return [(a + cut, a), (b - cut, a), (b, a + cut), (b, b - cut), (b - cut, b), (a + cut, b), (a, b - cut), (a, a + cut)]

    def centred(half, cut):
        return [(x - 7.6, y - 7.6) for x, y in outline(7.6 - half, 7.6 + half, cut)]

    def at(faces):
        return [(m, [(x + 7.6, y + 7.6, z) for x, y, z in face]) for m, face in faces]

    body = at(loft('concrete', centred(5.6, 2.2), 0, 6.2, 0.95))
    finished = lot + body + at(loft('concrete', centred(6.3, 2.4), 6.2, 7.8, 0.97)) + at(loft('turf', centred(5.0, 2.0), 7.8, 8.9, 0.75))
    # Slits: a dark gap with a lit sill below it, also in the cut corner.
    for a, b in (((13.0, 4.6), (13.0, 10.6)), ((10.6, 13.0), (4.6, 13.0)), ((12.9, 11.2), (11.2, 12.9))):
        finished += [('dark', [(a[0] + 0.15, a[1] + 0.15, 3.9), (b[0] + 0.15, b[1] + 0.15, 3.9), (b[0] + 0.05, b[1] + 0.05, 5.4), (a[0] + 0.05, a[1] + 0.05, 5.4)]),
                     ('trim', [(a[0] + 0.25, a[1] + 0.25, 3.1), (b[0] + 0.25, b[1] + 0.25, 3.1), (b[0] + 0.2, b[1] + 0.2, 3.9), (a[0] + 0.2, a[1] + 0.2, 3.9)])]
    # The colour of the owner: a band on the edge of the roof, and a pennant.
    finished += panel_x('cloth_cc', 13.85, 5.2, 10.0, 6.4, 7.8, 0.1) + panel_y('cloth_cc', 13.85, 5.2, 10.0, 6.4, 7.8, 0.1)
    finished += box('trim', 3.4, 3.9, 3.4, 3.9, 7.8, 15) + [('flag', [(3.6, 3.9, 11.6), (3.6, 7.6, 13.2), (3.6, 3.9, 14.8)])]
    finished += sandbags(3, 15.7, 3, 15.7, 2.8)
    walls = (lot + ground('pit', 1.4, 14, 1.4, 14, 0.05) + at(loft('concrete', centred(5.6, 2.2), 0, 4.2, 1.0, top='dark')) +
             box('beam', 2, 13.2, 5, 5.6, 4.2, 4.9) + box('beam', 2, 13.2, 9.8, 10.4, 4.2, 4.9) + sandbags(8, 15.7, 8, 15.7, 1.6) )
    start = lot + ground('pit', 1.8, 13.4, 1.8, 13.4, 0.05) + planks(3.5, 3.5, 6) + sandbags(9, 15.4, 9, 15.4, 1.6) + rubble(11, 5, 'earth')
    return start, walls, finished


def draw_buildings():
    """All building sprites: 4 kinds x 3 stages (foundation, walls, finished)."""
    sprites = []
    for number, model in enumerate((barracks, workshop, depot, pillbox)):
        for faces in model():
            sprites.append(crop(render(faces, DIRECTION_SW, SIZE, ORIGIN, seed=number + 10, coverage=0.5), ORIGIN))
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
