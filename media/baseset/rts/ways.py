#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: sprites of destroyed roads, railways and bridges. Writes ../rts_ways.grf, sprites/ways.png and ways.nfo.
Run it after changing something, and commit the results. Needs python3-numpy, python3-pil and grfcodec.
The order of the sprites is the order of RtsRuinSprite in src/rts/rts_sprites.h.
"""

import math
import os
import shutil
import subprocess
import tempfile

import numpy as np
from PIL import Image

from make_placeholders import PAL
from model import box, crop, moved, render, turned

HERE = os.path.dirname(os.path.abspath(__file__))

NE, NW = 1, 7                                       # directions of the tracks along X and along Y
SIZE, ORIGIN = (90, 60), (45, 34)


def crater(seed, radius, depth=2.6, rim=1.5):
    """A hole with a wall of earth around it. The sides are flat enough to see all of the hole from above."""
    rnd = np.random.RandomState(seed)
    n = 14
    angle = [2 * math.pi * i / n for i in range(n)]
    rough = [rnd.uniform(0.82, 1.15) for _ in range(n)]

    def ring(scale, z):
        return [(math.cos(a) * radius * scale * k, math.sin(a) * radius * scale * k, z * (0.7 + 0.6 * abs(math.sin(3 * a + seed)) if z > 0 else 1)) for a, k in zip(angle, rough)]
    rings = [('earth', ring(1.45, 0)), ('earth', ring(1.0, rim)), ('pit', ring(0.72, -depth * 0.5)), ('pit', ring(0.35, -depth))]
    faces = []
    for (_, outer), (material, inner) in zip(rings, rings[1:]):
        for i in range(n):
            j = (i + 1) % n
            faces.append((material, [outer[i], outer[j], inner[j]]))
            faces.append((material, [outer[i], inner[j], inner[i]]))
    faces.append(('pit', rings[-1][1]))
    return faces


def lumps(seed, count, near, far, material, size=(0.5, 1.2)):
    """Blocks scattered around the middle."""
    rnd = np.random.RandomState(seed)
    faces = []
    for _ in range(count):
        a, d, s = rnd.uniform(0, 2 * math.pi), rnd.uniform(near, far), rnd.uniform(*size)
        faces += moved(turned(box(material, -s, s, -s * 0.7, s * 0.7, 0, s * 1.1, (0.2 * s, 0.2 * s, 0.2 * s)), rnd.uniform(0, 90)), math.cos(a) * d, math.sin(a) * d)
    return faces


def bent_rail(side, end, height, sideways):
    """A rail that is torn off and bends up and to the side, from the edge of the tile to the crater."""
    faces = []
    points = [(end * 8.0, side * 2.3, 0.3), (end * 6.0, side * 2.3, 0.4), (end * 4.4, side * 2.5 + sideways * 0.3, 0.3 + height * 0.35), (end * 3.0, side * 2.6 + sideways, 0.3 + height)]
    half = 0.42
    for (f0, r0, z0), (f1, r1, z1) in zip(points, points[1:]):
        faces.append(('steel', [(f0, r0 - half, z0 + half), (f1, r1 - half, z1 + half), (f1, r1 + half, z1 + half), (f0, r0 + half, z0 + half)]))
        for k in (-half, half):
            faces.append(('rust', [(f0, r0 + k, z0 - half), (f1, r1 + k, z1 - half), (f1, r1 + k, z1 + half), (f0, r0 + k, z0 + half)]))
    return faces


def sleeper(f, r, z, degrees):
    return moved(turned(box('beam', -0.6, 0.6, -2.6, 2.6, 0, 0.7), degrees), f, r, z)


def rail_crater(seed):
    faces = crater(seed, 4.4)
    faces += bent_rail(-1, -1, 3.2, -1.2) + bent_rail(1, -1, 1.6, 0.8) + bent_rail(-1, 1, 1.4, -0.6) + bent_rail(1, 1, 3.8, 1.5)
    faces += sleeper(5.4, 2.6, 0.5, 35) + sleeper(-4.8, -4.2, 0.6, -50) + sleeper(0.6, 5.6, 0.2, 80)
    return faces + lumps(seed + 1, 8, 5.2, 7.2, 'gravel', (0.4, 0.8))


def beam(material, f, r, z, length, degrees, tilt, width=0.7):
    """A straight piece that leans: one end is higher by tilt."""
    faces = []
    for m, face in box(material, -length / 2, length / 2, -width, width, 0, 1.3):
        faces.append((m, [(x, y, h + tilt * (x / length + 0.5)) for x, y, h in face]))
    return moved(turned(faces, degrees), f, r, z)


def rubble(seed):
    faces = lumps(seed, 13, 1.0, 5.6, 'concrete', (0.8, 1.9))
    faces += beam('rust', 0.5, -1.0, 0.8, 10, 25, 5) + beam('steel', -1.5, 2.0, 0.6, 9, 100, 3) + beam('beam', 2.6, 1.6, 0.4, 7, -40, 2.4, 1.1)
    return faces


def debris(variant):
    """What still looks out of the water: every span of a bridge falls in another way."""
    if variant == 0:
        faces = beam('rust', -1.0, -1.5, -0.4, 9, 20, 4.5) + beam('beam', 2.8, 2.4, 0, 7, 70, 0.3, 1.2) + beam('beam', -3.6, 3.4, 0, 6, 130, 0.2, 1.0)
        return faces + beam('steel', 1.6, -4.0, -0.4, 6, 110, 3.2) + lumps(34, 4, 1.0, 4.0, 'concrete', (0.8, 1.5))
    if variant == 1:
        faces = beam('beam', -1.5, 1.0, 0, 8, 15, 0.4, 1.4) + beam('rust', 2.5, -2.0, -0.4, 5, 95, 2.6)
        return faces + lumps(41, 3, 2.0, 4.5, 'concrete', (0.7, 1.3))
    faces = beam('steel', 0.5, 1.5, -0.4, 10, 150, 2.2) + beam('beam', -2.5, -3.0, 0, 5, 60, 0.2, 1.1) + beam('rust', 3.4, 2.6, -0.4, 5, 35, 4.0)
    return faces + lumps(52, 5, 0.5, 3.5, 'concrete', (0.8, 1.6))


def main():
    models = [
        (crater(3, 5.0) + lumps(5, 9, 5.8, 7.4, 'concrete', (0.4, 1.0)), NE),
        (rail_crater(8), NE),
        (rail_crater(11), NW),
        (rubble(21), NE),
        (debris(0), NE),
        (debris(1), NE),
        (debris(2), NE),
    ]
    sprites = [crop(render(faces, direction, SIZE, ORIGIN, seed=70 + i, coverage=0.5), ORIGIN) for i, (faces, direction) in enumerate(models)]

    cell_w, cell_h = 92, 62
    sheet = Image.new('P', (cell_w * len(sprites), cell_h), 0)
    sheet.putpalette([c for rgb in PAL for c in rgb])
    nfo_lines = [
        '// OpenTTD RTS sprites of destroyed ways. Generated by ways.py, do not edit.',
        '// (Info version 32)',
        '// Format: spritenum imagefile depth xpos ypos xsize ysize xrel yrel zoom flags',
        '    0 * 4\t 00 00 00 00',
    ]
    for i, (rows, xrel, yrel) in enumerate(sprites):
        w, h = len(rows[0]), len(rows)
        assert w < cell_w - 1 and h < cell_h - 1, (i, w, h)
        for y, row in enumerate(rows):
            for x, colour in enumerate(row):
                sheet.putpixel((i * cell_w + 1 + x, 1 + y), colour)
        nfo_lines.append(f'    {i + 1} sprites/ways.png 8bpp {i * cell_w + 1} 1 {w} {h} {xrel} {yrel} normal')

    sheet.save(os.path.join(HERE, 'sprites', 'ways.png'))
    with open(os.path.join(HERE, 'ways.nfo'), 'w') as f:
        f.write('\n'.join(nfo_lines) + '\n')

    with tempfile.TemporaryDirectory() as tmp:
        os.makedirs(os.path.join(tmp, 'sprites'))
        shutil.copy(os.path.join(HERE, 'ways.nfo'), os.path.join(tmp, 'sprites', 'rts_ways.nfo'))
        shutil.copy(os.path.join(HERE, 'sprites', 'ways.png'), os.path.join(tmp, 'sprites', 'ways.png'))
        subprocess.run(['grfcodec', '-e', '-f', '-p', '1', 'rts_ways.grf'], cwd=tmp, check=True)
        shutil.copy(os.path.join(tmp, 'rts_ways.grf'), os.path.join(HERE, '..', 'rts_ways.grf'))


if __name__ == '__main__':
    main()
