#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: a small renderer that turns models made of flat faces into sprites that look like
the original graphics of the game: the light comes from the right, surfaces have a grain, outer
edges are lit, inner edges are dark, and every surface uses one ramp of the palette.

Model coordinates are world pixels: f = forward, r = right, z = up. A tile is 16 x 16 world pixels.
A face is (material, corners). The materials are in MATERIALS.
"""

import math

import numpy as np

# Forward vector of each OpenTTD direction (N, NE, E, SE, S, SW, W, NW) in world coordinates.
_D = math.sqrt(0.5)
FORWARD = [(-_D, -_D), (-1, 0), (-_D, _D), (0, 1), (_D, _D), (1, 0), (_D, -_D), (0, -1)]

VIEW = np.array([1.0, 1.0, 2.0])                    # towards the camera
LIGHT = np.array([0.30, 0.66, 0.69])                # towards the sun: the walls on the right side of the screen are bright
LIGHT /= np.linalg.norm(LIGHT)
AMBIENT = 0.24
SHADOW = 0.35                                       # part of the sunlight that reaches a shadow

SUPER = 6                                           # subpixels per pixel, in both directions
SHADOW_SCALE = 6                                    # texels per world pixel in the shadow map


class Material:
    """
    ramp: palette indices from dark to light. grain: strength of the noise, in steps of the ramp.
    texture: function (f, r, z, normal) -> change of the brightness (1 = the whole ramp).
    edge: how much the outer edges are lit, in steps of the ramp.
    """
    def __init__(self, ramp, grain=0.5, texture=None, edge=1.0):
        self.ramp, self.grain, self.texture, self.edge = ramp, grain, texture, edge


def _along(f, r, z, n):
    """Horizontal coordinate along a wall."""
    return r if abs(n[0]) > abs(n[1]) else f


def _brick(f, r, z, n):
    if abs(n[2]) > 0.7:
        return np.zeros_like(z)
    course = np.floor(z / 1.5)
    joint = np.mod(_along(f, r, z, n) + course * 1.3, 2.6) < 0.5
    return -0.07 * (np.mod(course, 2) == 0) - 0.07 * joint


def _corrugated(axis, period):
    def texture(f, r, z, n):
        u = np.mod(f if axis == 'f' else r, period) / period
        return np.where(u < 0.5, 0.09, -0.12)
    return texture


def _planks(f, r, z, n):
    u = _along(f, r, z, n) if abs(n[2]) < 0.7 else r
    board = np.floor(u / 1.5)
    return np.where(np.mod(u, 1.5) < 0.4, -0.2, 0.0) + 0.1 * np.mod(board * 7, 3) / 3


def _siding(f, r, z, n):
    """Boards that lie on their side."""
    return np.where(np.mod(z, 2) < 0.7, -0.16, 0.04) if abs(n[2]) < 0.7 else np.zeros_like(z)


def _stains(f, r, z, n):
    """Soft patches on concrete and earth."""
    return 0.07 * np.sin(f * 0.9 + 1.3 * np.sin(r * 0.55)) * np.sin(r * 0.8 + 1.7 * np.sin(f * 0.4 + 2)) - 0.05 * np.exp(-z / 1.5) * (abs(n[2]) < 0.7)


def _ground(f, r, z, n):
    return 0.10 * np.sin(f * 0.7 + 1.9 * np.sin(r * 0.35)) * np.sin(r * 0.6 + 1.7 * np.sin(f * 0.3 + 2))


def _slabs(f, r, z, n):
    """Slabs of concrete on the ground."""
    joint = (np.mod(f, 8) < 0.5) | (np.mod(r, 8) < 0.5)
    return np.where(joint, -0.16, 0) + _ground(f, r, z, n) * 0.6


def _treads(f, r, z, n):
    """Links of a caterpillar track."""
    return np.where(np.mod(f + 0.4, 1.7) < 0.75, -0.3, 0.12)


def _grille(f, r, z, n):
    return np.where(np.mod(f, 1.1) < 0.55, -0.35, 0.15)


CC = [198, 199, 200, 201, 202, 203, 204, 205]       # company colours

MATERIALS = {
    # Vehicles
    'paint': Material([198, 199, 199, 200, 201, 202, 203], 0.15, None, 1.1),            # hulls
    'light': Material([199, 200, 201, 202, 203, 204], 0.12, None, 1.0),                 # turrets: lighter, to stand out from the hull
    'ring': Material([198, 198, 199], 0, None, 0),                                      # the hull in the shadow of the turret
    'dull': Material([24, 24, 25, 26, 27, 91, 28], 0.2),
    'track': Material([1, 1, 2, 3, 4, 5, 6], 0.1, _treads, 0),
    'wheel': Material([1, 3, 5, 6, 7, 8], 0.1, None, 0.5),
    'rubber': Material([1, 1, 1, 2, 2, 3], 0, None, 0),
    'steel': Material([2, 3, 5, 7, 9, 11], 0.1),
    'gun': Material([1, 2, 3, 4, 6, 8], 0.1),
    'grille': Material([1, 2, 3, 4, 5, 6], 0, _grille, 0),
    'inside': Material([104, 105, 106, 107], 0.2, None, 0),
    'tarp': Material([25, 26, 27, 27, 28, 28, 29], 0.3),
    'box': Material([105, 106, 107, 108, 109, 110], 0.2),
    'cloth': Material([88, 89, 90, 91, 92], 0.2),
    'skin': Material([114, 115, 117, 118], 0, None, 0),
    'lamp': Material([9, 11, 58, 59], 0, None, 0),
    'burnt': Material([1, 1, 2, 3, 4, 5], 0.8, None, 0.8),
    'rust': Material([1, 70, 104, 112, 113, 114], 0.9, None, 0.8),
    # Buildings
    'roof': Material([198, 199, 199, 200, 201, 202, 203], 0.35, _corrugated('r', 2.0), 1.2),
    'cloth_cc': Material([199, 200, 201, 202, 203, 204], 0.25, None, 1),
    'flag': Material([199, 201, 202, 203, 204, 205], 0.5, None, 0),
    'gate': Material([198, 198, 199, 200, 201, 202], 0.3, _planks, 0),
    'slate': Material([1, 2, 3, 4, 5, 6, 7], 0.7, _corrugated('f', 2.0), 1.5),
    'brick': Material([70, 71, 72, 73, 74, 75, 76, 77], 0.8, _brick, 1.3),
    'plaster': Material([53, 104, 33, 34, 56, 57, 58, 59], 0.7, _siding, 1.2),
    'trim': Material([4, 6, 7, 9, 10, 12], 0.5, None, 0.5),
    'concrete': Material([2, 3, 4, 5, 6, 7, 8, 9], 0.9, _stains, 0.9),
    'yard': Material([3, 4, 5, 6, 7, 8, 9], 0.9, _slabs, 0),
    'gravel': Material([2, 3, 4, 5, 6, 7, 8], 1.4, _ground, 0),
    'earth': Material([104, 112, 105, 113, 113, 107, 114], 1.1, _ground, 0),
    'pit': Material([1, 70, 104, 104, 112, 105], 0.8, None, 0),
    'turf': Material([80, 88, 81, 89, 82, 90, 83, 84], 1.3, _ground, 0.4),
    'sand': Material([104, 33, 34, 35, 36, 37], 0.6, None, 0.8),
    'wood': Material([53, 54, 60, 61, 62, 63, 109], 0.6, _planks, 1),
    'beam': Material([104, 106, 107, 109, 110, 111], 0.5, None, 0.5),
    'crate': Material([88, 24, 25, 26, 27, 28], 0.5, None, 1.2),
    'canvas': Material([25, 26, 27, 28, 28, 29, 30], 0.6, None, 1.2),
    'glass': Material([1, 128, 129, 130, 131, 133], 0.9, None, 0),
    'door': Material([1, 1, 2, 3, 4, 5], 0.4, _planks, 0),
    'dark': Material([1, 1, 1, 2], 0, None, 0),
    'white': Material([8, 10, 12, 13, 14, 15], 0.4, None, 0),
    'red': Material([180, 181, 182, 183], 0.2, None, 0),
}


def prism(material, polygon, r0, r1, top=None):
    """Extrude a side view: polygon = [(f, z), ...] from r0 to r1. top: material of the faces that look up."""
    faces = [(material, [(f, r, z) for f, z in polygon]) for r in (r0, r1)]
    for (f0, z0), (f1, z1) in zip(polygon, polygon[1:] + polygon[:1]):
        flat = abs(z1 - z0) < abs(f1 - f0)
        faces.append((top if top and flat else material, [(f0, r0, z0), (f1, r0, z1), (f1, r1, z1), (f0, r1, z0)]))
    return faces


def box(material, f0, f1, r0, r1, z0, z1, taper=(0, 0, 0), top=None):
    """A box. taper = (front, rear, sides): how much the top is smaller than the bottom. top: material of the top."""
    tf, tb, ts = taper
    lower = [(f0, r0, z0), (f1, r0, z0), (f1, r1, z0), (f0, r1, z0)]
    upper = [(f0 + tb, r0 + ts, z1), (f1 - tf, r0 + ts, z1), (f1 - tf, r1 - ts, z1), (f0 + tb, r1 - ts, z1)]
    faces = [(top or material, upper), (material, lower[::-1])]
    for i in range(4):
        j = (i + 1) % 4
        faces.append((material, [lower[i], lower[j], upper[j], upper[i]]))
    return faces


def loft(material, outline, z0, z1, scale=1.0, shift=0.0, top=None):
    """A solid with the outline [(f, r), ...] at z0 and a smaller copy of it at z1."""
    lower = [(f, r, z0) for f, r in outline]
    upper = [(f * scale + shift, r * scale, z1) for f, r in outline]
    faces = [(top or material, upper), (material, lower[::-1])]
    for i in range(len(outline)):
        j = (i + 1) % len(outline)
        faces.append((material, [lower[i], lower[j], upper[j], upper[i]]))
    return faces


def circle(f, r, radius, n=10, squash=1.0):
    return [(f + radius * math.cos(2 * math.pi * (i + 0.5) / n), r + squash * radius * math.sin(2 * math.pi * (i + 0.5) / n)) for i in range(n)]


def cylinder(material, axis, centre, radius, a0, a1, n=10, end=None):
    """A cylinder along 'f', 'r' or 'z'. centre: the other two coordinates. end: material of the ends."""
    ring = circle(centre[0], centre[1], radius, n)

    def point(u, v, a):
        return {'f': (a, u, v), 'r': (u, a, v), 'z': (u, v, a)}[axis]
    faces = [(end or material, [point(u, v, a) for u, v in ring]) for a in (a0, a1)]
    for i in range(n):
        p, q = ring[i], ring[(i + 1) % n]
        faces.append((material, [point(*p, a0), point(*q, a0), point(*q, a1), point(*p, a1)]))
    return faces


def moved(faces, df=0, dr=0, dz=0):
    return [(m, [(f + df, r + dr, z + dz) for f, r, z in face]) for m, face in faces]


def turned(faces, degrees):
    """The faces turned around the vertical axis."""
    a = math.radians(degrees)
    c, s = math.cos(a), math.sin(a)
    return [(m, [(f * c - r * s, f * s + r * c, z) for f, r, z in face]) for m, face in faces]


def _raster(faces, project, away, w, h):
    """Find the nearest face for each cell of a w x h grid. Returns (face number or -1, depth)."""
    nearest = np.full((h, w), -1, dtype=np.int32)
    depth = np.full((h, w), -1e9)
    for number, (points, normal) in enumerate(faces):
        slope = normal @ away
        if abs(slope) < 1e-6:
            continue
        uv = [project(p) for p in points]
        area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(uv, uv[1:] + uv[:1]))
        if abs(area) < 1e-9:
            continue
        x0 = max(0, math.floor(min(p[0] for p in uv)))
        x1 = min(w, math.ceil(max(p[0] for p in uv)) + 1)
        y0 = max(0, math.floor(min(p[1] for p in uv)))
        y1 = min(h, math.ceil(max(p[1] for p in uv)) + 1)
        if x0 >= x1 or y0 >= y1:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
        inside = np.ones(gx.shape, dtype=bool)
        for a, b in zip(uv, uv[1:] + uv[:1]):
            inside &= ((b[0] - a[0]) * (gy - a[1]) - (b[1] - a[1]) * (gx - a[0])) * area >= 0
        # The depth is a linear function on the plane of the face: solve it from three corners.
        base = uv[0]
        best = max(((i, j) for i in range(1, len(uv)) for j in range(i + 1, len(uv))),
                   key=lambda ij: abs((uv[ij[0]][0] - base[0]) * (uv[ij[1]][1] - base[1]) - (uv[ij[1]][0] - base[0]) * (uv[ij[0]][1] - base[1])))
        i, j = best
        m = np.array([[uv[i][0] - base[0], uv[i][1] - base[1]], [uv[j][0] - base[0], uv[j][1] - base[1]]])
        d0 = points[0] @ away
        du, dv = np.linalg.solve(m, np.array([points[i] @ away - d0, points[j] @ away - d0]))
        d = d0 + du * (gx - base[0]) + dv * (gy - base[1])
        view = (slice(y0, y1), slice(x0, x1))
        nearer = inside & (d > depth[view])
        depth[view][nearer] = d[nearer]
        nearest[view][nearer] = number
    return nearest, depth


def _noise(h, w, seed):
    """The grain of the surfaces, always the same for one sprite."""
    return np.random.RandomState(seed).uniform(-0.5, 0.5, (h, w))


def render(faces, direction, size, origin, seed=1, coverage=0.45):
    """
    Draw the faces. size: canvas in pixels. origin: pixel of the ground point.
    Returns rows of palette indices, 0 = transparent.
    """
    fx, fy = FORWARD[direction]
    rx, ry = -fy, fx                                # right of the forward direction, seen from above with y to the right of x
    names = [m for m, _ in faces]
    local = [np.array(face, dtype=float) for _, face in faces]
    world, flat_normals = [], []
    for pts in local:
        p = np.stack([pts[:, 0] * fx + pts[:, 1] * rx, pts[:, 0] * fy + pts[:, 1] * ry, pts[:, 2]], axis=1)
        n = np.zeros(3)
        for i in range(len(p)):                     # Newell's method: also right for faces with many corners
            n += np.cross(p[i] - p[0], p[(i + 1) % len(p)] - p[0])
        length = np.linalg.norm(n)
        n = n / length if length > 1e-9 else np.array([0.0, 0.0, 1.0])
        world.append(p)
        flat_normals.append(-n if n @ VIEW < 0 else n)
    local_normals = [np.array([n[0] * fx + n[1] * fy, n[0] * rx + n[1] * ry, n[2]]) for n in flat_normals]

    w, h = size[0] * SUPER, size[1] * SUPER
    planes = list(zip(world, flat_normals))
    face, depth = _raster(planes, lambda p: (((p[1] - p[0]) * 2 + origin[0]) * SUPER, (p[0] + p[1] - p[2] + origin[1]) * SUPER), VIEW / 6, w, h)
    solid = face >= 0

    # World position of each subpixel: start on the ground and move towards the camera.
    gx, gy = np.meshgrid((np.arange(w) + 0.5) / SUPER - origin[0], (np.arange(h) + 0.5) / SUPER - origin[1])
    ground = np.stack([(gy - gx / 2) / 2, (gy + gx / 2) / 2, np.zeros_like(gx)], axis=-1)
    t = depth - ground @ VIEW / 6
    pos = ground + t[..., None] * VIEW

    # Shadow map: the same faces seen from the sun.
    side = np.cross(LIGHT, (0, 0, 1.0))
    side /= np.linalg.norm(side)
    up = np.cross(side, LIGHT)
    every = np.concatenate(world)
    u0, v0 = (every @ side).min() - 1, (every @ up).min() - 1
    sw = math.ceil(((every @ side).max() - u0 + 1) * SHADOW_SCALE)
    sh = math.ceil(((every @ up).max() - v0 + 1) * SHADOW_SCALE)
    _, sun = _raster(planes, lambda p: ((p @ side - u0) * SHADOW_SCALE, (p @ up - v0) * SHADOW_SCALE), LIGHT, sw, sh)

    normal = np.zeros((h, w, 3))
    normal[solid] = np.array(flat_normals)[face[solid]]
    lifted = pos + normal * 0.25
    su = np.clip(((lifted @ side - u0) * SHADOW_SCALE).astype(int), 0, sw - 1)
    sv = np.clip(((lifted @ up - v0) * SHADOW_SCALE).astype(int), 0, sh - 1)
    lit = np.where(solid & (lifted @ LIGHT < sun[sv, su] - 0.35), SHADOW, 1.0)
    bright = AMBIENT + (1 - AMBIENT) * np.clip(normal @ LIGHT, 0, 1) * lit

    ids = {name: i for i, name in enumerate(sorted(set(names)))}
    material = np.full((h, w), -1, dtype=np.int32)
    material[solid] = np.array([ids[m] for m in names])[face[solid]]
    lf = pos[..., 0] * fx + pos[..., 1] * fy
    lr = pos[..., 0] * rx + pos[..., 1] * ry
    for number in np.unique(face[solid]):
        texture = MATERIALS[names[number]].texture
        if texture is not None:
            here = face == number
            bright[here] += texture(lf[here], lr[here], pos[..., 2][here], local_normals[number])

    # One pixel from SUPER x SUPER subpixels: the most common material, with its mean brightness.
    pw, ph = size
    cells = lambda a: a.reshape(ph, SUPER, pw, SUPER, *a.shape[2:]).swapaxes(1, 2).reshape(ph, pw, SUPER * SUPER, *a.shape[2:])
    cm, cb, cn, cp = cells(material), cells(bright), cells(normal), cells(pos)
    counts = np.stack([(cm == i).sum(axis=2) for i in range(len(ids))], axis=-1)
    chosen = counts.argmax(axis=-1)
    filled = counts.sum(axis=-1) >= SUPER * SUPER * coverage
    mine = cm == chosen[..., None]
    total = np.maximum(mine.sum(axis=2), 1)
    level = (cb * mine).sum(axis=2) / total
    pn = (cn * mine[..., None]).sum(axis=2) / total[..., None]
    pp = (cp * mine[..., None]).sum(axis=2) / total[..., None]

    # Light on the outer edges, dark in the inner edges and behind something that stands in front.
    edge = np.zeros((ph, pw))
    for dy, dx in ((0, 1), (1, 0)):
        a = (slice(0, ph - dy), slice(0, pw - dx))
        b = (slice(dy, ph), slice(dx, pw))
        both = filled[a] & filled[b]
        step = pp[b] - pp[a]
        turn = (pn[a] * pn[b]).sum(axis=-1) < 0.9
        ahead_a = (step * pn[a]).sum(axis=-1)       # > 0: b stands in front of the surface of a
        ahead_b = -(step * pn[b]).sum(axis=-1)
        jump = np.abs((step * VIEW).sum(axis=-1)) / 6
        near = jump < 0.8
        outer = both & turn & near & (ahead_a < 0.1) & (ahead_b < 0.1)
        brighter_a = level[a] >= level[b]
        edge[a] = np.where(outer & brighter_a, np.maximum(edge[a], 1), edge[a])
        edge[b] = np.where(outer & ~brighter_a, np.maximum(edge[b], 1), edge[b])
        inner = both & turn & near & (ahead_a > 0.1) & (ahead_b > 0.1)
        edge[a] = np.where(inner, -0.8, edge[a])
        closer_b = (step * VIEW).sum(axis=-1) > 0
        edge[a] = np.where(both & ~near & closer_b, -1.0, edge[a])
        edge[b] = np.where(both & ~near & ~closer_b, -1.0, edge[b])

    grain = _noise(ph, pw, seed)
    image = [[0] * pw for _ in range(ph)]
    order = sorted(set(names))
    for y, x in zip(*np.nonzero(filled)):
        m = MATERIALS[order[chosen[y, x]]]
        value = level[y, x] * len(m.ramp) + grain[y, x] * 2 * m.grain
        value += edge[y, x] * (m.edge if edge[y, x] > 0 else 1.0)
        image[y][x] = m.ramp[min(len(m.ramp) - 1, max(0, int(value)))]
    return image


def crop(img, origin):
    """Cut off the empty border. Returns (rows, xrel, yrel)."""
    ys = [y for y, row in enumerate(img) if any(row)]
    xs = [x for x in range(len(img[0])) if any(row[x] for row in img)]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    return [row[x0:x1 + 1] for row in img[y0:y1 + 1]], x0 - origin[0], y0 - origin[1]
