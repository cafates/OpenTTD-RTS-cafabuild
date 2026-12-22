#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: placeholder pictures of the military vehicles.

Every vehicle is a small model made of boxes, drawn in the projection of the game for
the 8 directions. The hull and the turret are separate sprites, so the turret can turn.
Used by make_placeholders.py.

Model coordinates are world pixels: f = forward, r = right, z = up, (0, 0, 0) on the ground
in the middle of the vehicle. A tile is 16 x 16 world pixels.
"""

import math

import numpy as np

# Forward vector of each OpenTTD direction (N, NE, E, SE, S, SW, W, NW) in world coordinates.
_D = math.sqrt(0.5)
FORWARD = [(-_D, -_D), (-1, 0), (-_D, _D), (0, 1), (_D, _D), (1, 0), (_D, -_D), (0, -1)]

LIGHT = np.array([0.45, -0.25, 0.86])
SUPER = 4                       # subpixels per pixel, in both directions
SIZE_X, SIZE_Y = 48, 40         # canvas in pixels
ORIGIN_X, ORIGIN_Y = 24, 26     # pixel of the ground point


def box(material, f0, f1, r0, r1, z0, z1, taper=(0, 0, 0)):
    """A box. taper = (front, rear, sides): how much the top is smaller than the bottom."""
    tf, tb, ts = taper
    bottom = [(f0, r0, z0), (f1, r0, z0), (f1, r1, z0), (f0, r1, z0)]
    top = [(f0 + tb, r0 + ts, z1), (f1 - tf, r0 + ts, z1), (f1 - tf, r1 - ts, z1), (f0 + tb, r1 - ts, z1)]
    faces = [top, bottom[::-1]]
    for i in range(4):
        j = (i + 1) % 4
        faces.append([bottom[i], bottom[j], top[j], top[i]])
    return [(material, face) for face in faces]


def wheels(positions, side, z=2.4, half=1.2):
    faces = []
    for f in positions:
        for r0, r1 in ((-side - 0.5, -side + 0.7), (side - 0.7, side + 0.5)):
            faces += box('rubber', f - half, f + half, r0, r1, 0, z, (0.4, 0.4, 0))
    return faces


HULLS = {
    'tank': (box('track', -6.2, 6.2, -4, -2.2, 0, 3.2, (0.8, 0.8, 0)) + box('track', -6.2, 6.2, 2.2, 4, 0, 3.2, (0.8, 0.8, 0)) +
             box('paint', -5.8, 5.8, -2.2, 2.2, 1, 3.4) +
             box('paint', -5.8, 5.6, -3.8, 3.8, 3.2, 4.8, (2.4, 0.6, 0.5)) +
             box('steel', -5.4, -3.6, -1.6, 1.6, 4.8, 5.1)),
    'car': (wheels((-2.9, 2.9), 2.3) +
            box('paint', -4.6, 4.6, -2.1, 2.1, 1.3, 3.4) +
            box('paint', -4.4, 2.2, -2.1, 2.1, 3.4, 5.4, (1.0, 0.8, 0.5)) +
            box('steel', 4.4, 4.7, -1.4, 1.4, 1.8, 2.8)),
    'apc': (box('track', -5.8, -0.2, -3.4, -2.2, 0, 2.8, (0.6, 0.6, 0)) + box('track', -5.8, -0.2, 2.2, 3.4, 0, 2.8, (0.6, 0.6, 0)) +
            wheels((4.2,), 2.5) +
            box('paint', -5.8, 5.8, -2.4, 2.4, 1.4, 3.6) +
            box('paint', -5.8, 2.4, -3.0, 3.0, 2.8, 5.6, (0.6, 0.3, 0.3)) +
            box('inside', -5.0, 1.0, -2.2, 2.2, 5.55, 5.7) +
            box('paint', 2.0, 5.8, -1.9, 1.9, 3.6, 4.6, (0.8, 0, 0.3))),
}

TURRETS = {
    'tank': (box('paint', -2.9, 2.5, -2.4, 2.4, 4.8, 7.4, (0.8, 0.7, 0.6)) +
             box('steel', 2.0, 3.0, -0.8, 0.8, 5.4, 6.8) +
             box('steel', 3.0, 9.4, -0.4, 0.4, 5.8, 6.6) +
             box('steel', -1.4, 0.2, 0.2, 1.5, 7.4, 7.9)),
    'car': (box('paint', -1.6, 1.4, -1.4, 1.4, 5.4, 7.2, (0.3, 0.3, 0.3)) +
            box('steel', 1.2, 5.4, -0.3, 0.3, 6.1, 6.7)),
    'apc': (box('steel', 0.4, 0.8, -1.3, 1.3, 5.6, 7.8) +
            box('steel', -0.6, 4.4, -0.3, 0.3, 6.6, 7.2) +
            box('helmet', -1.6, -0.4, -0.6, 0.6, 5.6, 7.8, (0.2, 0.2, 0.2))),
}

VEHICLES = ['tank', 'car', 'apc']


def turned(faces, steps):
    """The faces turned by a number of 45 degree steps around the middle."""
    a = steps * math.pi / 4
    c, s = math.cos(a), math.sin(a)
    return [(m, [(f * c - r * s, f * s + r * c, z) for f, r, z in face]) for m, face in faces]


def burnt(faces):
    """The same model after a fire."""
    dark = {'paint': 'burnt', 'steel': 'rust', 'helmet': 'rust'}
    return [(dark.get(m, m), face) for m, face in faces]


def render(faces, direction, ramps, size=(SIZE_X, SIZE_Y), origin=(ORIGIN_X, ORIGIN_Y)):
    """
    Draw the faces. ramps: material -> palette indices from dark to light.
    size: canvas in pixels. origin: pixel of the ground point.
    """
    fx, fy = FORWARD[direction]
    rx, ry = -fy, fx            # right of the forward direction, seen from above with y to the right of x
    size_x, size_y = size
    w, h = size_x * SUPER, size_y * SUPER
    depth = np.full((h, w), -1e9)
    colour = np.zeros((h, w), dtype=np.uint8)
    xs = (np.arange(w) + 0.5) / SUPER - origin[0]
    ys = (np.arange(h) + 0.5) / SUPER - origin[1]
    gx, gy = np.meshgrid(xs, ys)

    for material, face in faces:
        pts = [np.array((f * fx + r * rx, f * fy + r * ry, z)) for f, r, z in face]
        normal = np.cross(pts[1] - pts[0], pts[2] - pts[0])
        normal = normal / np.linalg.norm(normal)
        # The corners of a face may be listed in either order: let the normal point away from the camera's back side.
        if normal @ np.array((1, 1, 2)) < 0:
            normal = -normal
        facing = normal @ np.array((1, 1, 2))
        if facing < 1e-6:
            continue
        screen = [((p[1] - p[0]) * 2, p[1] + p[0] - p[2]) for p in pts]
        area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(screen, screen[1:] + screen[:1]))
        if abs(area) < 1e-6:
            continue
        inside = np.ones((h, w), dtype=bool)
        for a, b in zip(screen, screen[1:] + screen[:1]):
            cross = (b[0] - a[0]) * (gy - a[1]) - (b[1] - a[1]) * (gx - a[0])
            inside &= (cross * np.sign(area)) >= 0
        # The point of the face below each pixel: start on the ground, move along the line of sight (1, 1, 2).
        ground = np.stack([(gy - gx / 2) / 2, (gy + gx / 2) / 2, np.zeros_like(gx)])
        t = (pts[0] @ normal - np.tensordot(normal, ground, axes=1)) / facing
        nearer = inside & (t > depth)
        ramp = ramps[material]
        light = max(0.0, float(normal @ LIGHT))
        index = ramp[min(len(ramp) - 1, int(light * len(ramp)))]
        depth[nearer] = t[nearer]
        colour[nearer] = index

    # One pixel from SUPER x SUPER subpixels: the most common colour.
    img = [[0] * size_x for _ in range(size_y)]
    for y in range(size_y):
        for x in range(size_x):
            cell = colour[y * SUPER:(y + 1) * SUPER, x * SUPER:(x + 1) * SUPER].ravel()
            solid = cell[cell != 0]
            if len(solid) * 100 >= len(cell) * 38:
                img[y][x] = int(np.bincount(solid).argmax())
    return img


def crop(img, origin=(ORIGIN_X, ORIGIN_Y)):
    """Cut off the empty border. Returns (rows, xrel, yrel)."""
    ys = [y for y, row in enumerate(img) if any(row)]
    xs = [x for x in range(len(img[0])) if any(row[x] for row in img)]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    return [row[x0:x1 + 1] for row in img[y0:y1 + 1]], x0 - origin[0], y0 - origin[1]


def draw_vehicles(nearest):
    """All vehicle sprites: hulls, turrets and wrecks, each for 3 vehicles x 8 directions."""
    ramps = {
        'paint': [199, 200, 201, 202, 203],             # company colours
        'track': [nearest(c) for c in ((20, 20, 20), (40, 38, 34), (60, 56, 48), (76, 72, 60))],
        'rubber': [nearest(c) for c in ((16, 16, 16), (32, 32, 32), (52, 52, 52))],
        'steel': [nearest(c) for c in ((40, 40, 44), (68, 68, 72), (100, 100, 104), (132, 132, 132))],
        'inside': [nearest((52, 44, 32))],
        'helmet': [nearest(c) for c in ((56, 64, 36), (72, 80, 48), (104, 112, 72))],
        'burnt': [nearest(c) for c in ((16, 16, 16), (32, 28, 24), (48, 40, 36), (68, 56, 48))],
        'rust': [nearest(c) for c in ((44, 28, 16), (76, 44, 24), (108, 64, 36))],
    }
    sprites = []
    for group in (HULLS, TURRETS):
        for name in VEHICLES:
            for direction in range(8):
                sprites.append(crop(render(group[name], direction, ramps)))
    offsets = {'tank': 0, 'car': 0, 'apc': 2.5}         # RtsVehicleInfo::turret_offset / 16
    for name in VEHICLES:
        # The turret hangs askew.
        turret = [(m, [(f + offsets[name], r, z - 0.6 - max(0, f) * 0.12) for f, r, z in face]) for m, face in turned(TURRETS[name], 1)]
        for direction in range(8):
            sprites.append(crop(render(burnt(HULLS[name] + turret), direction, ramps)))
    return sprites
