#!/usr/bin/env python3
#
# This file is part of OpenTTD.
# OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
# OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
#
"""
OpenTTD RTS: synthesise the sounds of the fighting and build rts_sounds.cat.

All sounds are calculated from noise, sine waves and echoes. No recordings are used,
so there are no foreign licences to take care of.

Usage (from the repository root, needs numpy):
    python3 media/baseset/rts/sounds.py [folder for separate .wav files]

Writes media/baseset/rts_sounds.cat (committed to git, normal builds only copy it).

To replace a sound by a recording, put it in media/baseset/rts/sounds/<name>_<variant>.wav
(mono, 16 bit, 22050 Hz), e.g. sounds/rifle_0.wav, and run this script again.

Format of the file: the same as the sound sets of OpenTTD (.cat with the highest bit of the
first number set): for each sound its offset and size (2 x uint32), then the sounds, each with
a name (length byte, text, zero byte) and a complete .wav file.
The order of the sounds must match RtsSound in src/rts/rts_type.h and _rts_sounds in src/rts/rts_sound.cpp.
"""

import io
import os
import struct
import sys
import wave

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "rts_sounds.cat")
RECORDINGS = os.path.join(HERE, "sounds")

RATE = 22050


# ---------------------------------------------------------------------------
# Building blocks
# ---------------------------------------------------------------------------

def times(length):
    return np.arange(int(length * RATE)) / RATE


def noise(rng, length):
    return rng.standard_normal(int(length * RATE))


def band(x, low=None, high=None, order=2):
    """Band pass (Butterworth-like slopes), without shifting the sound in time by more than the filter needs."""
    n = len(x)
    size = 2 * n
    f = np.fft.rfftfreq(size, 1 / RATE)
    s = 1j * f
    response = np.ones(len(f), dtype=complex)
    for _ in range(order):
        if low is not None:
            response *= s / (s + low)
        if high is not None:
            response *= high / (s + high)
    return np.fft.irfft(np.fft.rfft(x, size) * response, size)[:n]


def rush(rng, length, low, high):
    """Noise in a band, brought to an even loudness (its peaks stick out a little above 1)."""
    x = band(noise(rng, length), low, high)
    return x / (2.2 * np.std(x))


def fade(length, decay, attack=0.0005):
    """Envelope: a short rise, then an exponential decay (down to 1/e after `decay` seconds)."""
    t = times(length)
    return np.minimum(1, t / attack) * np.exp(-t / decay)


def unit(x):
    return x / max(1e-9, np.max(np.abs(x)))


def sweep(length, start, end, speed):
    """A sine that falls (or rises) from one frequency to another."""
    t = times(length)
    f = end + (start - end) * np.exp(-t / speed)
    return np.sin(2 * np.pi * np.cumsum(f) / RATE)


def blast(length, duration):
    """The pressure wave of an explosion: a jump up and a longer suction phase."""
    t = times(length) / duration
    return (1 - t) * np.exp(-1.2 * t)


def add(x, y, at=0.0, gain=1.0):
    i = int(at * RATE)
    n = min(len(x) - i, len(y))
    if n > 0:
        x[i:i + n] += gain * y[:n]
    return x


def echoes(x, rng, first, count, spacing, damping, high):
    """Dull reflections from houses and hills: later, quieter and darker each time."""
    out = x.copy()
    at = first
    gain = damping
    for i in range(count):
        out = add(out, band(x, None, high / (1 + 0.5 * i)), at, gain)
        at += spacing * rng.uniform(0.7, 1.4)
        gain *= damping
    return out


def finish(x, level, drive=1.5):
    """Limit softly, remove the direct current, fade the end out, and bring to a peak level."""
    x = band(np.tanh(unit(x) * drive), 30, None, 1)
    end = min(len(x) // 4, int(0.08 * RATE))
    x[-end:] *= np.linspace(1, 0, end) ** 2
    return unit(x) * level


# ---------------------------------------------------------------------------
# Weapons
# ---------------------------------------------------------------------------

def gunshot(rng, length, crack, crack_high, body, body_band, thump, thump_from, tail, tail_high, echo=0.3):
    """
    crack: decay of the sharp noise at the start; body: decay of the main noise in body_band;
    thump: how loud the low push is; tail: decay of the noise rolling away.
    """
    x = 0.9 * rush(rng, length, 1200, crack_high) * fade(length, crack, 0.0002)
    x += 1.0 * rush(rng, length, *body_band) * fade(length, body)
    x += 0.7 * unit(band(blast(length, 0.0025), None, 5000, 1))
    x += 0.45 * thump * sweep(length, thump_from, 55, 0.03) * fade(length, body * 1.6, 0.001)
    x += 0.22 * rush(rng, length, 120, tail_high) * fade(length, tail, 0.012)
    return echoes(x, rng, rng.uniform(0.07, 0.1), 3, 0.09, echo, 1500)


def rifle(rng):
    return finish(gunshot(rng, 0.65, 0.012, 9000, 0.035 * rng.uniform(0.9, 1.1), (320, 3400), 0.8, 190, 0.2, 1400), 0.9, 3.2)


def smg(rng):
    return finish(gunshot(rng, 0.32, 0.006, 8000, 0.018 * rng.uniform(0.9, 1.1), (600, 4200), 0.45, 230, 0.06, 1800, 0.2), 0.75, 3.0)


def machine_gun(rng):
    return finish(gunshot(rng, 0.42, 0.009, 7500, 0.027 * rng.uniform(0.9, 1.1), (280, 3000), 0.8, 170, 0.09, 1200, 0.22), 0.82, 3.4)


def pistol(rng):
    return finish(gunshot(rng, 0.36, 0.005, 9000, 0.014, (800, 5000), 0.35, 260, 0.08, 1800, 0.22), 0.72, 2.8)


def rocket(rng):
    length = 1.1
    t = times(length)
    # The bang of the launch, then the rocket hisses away.
    x = 0.9 * rush(rng, length, 150, 2200) * fade(length, 0.05)
    x += 0.4 * sweep(length, 150, 50, 0.04) * fade(length, 0.08, 0.001)
    hiss = rush(rng, length, 700, 5000) * np.minimum(1, t / 0.03) * np.exp(-t / 0.28)
    roar = rush(rng, length, 150, 700) * np.minimum(1, t / 0.05) * np.exp(-t / 0.22)
    return finish(x + 0.75 * hiss + 0.6 * roar, 0.85)


def tank_gun(rng):
    length = 1.7
    x = 0.8 * rush(rng, length, 900, 7000) * fade(length, 0.014, 0.0002)
    x += 1.4 * rush(rng, length, 140, 1500) * fade(length, 0.1)
    x += 0.6 * sweep(length, 130, 42, 0.06) * fade(length, 0.2, 0.001)
    x += 0.35 * rush(rng, length, 90, 700) * fade(length, 0.5, 0.03)
    return finish(echoes(x, rng, 0.13, 3, 0.15, 0.32, 900), 1.0, 2.6)


# ---------------------------------------------------------------------------
# Hits
# ---------------------------------------------------------------------------

def hit_ground(rng):
    length = 0.24
    x = rush(rng, length, 250, 1500) * fade(length, 0.02)
    x += 0.35 * sweep(length, 210, 80, 0.02) * fade(length, 0.03, 0.001)
    for _ in range(7):  # Clods of earth falling down.
        x = add(x, rush(rng, 0.02, 800, 3000) * fade(0.02, 0.004), rng.uniform(0.04, 0.17), rng.uniform(0.05, 0.16))
    return finish(x, 0.42)


def hit_wall(rng):
    length = 0.36
    x = rush(rng, length, 900, 5500) * fade(length, 0.012, 0.0002)
    x += 0.6 * rush(rng, length, 250, 900) * fade(length, 0.03)
    for _ in range(12):  # Bits of brick.
        f = rng.uniform(1500, 4200)
        chip = np.sin(2 * np.pi * f * times(0.03)) * fade(0.03, 0.005)
        x = add(x, chip, rng.uniform(0.03, 0.28), rng.uniform(0.04, 0.16))
    return finish(x, 0.5)


def ringing(rng, length, base, decay):
    """Struck metal: partials that do not form a harmonic series."""
    t = times(length)
    x = np.zeros(len(t))
    for ratio, gain in ((1, 1), (1.58, 0.8), (2.24, 0.65), (2.92, 0.5), (4.07, 0.35), (5.43, 0.22)):
        f = base * ratio * rng.uniform(0.98, 1.02)
        x += gain * np.sin(2 * np.pi * f * t + rng.uniform(0, 6.28)) * np.exp(-t / (decay / ratio ** 0.6))
    return unit(x)


def hit_metal(rng):
    """A bullet on armour or a vehicle: a clink, sometimes whining away."""
    length = 0.5
    t = times(length)
    x = 0.8 * rush(rng, length, 1500, 8000) * fade(length, 0.005, 0.0002)
    x += 0.7 * ringing(rng, length, rng.uniform(900, 1500), 0.05)
    if rng.random() < 0.6:
        f = rng.uniform(2200, 3000) * np.exp(-t / rng.uniform(0.5, 0.9)) * (1 + 0.02 * np.sin(2 * np.pi * rng.uniform(25, 40) * t))
        whine = np.sin(2 * np.pi * np.cumsum(f) / RATE) + 0.4 * rush(rng, length, 1500, 3500)
        x += 0.3 * whine * np.minimum(1, t / 0.02) * np.exp(-t / 0.13)
    return finish(x, 0.45, 1.2)


def hit_armour(rng):
    """A shell bounces off thick armour: a heavy clang."""
    length = 1.0
    x = rush(rng, length, 400, 5000) * fade(length, 0.012, 0.0002)
    x += 1.0 * ringing(rng, length, rng.uniform(300, 380), 0.28)
    x += 0.7 * sweep(length, 140, 60, 0.04) * fade(length, 0.09, 0.001)
    return finish(x, 0.8, 1.6)


def hit_body(rng):
    length = 0.2
    x = rush(rng, length, 150, 800) * fade(length, 0.022, 0.001)
    x += 0.6 * sweep(length, 170, 65, 0.025) * fade(length, 0.035, 0.001)
    x += 0.2 * rush(rng, length, 1200, 3000) * fade(length, 0.012, 0.004)
    return finish(x, 0.42)


# ---------------------------------------------------------------------------
# Explosions
# ---------------------------------------------------------------------------

def debris(rng, x, count, start, end, gain):
    for _ in range(count):
        at = start + (end - start) * rng.random() ** 1.5
        length = rng.uniform(0.02, 0.07)
        f = rng.uniform(300, 1800)
        bit = rush(rng, length, f, f * 2.5) * fade(length, length / 4)
        x = add(x, bit, at, gain * rng.uniform(0.3, 1) * (1 - 0.7 * at / end))
    return x


def explosion(rng):
    length = 1.6
    x = 0.8 * rush(rng, length, 500, 6000) * fade(length, 0.02, 0.0003)
    x += 1.4 * rush(rng, length, 110, 1200) * fade(length, 0.17, 0.002)
    x += 0.55 * sweep(length, 110, 32, 0.08) * fade(length, 0.25, 0.002)
    x += 0.4 * rush(rng, length, 70, 500) * fade(length, 0.45, 0.04)
    x = debris(rng, x, 18, 0.15, 1.2, 0.16)
    return finish(x, 0.95, 2.4)


def big_explosion(rng):
    """A vehicle blows up: the blast, a second one from the ammunition, and parts raining down."""
    length = 2.8
    x = 0.9 * rush(rng, length, 400, 6000) * fade(length, 0.03, 0.0003)
    x += 1.5 * rush(rng, length, 100, 1000) * fade(length, 0.32, 0.002)
    x += 0.6 * sweep(length, 95, 27, 0.12) * fade(length, 0.45, 0.002)
    second = rush(rng, 1.5, 60, 1100) * fade(1.5, 0.17, 0.003)
    x = add(x, second, rng.uniform(0.16, 0.26), 0.7)
    x += 0.45 * rush(rng, length, 60, 450) * fade(length, 0.9, 0.06)
    x = debris(rng, x, 34, 0.3, 2.3, 0.2)
    for _ in range(4):
        x = add(x, ringing(rng, 0.4, rng.uniform(500, 1100), 0.09), rng.uniform(0.6, 1.9), rng.uniform(0.05, 0.12))
    return finish(x, 1.0, 2.6)


def collapse(rng):
    """A house comes down: a crack, a rumble that swells, and falling bricks."""
    length = 2.9
    t = times(length)
    swell = np.minimum(1, t / 0.35) * np.exp(-np.maximum(0, t - 0.6) / 0.55)
    rough = 1 + 0.5 * rush(rng, length, None, 9)
    x = 1.0 * rush(rng, length, 45, 420) * swell * rough
    x += 0.35 * rush(rng, length, 500, 3000) * swell * rough
    x += 0.8 * rush(rng, length, 300, 3500) * fade(length, 0.03, 0.001)
    for _ in range(9):  # Beams and walls hitting the ground.
        thud = sweep(0.3, rng.uniform(90, 150), 45, 0.04) * fade(0.3, 0.06, 0.002) + 0.6 * rush(rng, 0.3, 100, 900) * fade(0.3, 0.04)
        x = add(x, thud, rng.uniform(0.15, 1.3), rng.uniform(0.3, 0.7))
    x = debris(rng, x, 70, 0.2, 2.6, 0.3)
    return finish(x, 0.95, 2.0)


# ---------------------------------------------------------------------------
# Fighting far away: only the low and middle tones arrive, without a sharp start
# ---------------------------------------------------------------------------

def far(x, high, rng, level):
    x = np.concatenate([x, np.zeros(int(0.5 * RATE))])
    x = echoes(band(x, 60, high), rng, 0.09, 4, 0.12, 0.5, high)
    return finish(x, level, 1.3)


def far_shot(rng):
    return far(gunshot(rng, 0.4, 0.008, 6000, 0.03, (250, 2500), 0.6, 170, 0.1, 1200), 650, rng, 0.6)


def far_boom(rng):
    return far(explosion(rng), 320, rng, 0.9)


def howitzer(rng):
    """Deeper and longer than the gun of a tank."""
    length = 2.2
    x = 0.5 * rush(rng, length, 700, 5000) * fade(length, 0.016, 0.0003)
    x += 1.4 * rush(rng, length, 90, 1000) * fade(length, 0.16)
    x += 0.75 * sweep(length, 105, 34, 0.08) * fade(length, 0.32, 0.001)
    x += 0.4 * rush(rng, length, 70, 500) * fade(length, 0.7, 0.03)
    return finish(echoes(x, rng, 0.16, 4, 0.18, 0.36, 700), 1.0, 2.6)


def incoming(rng):
    """A shell comes down: a whistle that falls and swells until it lands."""
    length = 0.95
    t = times(length)
    f = 1500 * rng.uniform(0.9, 1.1) - 900 * (t / length) ** 1.4
    whistle = np.sin(2 * np.pi * np.cumsum(f) / RATE) + 0.35 * np.sin(4 * np.pi * np.cumsum(f) / RATE)
    x = 0.6 * whistle + 0.7 * rush(rng, length, 600, 2600)
    return finish(x * (t / length) ** 1.6, 0.5, 1.0)


# Name, function, number of variants. Must match RtsSound in src/rts/rts_type.h and _rts_sounds in src/rts/rts_sound.cpp.
SOUNDS = [
    ("rifle", rifle, 4),
    ("smg", smg, 4),
    ("mg", machine_gun, 4),
    ("pistol", pistol, 2),
    ("rocket", rocket, 2),
    ("tank_gun", tank_gun, 2),
    ("hit_ground", hit_ground, 4),
    ("hit_wall", hit_wall, 4),
    ("hit_metal", hit_metal, 5),
    ("hit_armour", hit_armour, 2),
    ("hit_body", hit_body, 3),
    ("explosion", explosion, 3),
    ("big_explosion", big_explosion, 2),
    ("collapse", collapse, 2),
    ("far_shot", far_shot, 3),
    ("far_boom", far_boom, 2),
    ("howitzer", howitzer, 2),
    ("incoming", incoming, 3),
]


def to_wav(x):
    data = io.BytesIO()
    with wave.open(data, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(np.round(np.clip(x, -1, 1) * 32767).astype("<i2").tobytes())
    return data.getvalue()


def make(name, function, variant):
    recording = os.path.join(RECORDINGS, f"{name}_{variant}.wav")
    if os.path.exists(recording):
        with open(recording, "rb") as f:
            return f.read()
    # A fixed seed for each sound: changing one does not change the others.
    seed = int.from_bytes(name.encode(), "little") % (1 << 32) + variant
    return to_wav(function(np.random.default_rng(seed)))


def main():
    entries = []
    for name, function, variants in SOUNDS:
        for variant in range(variants):
            wav = make(name, function, variant)
            entries.append((f"{name}_{variant}", wav))
            if len(sys.argv) > 1:
                os.makedirs(sys.argv[1], exist_ok=True)
                with open(os.path.join(sys.argv[1], f"{name}_{variant}.wav"), "wb") as f:
                    f.write(wav)

    index = b""
    body = b""
    start = 8 * len(entries)
    for name, wav in entries:
        # The size does not include the name, as in the sound sets of OpenTTD.
        index += struct.pack("<II", (start + len(body)) | 0x80000000, len(wav))
        encoded = name.encode()
        body += bytes([len(encoded) + 1]) + encoded + b"\0" + wav
    with open(OUT, "wb") as f:
        f.write(index + body)
    print(f"{len(entries)} sounds, {len(index + body)} bytes")


if __name__ == "__main__":
    main()
