#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: pictures of the military vehicles.

Every vehicle is a small model (see model.py), drawn for the 8 directions. The hull and the
turret are separate sprites, so the turret can turn; the guns have a second picture instead. Used by make_placeholders.py.

Model coordinates: f = forward, r = right, z = up, (0, 0, 0) on the ground in the middle of the
vehicle. The length of the barrels must match RtsVehicleInfo::barrel.
"""

import math

from model import box, circle, crop, cylinder, loft, moved, prism, render, turned

SIZE = (52, 42)                 # canvas in pixels
ORIGIN = (26, 28)               # pixel of the ground point


def both(make):
    """The same part on the left and on the right side: make(inner, outer) gets the distances with a sign."""
    return make(-1) + make(1)


def track(f0, f1, inner, outer, height, wheels, radius):
    """A caterpillar track with its road wheels."""
    def part(s):
        a, b = sorted((s * inner, s * outer))
        bend = height * 0.45
        side = [(f0 + bend, 0), (f1 - bend, 0), (f1, bend), (f1 - 0.3, height - 0.6), (f1 - 1.2, height), (f0 + 1.0, height), (f0, height - 0.8), (f0 + 0.1, bend)]
        faces = prism('track', side, a, b)
        step = (f1 - f0 - 2 * bend) / (wheels - 1)
        for i in range(wheels):
            f = f0 + bend + i * step
            faces += cylinder('wheel', 'r', (f, radius + 0.35), radius, s * outer, s * (outer + 0.15), 8)
        return faces
    return both(part)


def wheel(f, r, s, radius=1.5, width=1.0):
    return cylinder('rubber', 'r', (f, radius), radius, s * (r - width), s * r, 10) + cylinder('wheel', 'r', (f, radius), radius * 0.55, s * r, s * (r + 0.12), 8)


def tank_hull():
    faces = track(-6.4, 6.4, 2.3, 4.1, 3.3, 5, 1.05)
    # Lower hull, and the upper hull with its sloped front and sides.
    faces += prism('dull', [(-6.0, 1.0), (5.0, 1.0), (6.2, 2.4), (5.4, 3.4), (-6.2, 3.4)], -2.3, 2.3)
    faces += box('dull', -6.3, 5.7, -4.2, 4.2, 3.3, 3.8, (0.3, 0, 0))
    faces += box('paint', -6.1, 5.4, -3.3, 3.3, 3.8, 5.2, (2.6, 0.5, 0.7))
    faces += [('dark', [(4.35, -1.9, 4.52), (3.55, -1.9, 4.98), (3.55, -0.7, 4.98), (4.35, -0.7, 4.52)])]    # hatch of the driver
    # Engine deck, tool boxes and fuel drums, spare links on the front.
    faces += box('grille', -5.4, -3.2, -1.9, 1.9, 5.2, 5.4)
    faces += box('box', -2.2, 1.0, 3.2, 4.1, 3.8, 4.6) + box('tarp', -4.8, -2.8, 3.1, 4.1, 3.8, 4.8)
    faces += box('steel', -3.0, 1.8, -4.1, -3.4, 3.8, 4.3)
    faces += both(lambda s: cylinder('tarp', 'r', (-6.5, 4.1), 0.8, s * 0.5, s * 2.9, 8))
    faces += box('track', 4.3, 4.9, -1.3, 0.5, 4.2, 5.0)
    faces += both(lambda s: box('lamp', 5.3, 5.9, s * 3.0 - 0.45, s * 3.0 + 0.45, 3.8, 4.6))
    # The ring of the turret: its shadow.
    faces += cylinder('ring', 'z', (0, 0), 3.5, 5.2, 5.3, 12)
    return faces


def tank_turret():
    outline = [(3.0, -1.2), (3.0, 1.2), (1.6, 2.5), (-1.4, 2.6), (-3.2, 1.5), (-3.2, -1.5), (-1.4, -2.6), (1.6, -2.5)]
    faces = loft('light', outline, 5.2, 7.6, 0.76, -0.25)
    faces += box('dull', -4.1, -2.7, -1.5, 1.5, 5.8, 7.0)                                  # basket
    faces += prism('dull', [(2.4, 5.6), (3.5, 5.8), (3.5, 6.9), (2.2, 7.2)], -1.0, 1.0)     # mantlet
    faces += cylinder('gun', 'f', (0, 6.4), 0.46, 3.2, 8.4, 8) + cylinder('gun', 'f', (0, 6.4), 0.68, 8.2, 9.5, 8, 'dark')
    faces += cylinder('light', 'z', (-0.9, 0.9), 0.95, 7.5, 8.3, 8, 'steel')                # cupola
    faces += box('dull', -1.5, 0.0, -1.5, -0.3, 7.6, 7.8)                                  # hatch
    return faces


def car_hull():
    faces = []
    for f in (-2.9, 3.0):
        faces += both(lambda s, f=f: wheel(f, 2.6, s))
    faces += prism('dull', [(-4.6, 1.4), (4.3, 1.4), (4.9, 2.4), (-4.9, 2.4)], -1.7, 1.7)
    faces += prism('paint', [(-4.9, 2.6), (4.9, 2.6), (4.7, 3.3), (2.7, 3.9), (1.5, 5.6), (-2.3, 5.6), (-3.2, 4.5), (-4.8, 4.1)], -1.9, 1.9)
    # Mudguards, slits of the driver, engine grille, spare wheel, cans.
    for f in (-2.9, 3.0):
        faces += both(lambda s, f=f: prism('dull', [(f - 1.9, 2.5), (f - 1.2, 3.4), (f + 1.2, 3.4), (f + 1.9, 2.5)], *sorted((s * 1.8, s * 2.7))))
    faces += both(lambda s: [('dark', [(2.45, s * 1.2, 4.35), (1.95, s * 1.2, 5.05), (1.95, s * 0.3, 5.05), (2.45, s * 0.3, 4.35)])])
    faces += box('grille', -4.6, -3.4, -1.3, 1.3, 4.3, 4.6)
    faces += both(lambda s: cylinder('rubber', 'r', (0.1, 3.4), 1.05, s * 1.9, s * 2.4, 8, 'wheel'))
    faces += both(lambda s: box('tarp', -1.9, -1.1, *sorted((s * 1.9, s * 2.5)), 2.6, 3.9))
    faces += both(lambda s: box('lamp', 4.6, 5.0, s * 1.4 - 0.4, s * 1.4 + 0.4, 2.9, 3.6))
    faces += cylinder('ring', 'z', (0, 0), 2.2, 5.6, 5.7, 10)
    return faces


def car_turret():
    faces = loft('light', circle(-0.1, 0, 1.9, 8), 5.6, 7.3, 0.74)
    faces += box('dull', 1.2, 2.1, -0.6, 0.6, 6.0, 6.9)
    faces += cylinder('gun', 'f', (0, 6.4), 0.36, 1.9, 5.5, 6)
    faces += cylinder('dull', 'z', (-0.4, 0), 0.7, 7.3, 7.6, 8)
    return faces


def apc_hull():
    faces = track(-6.0, -0.2, 2.2, 3.4, 2.9, 3, 0.95)
    faces += both(lambda s: wheel(4.3, 2.8, s, 1.6))
    faces += box('dull', -5.6, 5.6, -2.1, 2.1, 1.4, 2.8)
    # Bonnet with grille and mudguards.
    faces += prism('paint', [(1.9, 2.8), (5.7, 2.8), (5.9, 4.2), (5.2, 4.7), (1.9, 5.0)], -1.7, 1.7)
    faces += box('grille', 5.75, 6.0, -1.1, 1.1, 2.9, 4.1)
    faces += both(lambda s: prism('dull', [(2.4, 2.8), (3.1, 3.7), (5.3, 3.7), (6.0, 2.7)], *sorted((s * 1.7, s * 2.9))))
    faces += both(lambda s: box('lamp', 5.4, 5.9, s * 2.2 - 0.4, s * 2.2 + 0.4, 3.7, 4.5))
    # The open box for the soldiers: walls, floor and benches, the armoured windscreen.
    for s in (-1, 1):
        a, b = sorted((s * 2.6, s * 3.1))
        faces += box('dull', -6.0, 2.0, a, b, 2.8, 4.3) + box('paint', -6.0, 2.0, a, b, 4.3, 6.0)
        a, b = sorted((s * 1.5, s * 2.6))
        faces += box('box', -5.4, 0.2, a, b, 3.4, 4.6)
        faces += box('tarp', -5.0, -1.4, *sorted((s * 3.1, s * 3.5)), 3.4, 4.3)             # rolls on the sides
    faces += box('dull', -6.0, -5.5, -3.0, 3.0, 2.8, 4.2) + box('paint', -6.0, -5.5, -3.0, 3.0, 4.2, 5.8)
    faces += box('inside', -5.5, 1.6, -2.6, 2.6, 2.8, 3.4)
    faces += prism('paint', [(1.5, 2.8), (2.4, 2.8), (2.4, 5.2), (1.9, 6.4), (1.5, 6.4)], -2.9, 2.9)
    faces += both(lambda s: [('dark', [(2.42, s * 2.1, 5.2), (2.12, s * 2.1, 6.0), (2.12, s * 0.5, 6.0), (2.42, s * 0.5, 5.2)])])
    return faces


def apc_turret():
    faces = cylinder('steel', 'z', (0.6, 0), 0.4, 5.0, 6.4, 6)
    faces += box('dull', 0.7, 1.1, -1.4, 1.4, 5.9, 7.8)                                    # shield
    faces += cylinder('gun', 'f', (0, 6.9), 0.36, 0.0, 4.4, 6)
    faces += box('cloth', -1.5, -0.5, -0.7, 0.7, 4.6, 6.9, (0.1, 0.1, 0.1))                # gunner
    faces += cylinder('skin', 'z', (-0.9, 0), 0.5, 6.9, 7.3, 6) + loft('cloth', circle(-0.95, 0, 0.75, 8), 7.3, 8.1, 0.6)
    return faces


def crewman(f, r, height=3.6, lean=0.0, cap='cloth'):
    """A man in a vehicle: legs, a body that leans forward, a head with a helmet."""
    hip, neck = height * 0.45, height * 0.78
    faces = box('dull', f - 0.35, f + 0.35, r - 0.4, r + 0.4, 0, hip)
    body = box('light', f - 0.45, f + 0.45, r - 0.6, r + 0.6, hip, neck)
    faces += [(m, [(x + lean * (z - hip) / (neck - hip), y, z) for x, y, z in face]) for m, face in body]
    faces += cylinder('skin', 'z', (f + lean * 1.15, r), 0.38, neck, neck + 0.4, 6)
    faces += loft(cap, circle(f + lean * 1.2, r, 0.6, 8), neck + 0.4, height, 0.55)
    return faces


def howitzer(raised):
    """The towed gun: barrel, cradle, shield, two wheels and the split trail."""
    slope = math.tan(math.radians(raised))
    lift = lambda faces: [(m, [(f, r, z + max(-1.5, f) * slope) for f, r, z in face]) for m, face in faces]
    barrel = cylinder('gun', 'f', (0, 3.4), 0.5, -1.4, 5.8, 8) + cylinder('gun', 'f', (0, 3.4), 0.72, 5.6, 6.8, 8, 'dark')
    barrel += box('dull', -1.6, 3.2, -0.55, 0.55, 2.3, 3.0) + box('steel', -2.4, -1.2, -0.7, 0.7, 2.8, 4.1)
    faces = lift(barrel)
    faces += both(lambda s: wheel(0.0, 2.9, s, 1.75, 0.8))
    faces += box('dull', -0.4, 0.4, -2.1, 2.1, 1.4, 2.0)
    # The shield in the colour of the company, with a gap for the barrel.
    faces += both(lambda s: prism('light', [(0.7, 1.5), (1.0, 1.5), (0.5, 5.2), (0.2, 5.2)], *sorted((s * 0.75, s * 2.5))))
    return faces


def gun_travelling():
    """On the way. The game draws the soldiers of the crew around it."""
    faces = howitzer(3)
    faces += both(lambda s: box('dull', -5.6, 0.0, *sorted((s * 0.15, s * 0.75)), 1.1, 1.7))   # closed trail
    faces += box('steel', -6.2, -5.5, -0.6, 0.6, 0.9, 1.9)
    return faces


def gun_deployed():
    """Ready to fire: the trail spread, the barrel up, ammunition next to it. The game draws the crew."""
    faces = howitzer(24)
    for s in (-1, 1):
        leg = box('dull', -5.8, 0.0, -0.3, 0.3, 0.3, 0.9) + box('steel', -6.4, -5.7, -0.8, 0.8, 0.0, 1.1)
        faces += moved(turned(leg, -s * 24), 0, s * 0.8)
    faces += box('box', -4.2, -2.6, -5.4, -4.2, 0, 1.1) + box('box', -2.4, -1.0, -5.2, -4.2, 0, 1.0)      # ammunition
    return faces


def spg(raised):
    """The howitzer on tracks, in an armoured box that is open at the top."""
    slope = math.tan(math.radians(raised))
    faces = track(-6.4, 6.0, 2.3, 4.0, 3.1, 6, 0.95)
    faces += prism('dull', [(-6.2, 1.0), (4.8, 1.0), (6.0, 2.3), (5.0, 3.5), (-6.2, 3.5)], -2.3, 2.3)
    faces += box('dull', -6.3, 5.4, -4.1, 4.1, 3.1, 3.6, (0.3, 0, 0))
    faces += box('paint', 1.2, 5.0, -3.0, 3.0, 3.6, 4.6, (1.4, 0, 0.5))
    # The box around the gun: walls, floor.
    for s in (-1, 1):
        faces += prism('paint', [(-6.0, 3.6), (2.0, 3.6), (1.2, 7.0), (-4.6, 6.6), (-6.0, 6.2)], *sorted((s * 3.0, s * 3.5)))
        faces += box('tarp', -5.2, -3.2, *sorted((s * 3.5, s * 4.1)), 3.6, 4.6)
    faces += both(lambda s: prism('light', [(1.5, 3.6), (2.0, 3.6), (1.2, 7.0), (0.7, 7.0)], *sorted((s * 0.8, s * 3.5))))
    faces += box('light', -6.0, -5.5, -3.0, 3.0, 3.6, 5.8)
    faces += box('inside', -5.5, 1.4, -3.0, 3.0, 3.6, 3.9)
    faces += box('box', -5.3, -3.6, 1.2, 2.9, 3.9, 5.0)
    barrel = cylinder('gun', 'f', (0, 5.6), 0.55, -1.0, 7.0, 8) + cylinder('gun', 'f', (0, 5.6), 0.8, 6.8, 8.2, 8, 'dark')
    barrel += box('dull', 0.0, 3.4, -0.8, 0.8, 4.7, 6.3) + box('steel', -2.2, -0.6, -0.7, 0.7, 5.0, 6.3)
    faces += [(m, [(f, r, z + max(0, f) * slope) for f, r, z in face]) for m, face in barrel]
    # Two men behind the gun.
    faces += moved(crewman(-2.8, -1.6, 3.4), 0, 0, 3.6) + moved(crewman(-3.2, 0.9, 3.2), 0, 0, 3.6)
    faces += both(lambda s: box('lamp', 5.0, 5.6, s * 3.2 - 0.4, s * 3.2 + 0.4, 3.6, 4.3))
    return faces


def rail_wheels(spots, radius=1.15):
    """The wheels of a rail car behind its armour skirts, and the couplings."""
    faces = []
    for f in spots:
        faces += both(lambda s, f=f: cylinder('wheel', 'r', (f, radius), radius, *sorted((s * 1.8, s * 2.5)), 8, 'steel'))
    faces += box('dark', -4.0, 4.0, -0.35, 0.35, 1.3, 1.9)
    faces += box('dark', -3.6, 3.6, -2.2, 2.2, 1.2, 2.0)
    return faces


def skirt(f0, f1, side):
    """The lower armour that hides most of the wheels."""
    return both(lambda s: box('dull', f0, f1, *sorted((s * (side - 0.4), s * side)), 1.0, 2.6))


def train_engine():
    """The locomotive: a boiler in an armoured box, funnel and dome, the cab with slits behind."""
    faces = rail_wheels((-2.5, -0.8, 0.9, 2.6)) + skirt(-3.6, 3.7, 2.9)
    faces += box('dull', -3.8, 3.8, -2.9, 2.9, 2.6, 3.4)
    faces += box('paint', -1.6, 3.7, -2.3, 2.3, 3.4, 6.4, (0.5, 0, 0.8))                   # the box around the boiler
    faces += box('paint', -3.8, -1.4, -2.8, 2.8, 3.4, 7.8, (0.1, 0.1, 0.5), 'light')       # cab
    faces += cylinder('gun', 'z', (2.5, 0), 0.75, 6.3, 8.6, 8, 'dark')                     # funnel
    faces += loft('steel', circle(0.6, 0, 0.8, 8), 6.3, 7.4, 0.6)                          # dome
    faces += both(lambda s: [('dark', [(-3.2, s * 2.82, 5.8), (-2.0, s * 2.82, 5.8), (-2.0, s * 2.7, 6.3), (-3.2, s * 2.7, 6.3)])])
    faces += both(lambda s: box('lamp', 3.7, 4.0, s * 1.8 - 0.4, s * 1.8 + 0.4, 3.5, 4.2))
    return faces


def train_gun():
    """A low armoured car, open space for the turret with the howitzer in the middle."""
    faces = rail_wheels((-2.5, -1.0, 1.0, 2.5)) + skirt(-3.6, 3.6, 3.0)
    faces += box('dull', -3.8, 3.8, -3.0, 3.0, 2.6, 3.2)
    faces += box('paint', -3.7, 3.7, -2.9, 2.9, 3.2, 5.2, (0.7, 0.7, 0.6))
    faces += both(lambda s: [('dark', [(f, s * 2.72, 4.2), (f + 0.9, s * 2.72, 4.2), (f + 0.9, s * 2.62, 4.6), (f, s * 2.62, 4.6)]) for f in (-2.7, 1.8)])
    faces += cylinder('ring', 'z', (0, 0), 2.6, 5.2, 5.3, 12)
    return faces


def train_gun_turret():
    """A round turret with the barrel up."""
    slope = math.tan(math.radians(20))
    faces = loft('light', circle(-0.1, 0, 2.4, 10), 5.3, 7.7, 0.8)
    barrel = cylinder('gun', 'f', (0, 6.2), 0.55, 1.2, 6.8, 8) + cylinder('gun', 'f', (0, 6.2), 0.8, 6.6, 8.0, 8, 'dark')
    barrel += box('dull', 1.0, 2.9, -0.8, 0.8, 5.5, 7.0)
    faces += [(m, [(f, r, z + max(0, f - 1) * slope) for f, r, z in face]) for m, face in barrel]
    faces += cylinder('steel', 'z', (-1.0, 0.8), 0.6, 7.6, 8.1, 8)
    return faces


def train_mg():
    """A tall armoured car with slits, and a small turret with two machine guns."""
    faces = rail_wheels((-2.5, 2.5)) + skirt(-3.6, 3.6, 2.9)
    faces += box('dull', -3.8, 3.8, -2.9, 2.9, 2.6, 3.4)
    faces += box('paint', -3.7, 3.7, -2.8, 2.8, 3.4, 6.2, (0.3, 0.3, 0.5))
    faces += both(lambda s: [('dark', [(f, s * 2.62, 4.7), (f + 1.0, s * 2.62, 4.7), (f + 1.0, s * 2.52, 5.2), (f, s * 2.52, 5.2)]) for f in (-3.0, -0.5, 2.0)])
    faces += both(lambda s: cylinder('gun', 'r', (-1.4, 4.9), 0.25, *sorted((s * 2.5, s * 3.7)), 6))
    faces += cylinder('ring', 'z', (0, 0), 1.9, 6.2, 6.3, 10)
    return faces


def train_mg_turret():
    faces = loft('light', circle(0, 0, 1.7, 8), 6.3, 7.8, 0.8)
    faces += both(lambda s: cylinder('gun', 'f', (s * 0.5, 7.0), 0.28, 1.2, 4.8, 6))
    faces += cylinder('steel', 'z', (-0.3, 0), 0.6, 7.8, 8.1, 8)
    return faces


def train_troops():
    """A tall car with doors and slits for a squad."""
    faces = rail_wheels((-2.5, 2.5)) + skirt(-3.6, 3.6, 2.9)
    faces += box('dull', -3.8, 3.8, -2.9, 2.9, 2.6, 3.2)
    faces += box('paint', -3.7, 3.7, -2.8, 2.8, 3.2, 6.8, (0.1, 0.1, 0.3))
    faces += box('dull', -3.4, 3.4, -2.2, 2.2, 6.8, 7.4, (0.3, 0.3, 0.6))                  # roof
    faces += both(lambda s: [('light', [(-0.9, s * 2.86, 3.3), (0.9, s * 2.86, 3.3), (0.9, s * 2.62, 6.3), (-0.9, s * 2.62, 6.3)])])     # doors
    faces += both(lambda s: [('dark', [(f, s * 2.7, 5.1), (f + 1.1, s * 2.7, 5.1), (f + 1.1, s * 2.62, 5.6), (f, s * 2.62, 5.6)]) for f in (-3.0, 1.8)])
    faces += both(lambda s: box('box', *sorted((s * 1.0, s * 2.2)), -0.7, 0.7, 7.4, 7.7))  # hatches
    return faces


VEHICLES = ['tank', 'car', 'apc', 'gun', 'spg', 'train', 'traingun', 'trainmg', 'traintroops']
# The cars of a train. Diagonal tracks are sqrt(2) times as long as the game thinks, so the cars are longer there.
RAIL_CARS = ('train', 'traingun', 'trainmg', 'traintroops')
RAIL_STRETCH = 1.36
# Next to the tanks the cars must look big and heavy, but their length is given.
RAIL_WIDTH, RAIL_HEIGHT = 1.12, 1.28
# The guns have no turret: the first picture shows them on the way, the second one ready to fire.
GUNS = ('gun', 'spg')
HULLS = {'tank': tank_hull, 'car': car_hull, 'apc': apc_hull, 'gun': gun_travelling, 'spg': lambda: spg(4),
         'train': train_engine, 'traingun': train_gun, 'trainmg': train_mg, 'traintroops': train_troops}
TURRETS = {'tank': tank_turret, 'car': car_turret, 'apc': apc_turret, 'gun': gun_deployed, 'spg': lambda: spg(24),
           'traingun': train_gun_turret, 'trainmg': train_mg_turret}         # the others have no turret
TURRET_OFFSETS = {'tank': 0, 'car': 0, 'apc': 2.5}          # RtsVehicleInfo::turret_offset / 16


def burnt(faces):
    """The same model after a fire: no lamps, no cloth, no crew."""
    dark = {'paint': 'burnt', 'light': 'burnt', 'ring': 'dark', 'track': 'dark', 'rubber': 'dark', 'inside': 'dark', 'grille': 'dark', 'dark': 'dark'}
    gone = ('lamp', 'cloth', 'skin', 'tarp')
    return [(dark.get(m, 'rust'), face) for m, face in faces if m not in gone]


def wreck(name):
    """A burnt out vehicle with the turret askew and the barrel pointing down."""
    if name == 'gun':
        # Tipped over to one side, the barrel in the dirt.
        return burnt([(m, [(f, r, max(0, z * 0.85 + r * 0.22 - max(0, f) * 0.3)) for f, r, z in face]) for m, face in howitzer(3)])
    if name in GUNS:
        return burnt(spg(-5))
    if name in RAIL_CARS and name not in TURRETS:
        return burnt([(m, [(f, r, z * 0.92 + r * 0.06) for f, r, z in face]) for m, face in HULLS[name]()])
    turret = [(m, [(f, r, z - 0.5 - max(0, f) * 0.13 + r * 0.12) for f, r, z in face]) for m, face in TURRETS[name]()]
    return burnt(HULLS[name]() + moved(turned(turret, 40), TURRET_OFFSETS.get(name, 0)))


def draw_vehicles():
    """All vehicle sprites: hulls, turrets and wrecks, each for 9 vehicles x 8 directions."""
    sprites = []
    hulls = {n: HULLS[n]() for n in VEHICLES}
    turrets = {n: TURRETS[n]() for n in VEHICLES if n in TURRETS}
    for group in (hulls, turrets, {n: wreck(n) for n in VEHICLES}):
        for name in VEHICLES:
            for direction in range(8):
                if name not in group:
                    sprites.append(([[0]], 0, 0))
                    continue
                faces = group[name]
                if name in RAIL_CARS:
                    stretch = RAIL_STRETCH if group is not turrets and direction % 2 == 0 else 1
                    faces = [(m, [(f * stretch, r * RAIL_WIDTH, z * RAIL_HEIGHT) for f, r, z in face]) for m, face in faces]
                sprites.append(crop(render(faces, direction, SIZE, ORIGIN, coverage=0.4), ORIGIN))
    return sprites
