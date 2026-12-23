#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: pictures of the fighting: explosions, smoke, fire, marks on the ground, hits and blood.

Explosions and smoke are made of round puffs that grow, cool down and fall apart into single pixels,
as the smoke of the original graphics does. Used by make_placeholders.py.
"""

import math

import numpy as np

# Palette ramps. Fire goes from the hot middle to the cool outside, smoke from dark to light.
FIRE = [69, 68, 51, 190, 188, 187, 186, 185, 183, 181, 179]
SOOT = [1, 1, 2, 3, 4, 5, 6]
SMOKE = [2, 3, 4, 5, 6, 7, 8]
PALE = [5, 6, 7, 8, 9, 10, 11]
EARTH = [104, 105, 106, 107, 108, 109, 110]
DUST = [108, 109, 110, 111, 58, 59]
BLOOD, BLOOD_DARK, BLOOD_BLACK = 180, 179, 178


class Canvas:
    """origin: pixel of the ground point."""
    def __init__(self, size, origin, seed):
        self.w, self.h = size
        self.origin = origin
        self.image = np.zeros((self.h, self.w), dtype=np.int32)
        self.grain = np.random.RandomState(seed).uniform(0, 1, (self.h, self.w))
        self.gx, self.gy = np.meshgrid(np.arange(self.w) - origin[0], np.arange(self.h) - origin[1])

    def puff(self, x, y, radius, ramp, solid=1.0, light=0.0, seed=0):
        """A round cloud, lit from the upper right. solid: part of the pixels that is left. light: brighter or darker."""
        if radius < 0.5 or solid <= 0:
            return
        dx, dy = (self.gx - x) / radius, (self.gy - y) / radius
        a = np.arctan2(dy, dx)
        rag = 1 + 0.13 * np.sin(3 * a + seed) + 0.09 * np.sin(5 * a + seed * 2.3)       # a lumpy outline
        d = np.hypot(dx, dy) / rag
        inside = (d < 1) & (self.grain < solid * (1.35 - 0.6 * d * d))
        level = 0.48 + 0.30 * dx - 0.38 * dy + light + (np.roll(self.grain, 3 + int(seed), axis=1) - 0.5) * 0.34
        index = np.clip((level * len(ramp)).astype(int), 0, len(ramp) - 1)
        self.image[inside] = np.array(ramp)[index][inside]

    def fire(self, x, y, radius, heat, seed=0):
        """A ball of fire. heat: 1 = white in the middle, 0 = dark red."""
        if radius < 0.5:
            return
        dx, dy = (self.gx - x) / radius, (self.gy - y) / radius
        a = np.arctan2(dy, dx)
        rag = 1 + 0.16 * np.sin(4 * a + seed) + 0.12 * np.sin(7 * a + seed * 1.7)
        d = np.hypot(dx, dy) / rag
        inside = d < 1
        level = (1 - heat) * 0.62 + 0.55 * d ** 1.5 + (np.roll(self.grain, 5 + int(seed), axis=0) - 0.5) * 0.24
        index = np.clip((level * len(FIRE)).astype(int), 0, len(FIRE) - 1)
        self.image[inside] = np.array(FIRE)[index][inside]

    def dot(self, x, y, colour):
        px, py = int(round(x + self.origin[0])), int(round(y + self.origin[1]))
        if 0 <= px < self.w and 0 <= py < self.h:
            self.image[py, px] = colour

    def sprite(self):
        """Without the empty border: (rows, xrel, yrel)."""
        ys, xs = np.nonzero(self.image)
        if len(ys) == 0:
            return [[0]], 0, 0
        x0, x1, y0, y1 = xs.min(), xs.max(), ys.min(), ys.max()
        return [[int(c) for c in row] for row in self.image[y0:y1 + 1, x0:x1 + 1]], int(x0 - self.origin[0]), int(y0 - self.origin[1])


def explosion(frames, reach, seed, clods, fire_until, earth):
    """
    A flash, a ball of fire that turns into rising smoke, and pieces that fly in an arc.
    reach: size in pixels. clods: colours of the pieces. fire_until: part of the time with fire.
    earth: is the lower part of the cloud earth from the ground?
    """
    rng = np.random.RandomState(seed)
    count = 9 if reach > 12 else 7
    puffs = [(math.cos(i * 2.4) * (i / count) ** 0.5, 0.35 + 0.65 * math.sin(i * 2.4) * (i / count) ** 0.5 + rng.uniform(-0.1, 0.1),
              rng.uniform(0.75, 1.15), rng.uniform(0, 6), rng.uniform(-0.12, 0.12)) for i in range(count)]
    if earth:                       # thrown up from the ground, in front of the smoke
        puffs += [(x, -0.26 - 0.04 * i, 0.44 + 0.1 * (i % 2), 1.7 * i, 0.04 * i - 0.05) for i, x in enumerate((-1.15, 1.1, -0.6, 0.55, 0.0))]
    pieces = [(rng.uniform(-1, 1), rng.uniform(0.75, 1.5), clods[rng.randint(len(clods))], rng.randint(2)) for _ in range(int(reach * 1.5))]
    size = (int(reach * 4.4) | 1, int(reach * 4.4))
    result = []
    for frame in range(frames):
        t = frame / frames
        c = Canvas(size, (size[0] // 2, int(reach * 3.4)), seed)
        grow = 1 - (1 - t) ** 6
        if frame == 0:              # the flash
            c.fire(0, -reach * 0.3, reach * 0.62, 1.0, seed)
            for i in range(8):
                a = i * math.pi / 4 + 0.3
                for k in range(int(reach * 0.5), int(reach * (0.8 + 0.25 * (i % 2)))):
                    c.dot(k * math.cos(a), -reach * 0.3 + k * math.sin(a) * 0.8, 190 if k < reach * 0.7 else 187)
            result.append(c.sprite())
            continue
        solid = 1.25 if t < 0.45 else 1.25 * (1 - (t - 0.45) / 0.56)
        order = sorted(puffs, key=lambda p: p[1], reverse=True)
        for x, y, r, s, shade in order:
            px = x * reach * (0.25 + 0.5 * grow)
            py = -reach * (0.25 + (0.25 + 0.55 * y) * grow + 0.75 * t)
            radius = reach * r * (0.32 + 0.24 * grow)
            ramp = SOOT if t < 0.35 else SMOKE
            if y < -0.25:
                ramp = EARTH
            c.puff(px, py, radius, ramp, min(solid, 0.8) if ramp is EARTH else solid, shade + 0.25 * t - 0.05, s)
            heat = 1 - t / fire_until
            if heat > 0:            # still burning inside
                c.fire(px * 0.85, py + radius * 0.2, radius * (0.45 + 0.55 * heat), 0.15 + 0.75 * heat, s)
        flight = t * 1.9
        for x, up, colour, thick in pieces:
            px = x * reach * 1.9 * min(1.0, flight * 0.9 + 0.25)
            py = -reach * (0.2 + 2.4 * up * flight * (1 - flight / 1.25)) + abs(x) * 2
            if flight < 1.25 and py < 3:
                c.dot(px, py, colour)
                if thick and flight < 0.8:
                    c.dot(px, py + 1, colour)
        result.append(c.sprite())
    return result


def smoke(frames, seed):
    """One puff of a burning wreck: black, then grey, then gone."""
    rng = np.random.RandomState(seed)
    parts = [(rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(0, 6)) for _ in range(4)]
    result = []
    for frame in range(frames):
        t = frame / frames
        c = Canvas((41, 41), (20, 20), seed)
        for x, y, s in parts:
            spread = 1.0 + 3.2 * t
            c.puff(x * spread + 2.5 * t, y * spread * 0.8, 2.5 + 3.3 * t, SOOT if t < 0.3 else SMOKE if t < 0.7 else PALE, 1.2 * (1 - t) ** 0.8 + 0.05, 0.12 * t, s)
        result.append(c.sprite())
    return result


def flames(frames, seed):
    """Fire on a wreck, a loop."""
    rng = np.random.RandomState(seed)
    tongues = [(-7, 0.7), (-3.5, 1.0), (0.5, 1.25), (4, 0.95), (7.5, 0.6)]
    phases = rng.uniform(0, 2 * math.pi, (len(tongues), 2))
    result = []
    for frame in range(frames):
        c = Canvas((35, 35), (17, 27), seed + frame)
        for (x, high), (p, q) in zip(tongues, phases):
            a = 2 * math.pi * frame / frames
            height = high * (8.5 + 2.5 * math.sin(a + p))
            sway = 1.3 * math.sin(a + q)
            for z in range(int(height) + 1):
                k = z / height
                wide = 2.5 * (1 - k) ** 0.7 * (1 + 0.15 * math.sin(z * 1.3 + p))
                for i in range(-3, 4):
                    if abs(i) <= wide:
                        hot = 0.12 + 0.55 * k + 0.35 * abs(i) / 2.5 + (c.grain[z, i + 9 + int(x)] - 0.5) * 0.25
                        c.dot(x + i + sway * k * k, -4 - z + abs(x) * 0.12, FIRE[int(np.clip(hot, 0, 0.95) * len(FIRE))])
        for i in range(3):          # sparks above the fire
            up = (frame / frames + i / 3) % 1.0
            c.dot(rng.uniform(-6, 6), -13 - 8 * up, 187 if up < 0.6 else 185)
        result.append(c.sprite())
    return result


def muzzle_smoke(frames, seed):
    """The gun of a tank: a flash, then a cloud."""
    result = []
    for frame in range(frames):
        t = frame / (frames - 1)
        c = Canvas((25, 25), (12, 14), seed)
        if frame < 2:
            c.fire(0, 0, [4.2, 3.0][frame], [1.0, 0.7][frame], 1)
            if frame == 0:
                for dx, dy in ((5, 0), (-5, 0), (0, -5), (0, 4), (4, -3), (-4, -3), (4, 3), (-4, 3)):
                    c.dot(dx, dy, 188)
        else:
            for x, y, s in ((-1, 0.3, 1), (1, -0.4, 4), (0, -1, 2)):
                c.puff(x * (1 + 2 * t), y * (1 + 2 * t) - 3 * t, 2.2 + 1.9 * t, PALE, 1.35 * (1.05 - t) + 0.15, 0.1, s)
        result.append(c.sprite())
    return result


def scorch(rx, seed):
    """Burnt earth where a shell went off: a dark ring of thrown up earth that frays into the grass."""
    rng = np.random.RandomState(seed)
    size = (int(rx * 3.2) | 1, int(rx * 1.8) | 1)
    c = Canvas(size, (size[0] // 2, size[1] // 2), seed)
    a = np.arctan2(c.gy * 2.0, c.gx)
    rag = 1 + 0.08 * np.sin(3 * a + seed) + 0.07 * np.sin(5 * a + 2 * seed) + 0.07 * np.sin(9 * a + seed)
    d = np.hypot(c.gx, c.gy * 2.0) / rx / rag
    level = c.grain
    c.image[(d < 1.35) & (level < 1.6 - 1.25 * d)] = 105
    c.image[(d < 1.05) & (level < 0.3)] = 106
    c.image[(d < 0.95) & (level > 0.45)] = 104
    c.image[(d < 0.62)] = 104
    c.image[(d < 0.62) & (level > 0.55)] = 1
    c.image[(d < 0.42)] = 1
    c.image[(d < 0.42) & (level > 0.7)] = 104
    lit = (d > 0.45) & (d < 0.8) & (c.gy < 0) & (level > 0.4)      # the far rim catches the sun
    c.image[lit] = np.where(level[lit] > 0.75, 108, 106)
    for _ in range(int(rx)):        # clods around it
        b, k = rng.uniform(0, 2 * math.pi), rng.uniform(1.15, 1.5)
        c.dot(k * rx * math.cos(b), k * rx * math.sin(b) / 2, [105, 106, 107][rng.randint(3)])
    return c.sprite()


def _rows(rows, colours, x, y):
    return [[colours.get(ch, 0) for ch in row] for row in rows], x, y


def dust(frame):
    """A bullet throws up earth."""
    rows = [
        ['..X..',
         '.XO..',
         '.OXO.'],
        ['.X.x.',
         '..X..',
         '.XOX.',
         'XOOXO'],
        ['x...X..',
         '..x.x..',
         '.xXxX.x',
         '..XOXx.',
         '.XxOXx.'],
        ['.x...x.',
         '...x...',
         'x.x..x.',
         '..x.x..'],
    ][frame]
    return _rows(rows, {'x': DUST[4], 'X': DUST[2], 'O': EARTH[2]}, -(len(rows[0]) // 2), 1 - len(rows))


def spark(frame):
    """A bullet hits stone or steel."""
    rows = [
        ['.Y.',
         'YWY',
         '.Y.'],
        ['Y...O',
         '.YWY.',
         '..Ys.',
         '.Y..O'],
        ['O..s..O',
         '..s....',
         '...sS..',
         '..s....',
         'O.....O'],
    ][frame]
    return _rows(rows, {'Y': 190, 'W': 69, 'O': 187, 's': 8, 'S': 6}, -(len(rows[0]) // 2), -8)


def blood_spurt(frame):
    rows = [
        ['.X.',
         'XXO',
         '.O.'],
        ['X..X.',
         '.XX.X',
         '..OX.',
         '.X..O'],
        ['.X...X.',
         '.......',
         'X..X..O',
         '..O..X.',
         '.X...O.'],
    ][frame]
    return _rows(rows, {'X': BLOOD, 'O': BLOOD_DARK}, -(len(rows[0]) // 2), -8)


def blood_pool(variant):
    shapes = [
        ['...OXXO....',
         '.OXXBBXXO..',
         'OXXBBBBXXO.',
         '.OXXBBXXO.O',
         '...OXXO....'],
        ['O...OXO...',
         '..OXXXXO..',
         '.OXBBBXXXO',
         'OXXBBXXO..',
         '..OXXO..O.'],
        ['.OXO..OO...',
         'OXXXOXXXO..',
         '.OXBBBBXXO.',
         '..OXXBXXO..',
         '.O..OXO...O'],
        ['....OO....',
         '..OXXXXO..',
         'O.OXBBXXO.',
         '.OXXXBXXO.',
         '...OXXO...'],
    ]
    rows = shapes[variant]
    return _rows(rows, {'X': BLOOD_DARK, 'O': BLOOD, 'B': BLOOD_BLACK}, -(len(rows[0]) // 2), -(len(rows) // 2))


def draw_effects():
    """The effects that follow the icons in rts.grf."""
    sprites = explosion(14, 11, 7, [104, 105, 106, 107, 108], 0.42, True)
    sprites += explosion(20, 19, 23, [1, 2, 3, 104, 105, 187, 186], 0.60, False)
    sprites += smoke(8, 5)
    sprites += flames(6, 11)
    sprites += muzzle_smoke(6, 3)
    sprites += [scorch(rx, seed) for rx, seed in ((8, 1), (9, 2), (7, 5), (15, 4), (16, 9))]
    return sprites
