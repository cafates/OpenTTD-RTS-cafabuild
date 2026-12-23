#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: pictures of the soldiers and the civilians.

A person is a small jointed doll: a pose gives the joints, the limbs are round bars between them,
and the doll is drawn from the 8 directions with the light of the other sprites. Used by make_placeholders.py.

Coordinates: f = forward, r = right, z = up, all in pixels of the screen; the feet stand at (0, 0, 0).
"""

import math

import numpy as np

SUPER = 8                       # subpixels per pixel, in both directions
SIZE = (31, 26)                 # canvas in pixels
ORIGIN = (15, 18)               # pixel of the ground point

# Forward on the ground (to the right of the screen, towards the camera) for N, NE, E, SE, S, SW, W, NW.
_D = math.sqrt(0.5)
FORWARD = [(0, -1), (_D, -_D), (1, 0), (_D, _D), (0, 1), (-_D, _D), (-1, 0), (-_D, -_D)]

LIGHT = np.array([0.52, 0.42, 0.74])        # to the right, towards the camera, up
LIGHT /= np.linalg.norm(LIGHT)
AMBIENT = 0.30

# Palette ramps from dark to light, and how much a material pushes others out of a pixel.
RAMPS = {
    'coat': ([198, 199, 200, 201, 202, 203, 204], 1.0),     # recoloured by the game
    'sleeve': ([198, 199, 200, 201, 202, 203], 1.1),
    'helmet': ([24, 25, 88, 26, 27, 28, 29], 1.2),
    'sandhelmet': ([33, 34, 35, 36, 37, 38], 1.2),
    'skin': ([115, 117, 118, 119, 120, 121], 1.5),
    'trousers': ([24, 32, 33, 34, 35, 36], 1.0),
    'boots': ([1, 1, 104, 104, 105], 1.0),
    'gun': ([1, 1, 2, 3, 5, 7], 2.2),
    'wood': ([104, 60, 61, 62, 63], 2.2),
    'tube': ([24, 25, 26, 27, 28, 29], 1.6),
    'pack': ([32, 33, 34, 35, 36, 37], 1.0),
    'steel': ([4, 6, 7, 9, 10], 2.2),
    'blood': ([178, 179, 180, 181], 2.0),
    'slacks': ([1, 2, 3, 4, 5], 1.0),
    'browntrousers': ([104, 105, 106, 107, 108], 1.0),
    'stockings': ([115, 116, 117, 118, 119], 1.2),
    'shoes': ([1, 1, 104, 104], 1.0),
    'hat': ([104, 105, 106, 107, 108], 1.2),
    'cap': ([2, 3, 4, 5, 6], 1.2),
    'hair': ([104, 53, 54, 55, 56], 1.2),
    'darkhair': ([1, 1, 104, 53, 32], 1.2),
    'scarf': ([122, 123, 124, 125, 126], 1.2),
}
_NAMES = list(RAMPS)
_WEIGHT = np.array([RAMPS[n][1] for n in _NAMES])

FLASH = {'w': 69, 'y': 191, 'o': 187, 'r': 185, 's': 7, 'd': 5}


class Doll:
    """The parts of one picture: balls and bars with a material."""
    def __init__(self):
        self.balls = []

    def bar(self, material, a, b, ra, rb=None):
        rb = ra if rb is None else rb
        a, b = np.array(a, dtype=float), np.array(b, dtype=float)
        n = max(2, int(np.linalg.norm(b - a) / 0.35) + 1)
        for i in range(n):
            t = i / (n - 1)
            self.balls.append((material, a + (b - a) * t, ra + (rb - ra) * t))

    def ball(self, material, p, radius):
        self.balls.append((material, np.array(p, dtype=float), radius))

    def moved(self, change):
        self.balls = [(m, np.array(change(p)), radius) for m, p, radius in self.balls]


def project(p, direction):
    """Pixel of a point."""
    fs, fd = FORWARD[direction]
    s, d = p[0] * fs - p[1] * fd, p[0] * fd + p[1] * fs
    return ORIGIN[0] + 0.5 + s, ORIGIN[1] + 0.5 + d * 0.5 - p[2]


def draw(doll, direction, dots=()):
    """Rows of palette indices. dots: (point, colour letter, dx, dy) are single pixels put on top, such as the flash of a gun."""
    fs, fd = FORWARD[direction]
    w, h = SIZE[0] * SUPER, SIZE[1] * SUPER
    depth = np.full((h, w), -1e9)
    material = np.full((h, w), -1, dtype=np.int32)
    bright = np.zeros((h, w))
    for name, p, radius in doll.balls:
        s, d = p[0] * fs - p[1] * fd, p[0] * fd + p[1] * fs
        cx, cy = ORIGIN[0] + 0.5 + s, ORIGIN[1] + 0.5 + d * 0.5 - p[2]
        x0, x1 = max(0, int((cx - radius) * SUPER)), min(w, int((cx + radius) * SUPER) + 2)
        y0, y1 = max(0, int((cy - radius) * SUPER)), min(h, int((cy + radius) * SUPER) + 2)
        if x0 >= x1 or y0 >= y1:
            continue
        gx = (np.arange(x0, x1) + 0.5) / SUPER - cx
        gy = ((np.arange(y0, y1) + 0.5) / SUPER - cy)[:, None]
        rest = radius * radius - gx * gx - gy * gy
        inside = rest > 0
        out = np.sqrt(np.where(inside, rest, 0))
        away = d * 0.87 + p[2] * 0.5 + out
        view = (slice(y0, y1), slice(x0, x1))
        nearer = inside & (away > depth[view])
        depth[view][nearer] = away[nearer]
        material[view][nearer] = _NAMES.index(name)
        # The normal: right on the screen, up on the screen and towards the camera, which looks down by 30 degrees.
        light = (gx * LIGHT[0] + (-gy) * (0.87 * LIGHT[2] - 0.5 * LIGHT[1]) + out * (0.87 * LIGHT[1] + 0.5 * LIGHT[2])) / radius
        shade = AMBIENT + (1 - AMBIENT) * np.clip(light, 0, 1)
        bright[view][nearer] = shade[nearer]

    cells = lambda a: a.reshape(SIZE[1], SUPER, SIZE[0], SUPER).swapaxes(1, 2).reshape(SIZE[1], SIZE[0], SUPER * SUPER)
    cm, cb = cells(material), cells(bright)
    counts = np.stack([(cm == i).sum(axis=2) for i in range(len(_NAMES))], axis=-1)
    weighted = counts * _WEIGHT
    chosen = weighted.argmax(axis=-1)
    filled = weighted.sum(axis=-1) >= SUPER * SUPER * 0.46
    level = (cb * (cm == chosen[..., None])).sum(axis=2) / np.maximum(counts.max(axis=-1) * 0 + np.take_along_axis(counts, chosen[..., None], -1)[..., 0], 1)
    image = [[0] * SIZE[0] for _ in range(SIZE[1])]
    for y, x in zip(*np.nonzero(filled)):
        ramp = RAMPS[_NAMES[chosen[y, x]]][0]
        image[y][x] = ramp[min(len(ramp) - 1, int(level[y, x] * len(ramp)))]
    for p, colour, dx, dy in dots:
        x, y = project(p, direction)
        x, y = int(x) + dx, int(y) + dy
        if 0 <= x < SIZE[0] and 0 <= y < SIZE[1]:
            image[y][x] = FLASH[colour]
    return image


def crop(image):
    """Cut off the empty border. Returns (rows, xrel, yrel)."""
    ys = [y for y, row in enumerate(image) if any(row)]
    xs = [x for x in range(SIZE[0]) if any(row[x] for row in image)]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    return [row[x0:x1 + 1] for row in image[y0:y1 + 1]], x0 - ORIGIN[0], y0 - ORIGIN[1]


# ---------------------------------------------------------------------------------------------------------------------
# Bodies

HIP, NECK, HEAD = 5.0, 9.3, 11.0            # heights of a standing person


class Look:
    """Clothes of a person."""
    def __init__(self, legs, feet, head, skirt=False, brim=False, long_hair=False, helmet=False, sleeve='sleeve'):
        self.legs, self.feet, self.head, self.skirt = legs, feet, head, skirt
        self.brim, self.long_hair, self.helmet, self.sleeve = brim, long_hair, helmet, sleeve


SOLDIER = Look('trousers', 'boots', 'helmet', helmet=True)
ENGINEER = Look('trousers', 'boots', 'sandhelmet', helmet=True)
CIVILIANS = [
    Look('slacks', 'shoes', 'hat', brim=True),
    Look('stockings', 'shoes', 'hair', skirt=True, long_hair=True),
    Look('browntrousers', 'shoes', 'cap'),
    Look('stockings', 'shoes', 'scarf', skirt=True, long_hair=True),
]


def limb(doll, material, a, b, bend, ra, rb, end=None, end_radius=0.0):
    """An arm or leg with a joint in the middle that is pushed out by bend = (f, r, z)."""
    joint = [(a[i] + b[i]) / 2 + bend[i] for i in range(3)]
    doll.bar(material, a, joint, ra, (ra + rb) / 2)
    doll.bar(material, joint, b, (ra + rb) / 2, rb)
    if end:
        doll.ball(end, b, end_radius)


def leg(doll, look, side, foot, hip, bend):
    """foot = (f, z) of the ankle."""
    f, z = foot
    limb(doll, look.legs, (hip[0], side * 0.85, hip[2]), (f, side * 1.0, z + 0.9), (bend, 0, 0), 0.95, 0.7)
    doll.bar(look.feet, (f - 0.2, side * 1.0, z + 0.45), (f + 0.8, side * 1.05, z + 0.35), 0.65)


def torso(doll, look, hip, neck):
    """From the hip to the neck, with shoulders."""
    h, n = np.array(hip, dtype=float), np.array(neck, dtype=float)
    for side in (-1, 1):
        doll.bar('coat', h + (0, side * 0.45, 0.2), n + (0, side * 0.75, -1.0), 1.25, 1.3)
    if look.skirt:
        for side in (-1, 1):
            doll.bar('coat', h + (0, side * 0.4, 0.2), (h[0], side * 0.9, h[2] - 2.0), 1.2, 1.5)


def head(doll, look, at):
    f, r, z = at
    doll.ball('skin', (f + 0.15, r, z), 1.45)
    if look.helmet:
        doll.ball(look.head, (f - 0.15, r, z + 0.75), 1.75)
    else:
        doll.ball(look.head, (f - 0.35, r, z + 0.65), 1.5)
        if look.brim:
            for i in range(12):
                a = i * math.pi / 6
                doll.ball(look.head, (f + 1.7 * math.cos(a), r + 1.7 * math.sin(a), z + 0.75), 0.4)
            doll.ball(look.head, (f, r, z + 1.5), 1.2)
    if look.long_hair:
        doll.ball(look.head, (f - 0.8, r, z - 0.5), 1.3)


def shoulder(neck, side):
    return neck[0], side * 1.75, neck[2] - 0.9


def stride(phase, length, lift):
    """Position of an ankle in a walk of 8 frames: half the time on the ground moving back, half in the air."""
    p = phase % 1.0
    if p < 0.5:
        return length * (1 - 4 * p), 0.0
    return length * (-1 + 4 * (p - 0.5)), lift * math.sin((p - 0.5) * 2 * math.pi)


def walker(look, step, length=1.9, lift=1.3, lean=0.3):
    """Legs, body and head of somebody standing (step None) or walking (0 .. 7)."""
    doll = Doll()
    if step is None:
        hip, neck = (0, 0, HIP), (0, 0, NECK)
        for side in (-1, 1):
            leg(doll, look, side, (0.0, 0.0), hip, 0.1)
        swing = 0.0
    else:
        phase = step / 8
        bob = 0.35 * abs(math.cos(2 * math.pi * phase))
        hip, neck = (0, 0, HIP - bob), (lean, 0, NECK - bob)
        for side in (-1, 1):
            leg(doll, look, side, stride(phase + (0.5 if side < 0 else 0), length, lift), hip, 0.6)
        swing = math.cos(2 * math.pi * phase)
    torso(doll, look, hip, neck)
    head(doll, look, (neck[0] + 0.1, 0, neck[2] + HEAD - NECK))
    return doll, neck, swing


def hand(doll, look, neck, side, at, bend=(0, 0, -0.5)):
    limb(doll, look.sleeve, shoulder(neck, side), at, bend, 0.75, 0.65, 'skin', 0.62)


def carried(doll, look, weapon, neck, swing):
    """Arms and weapon of a soldier who does not shoot."""
    f0, z0 = neck[0], neck[2]
    if weapon == 'rifle':           # across the chest, muzzle up
        doll.bar('wood', (f0 + 1.5, 1.7, z0 - 4.6), (f0 + 1.8, -0.2, z0 - 2.3), 0.6)
        doll.bar('gun', (f0 + 1.8, -0.2, z0 - 2.3), (f0 + 2.0, -2.6, z0 + 0.5), 0.42)
        hand(doll, look, neck, 1, (f0 + 1.7, 1.2, z0 - 3.8))
        hand(doll, look, neck, -1, (f0 + 1.9, -0.9, z0 - 1.9))
    elif weapon == 'smg':           # low in both hands
        doll.bar('gun', (f0 + 0.9, 1.3, z0 - 3.4), (f0 + 3.6, -0.1, z0 - 3.1), 0.55)
        doll.bar('gun', (f0 + 2.3, 0.5, z0 - 3.3), (f0 + 2.4, 0.5, z0 - 4.6), 0.45)
        hand(doll, look, neck, 1, (f0 + 1.3, 1.3, z0 - 3.5))
        hand(doll, look, neck, -1, (f0 + 2.9, 0.0, z0 - 3.0))
    elif weapon == 'mg':            # over the shoulder
        doll.bar('gun', (f0 + 3.4, 1.7, z0 - 0.9), (f0 - 4.4, 1.9, z0 + 1.1), 0.6, 0.5)
        doll.bar('wood', (f0 + 3.4, 1.7, z0 - 0.9), (f0 + 1.8, 1.7, z0 - 0.5), 0.75)
        hand(doll, look, neck, 1, (f0 + 2.2, 1.7, z0 - 1.5), (0.3, 0, -1.2))
        hand(doll, look, neck, -1, (f0 - swing * 1.4, -2.0, z0 - 4.0), (-0.3, 0, 0))
    elif weapon == 'at':            # tube on the shoulder
        doll.bar('tube', (f0 + 3.6, 1.8, z0 - 0.4), (f0 - 4.0, 1.9, z0 + 0.7), 0.85)
        hand(doll, look, neck, 1, (f0 + 2.0, 1.8, z0 - 1.4), (0.3, 0, -1.2))
        hand(doll, look, neck, -1, (f0 - swing * 1.4, -2.0, z0 - 4.0), (-0.3, 0, 0))
    else:                           # engineer: free hands
        for side in (-1, 1):
            hand(doll, look, neck, side, (f0 - side * swing * 1.4, side * 2.0, z0 - 4.0), (-0.3, 0, 0))


def pack(doll, weapon, neck):
    """What a soldier has on his back."""
    f0, z0 = neck[0], neck[2]
    if weapon == 'eng':
        doll.bar('pack', (f0 - 1.9, 0, z0 - 3.4), (f0 - 1.8, 0, z0 - 1.2), 1.4)
        doll.bar('wood', (f0 - 2.8, 1.0, z0 - 4.2), (f0 - 2.8, -0.9, z0 + 0.6), 0.45)
        doll.ball('steel', (f0 - 2.8, -1.2, z0 + 1.4), 0.9)
    elif weapon in ('rifle', 'at'):
        doll.bar('pack', (f0 - 1.6, -0.5, z0 - 1.6), (f0 - 1.6, 0.5, z0 - 1.6), 0.9)
    elif weapon == 'mg':
        doll.bar('tube', (f0 - 1.5, -0.8, z0 - 3.6), (f0 - 1.5, 0.8, z0 - 3.6), 0.8)


def flash(muzzle, direction, big=False):
    """Pixels of the flash in front of a muzzle."""
    fs, fd = FORWARD[direction]
    ax, ay = round(fs * 1.2), round(fd * 0.8)
    if ax and ay:
        dots = [(muzzle, 'y', ax, 0), (muzzle, 'y', 0, ay), (muzzle, 'o', ax, ay), (muzzle, 'w', 0, 0)]
    else:
        dots = [(muzzle, 'y', -ay, ax), (muzzle, 'y', ay, -ax), (muzzle, 'o', 2 * ax, 2 * ay), (muzzle, 'y', ax, ay), (muzzle, 'w', 0, 0)]
    if big:
        dots = [(muzzle, 'o', dx, dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)] + [(muzzle, 'r', 3 * ax, 3 * ay)] + dots
    return dots


def shooter(weapon, direction, fire):
    """A soldier aiming or shooting. Rifles stand, the machine gun and the rocket launcher kneel."""
    look = ENGINEER if weapon == 'eng' else SOLDIER
    doll = Doll()
    kneel = weapon in ('mg', 'at')
    if kneel:
        hip, neck = (-0.6, 0, 3.0), (0.2, 0, 7.2)
        limb(doll, look.legs, (hip[0], -0.85, 3.0), (1.9, -1.1, 0.9), (1.0, 0, 1.2), 0.95, 0.7)
        doll.bar(look.feet, (1.8, -1.1, 0.45), (2.7, -1.1, 0.35), 0.65)
        limb(doll, look.legs, (hip[0], 0.85, 3.0), (-2.6, 1.0, 0.6), (1.6, 0, -1.0), 0.95, 0.7)
        doll.ball(look.feet, (-3.0, 1.0, 0.6), 0.7)
    else:
        hip, neck = (0, 0, HIP - 0.4), (0.5, 0, NECK - 0.4)
        leg(doll, look, -1, (1.6, 0.0), hip, 0.5)
        leg(doll, look, 1, (-1.3, 0.0), hip, 0.3)
    torso(doll, look, hip, neck)
    pack(doll, weapon, neck)
    f0, z0 = neck[0] - (0.4 if fire else 0), neck[2]
    head(doll, look, (f0 + 0.3, 0.1, z0 + 1.6))
    z = z0 - 0.3
    if weapon == 'rifle':
        doll.bar('wood', (f0 + 0.6, 1.2, z - 0.4), (f0 + 3.8, 0.8, z), 0.6)
        doll.bar('gun', (f0 + 3.8, 0.8, z), (f0 + 7.2, 0.5, z + 0.1), 0.45)
        hands, end = ((f0 + 1.9, 1.1, z - 0.7), (f0 + 3.8, 0.7, z - 0.6)), 7.8
    elif weapon == 'smg':
        z -= 0.7
        doll.bar('gun', (f0 + 0.6, 1.2, z), (f0 + 5.0, 0.7, z), 0.55)
        doll.bar('gun', (f0 + 3.0, 0.9, z), (f0 + 3.1, 0.9, z - 1.8), 0.5)
        hands, end = ((f0 + 1.7, 1.2, z - 0.5), (f0 + 3.6, 0.7, z - 0.6)), 5.8
    elif weapon == 'mg':
        z -= 0.8
        doll.bar('wood', (f0 + 0.6, 1.2, z - 0.2), (f0 + 2.0, 1.1, z), 0.75)
        doll.bar('gun', (f0 + 2.0, 1.1, z), (f0 + 8.0, 0.5, z), 0.65, 0.5)
        for side in (-1, 1):
            doll.bar('gun', (f0 + 6.4, 0.6, z), (f0 + 6.9, 0.6 + side * 1.5, 0.3), 0.32)
        hands, end = ((f0 + 1.9, 1.2, z - 0.6), (f0 + 3.2, 0.7, z + 0.6)), 8.6
    elif weapon == 'at':
        z += 0.2
        doll.bar('tube', (f0 - 3.6, 1.7, z + 0.3), (f0 + 5.2, 1.2, z + 0.3), 0.85)
        doll.bar('gun', (f0 + 5.2, 1.2, z + 0.3), (f0 + 5.8, 1.2, z + 0.3), 0.95)
        hands, end = ((f0 + 1.7, 1.5, z - 1.2), (f0 + 3.2, 1.2, z - 0.9)), 6.4
    else:
        doll.bar('gun', (f0 + 3.4, 0.6, z), (f0 + 5.0, 0.5, z + 0.1), 0.5)
        hands, end = ((f0 + 3.3, 0.8, z - 0.4), (f0 + 3.0, 0.3, z - 0.6)), 5.8
    for side, at in zip((1, -1), hands):
        hand(doll, look, neck, side, at, (-0.2, side * 0.5, -0.7))
    dots = []
    if fire:
        dots = flash((f0 + end, 0.5 if weapon != 'at' else 1.2, z + (0.3 if weapon == 'at' else 0)), direction, weapon == 'at')
        if weapon == 'at':          # the gas behind the tube
            back = (f0 - 4.8, 1.7, z + 0.3)
            fs, fd = FORWARD[direction]
            ax, ay = round(-fs * 1.2), round(-fd * 0.8)
            dots = [(back, 's' if (dx + dy) % 2 else 'd', ax + dx, ay + dy) for dx, dy in ((0, 0), (1, 0), (-1, 0), (0, -1), (0, 1), (ax, ay - 1))] + dots
    return draw(doll, direction, dots)


def soldier(weapon, direction, frame):
    """frame: 0 standing, 1 .. 8 walking, 9 aiming, 10 shooting."""
    if frame >= 9:
        return shooter(weapon, direction, frame == 10)
    look = ENGINEER if weapon == 'eng' else SOLDIER
    doll, neck, swing = walker(look, None if frame == 0 else frame - 1)
    pack(doll, weapon, neck)
    carried(doll, look, weapon, neck, swing)
    return draw(doll, direction)


def digger(direction, frame):
    """A soldier with a shovel: 0 push it into the ground, 1 lift, 2 throw the earth, 3 swing back."""
    doll = Doll()
    lean = [1.9, 1.5, 0.6, 1.0][frame]
    hip, neck = (-0.4, 0, HIP - 0.7), (lean, 0, NECK - [2.0, 1.5, 0.7, 1.1][frame])
    leg(doll, SOLDIER, -1, (1.3, 0.0), hip, 0.6)
    leg(doll, SOLDIER, 1, (-1.3, 0.0), hip, 0.5)
    torso(doll, SOLDIER, hip, neck)
    pack(doll, 'rifle', neck)
    head(doll, SOLDIER, (neck[0] + 0.7, 0, neck[2] + 1.4))
    grip, blade = [((1.6, 0.9, 5.6), (5.0, 0.2, 0.6)), ((2.0, 1.2, 4.8), (5.6, -0.8, 2.6)),
                   ((1.8, 1.4, 6.0), (4.4, -3.2, 7.4)), ((1.6, 1.2, 6.0), (5.2, -1.2, 4.2))][frame]
    g, b = np.array(grip), np.array(blade)
    doll.bar('wood', g, b, 0.42)
    doll.ball('steel', b, 0.95)
    if frame in (1, 2):
        doll.ball('wood', b + (0.1, -0.1, 0.8), 0.8)
    hand(doll, SOLDIER, neck, 1, g + (b - g) * 0.05)
    hand(doll, SOLDIER, neck, -1, g + (b - g) * 0.45)
    return draw(doll, direction)


def civilian(kind, direction, frame):
    """frame: 0 standing, 1 .. 8 walking, 9 .. 16 running in panic."""
    look = CIVILIANS[kind]
    running = frame >= 9
    doll, neck, swing = walker(look, None if frame == 0 else (frame - 1) % 8, 2.7 if running else 1.6, 2.0 if running else 1.1, 1.0 if running else 0.2)
    f0, z0 = neck[0], neck[2]
    for side in (-1, 1):
        if running:                 # arms thrown up
            hand(doll, look, neck, side, (f0 + 0.6 + side * swing * 0.7, side * 2.3, z0 + 2.4 + side * swing * 0.6), (0.4, side * 0.6, -0.2))
        else:
            hand(doll, look, neck, side, (f0 - side * swing * 1.3, side * 2.0, z0 - 4.0), (-0.3, 0, 0))
    if kind == 3 and not running:   # a basket
        doll.ball('wood', (f0 - swing * 1.3, 2.3, z0 - 4.9), 1.0)
    return draw(doll, direction)


def falling(look, direction, way, frame, weapon=False):
    """way: 0 falls on the back, 1 falls on the face. frame: 0 hit, 1 .. 2 falling, 3 lying."""
    doll = Doll()
    back = way == 0
    angle = math.radians([14, 40, 70, 90][frame] if back else [-10, 25, 60, 90][frame])
    knees = [0.4, 1.0, 0.9, 0.35][frame]
    hip, neck = (0, 0, HIP), (0, 0, NECK)
    spread = [0.2, 0.5, 0.8, 1.0][frame]
    for side in (-1, 1):
        bent = knees * (1.6 if side > 0 else 0.7)
        limb(doll, look.legs, (0, side * 0.85, HIP), (-0.4 * bent, side * (1.0 + 0.7 * spread), 0.9), (bent, side * 0.3, 0), 0.95, 0.7)
        doll.ball(look.feet, (0.1 - 0.4 * bent, side * (1.0 + 0.7 * spread), 0.4), 0.8)
    torso(doll, look, hip, neck)
    head(doll, look, (0.1, 0.3 * spread, HEAD))
    for side in (-1, 1):            # arms flung out
        up = 1.0 if side > 0 else 0.1
        hand(doll, look, neck, side, (0.5 * (1 - spread), side * (2.2 + 1.5 * spread), NECK - 3.4 + spread * 4.0 * up), (0, side * 0.4, 0))
    chest = 1.15 if back else -1.15
    doll.ball('blood', (chest, 0.3, NECK - 1.9), 0.75 if frame < 3 else 0.95)
    sign = -1 if back else 1
    c, s = math.cos(angle), math.sin(angle)

    def turn(p):
        """Around the feet; the middle of the lying body ends up on the ground point."""
        f, r, z = p
        lie = math.sin(max(0.0, angle))
        # On the ground the body is seen in its full length: straighten it a little.
        return (f * c + sign * z * s - sign * lie * 6.0, r, max(0.5, z * c - sign * f * s + lie * 1.0))
    doll.moved(turn)
    if weapon and frame >= 2:       # the rifle on the ground next to him
        doll.bar('wood', (sign * 1.0, 3.6, 0.3), (sign * -1.6, 4.0, 0.3), 0.5)
        doll.bar('gun', (sign * 1.0, 3.6, 0.3), (sign * 4.2, 3.2, 0.3), 0.4)
    return draw(doll, direction)


def fallen_person(look, weapon=False):
    return [crop(falling(look, d, way, frame, weapon)) for d in range(8) for way in range(2) for frame in range(4)]


def draw_soldiers(weapons):
    return [crop(soldier(weapon, d, frame)) for weapon in weapons for d in range(8) for frame in range(11)]


def draw_falling_soldiers():
    return fallen_person(SOLDIER, True)


def draw_diggers():
    return [crop(digger(d, frame)) for d in range(8) for frame in range(4)]


def draw_civilians():
    return [crop(civilian(kind, d, frame)) for kind in range(4) for d in range(8) for frame in range(17)]


def draw_falling_civilians():
    return [sprite for kind in range(4) for sprite in fallen_person(CIVILIANS[kind])]
