#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Original electromechanical test signal, no samples or music."""
import argparse
from io import BytesIO
from math import exp, sin, tau
from pathlib import Path
import random
import struct
import wave
import zlib


def motor(ms=450, channels=2):
    if not 250 <= ms <= 700 or channels not in (1, 2):
        raise ValueError("expected 250..700 ms, mono or stereo")
    out = BytesIO()
    rng = random.Random(243)
    phase = previous = 0.0
    duration = ms / 1000
    frames = bytearray()
    for n in range(ms * 48):
        t = n / 48000
        remaining = duration - t
        speed = (1 - exp(-t * 53)) * min(1, remaining * 14)
        phase += (16 + 34 * speed) / 48000
        noise = rng.uniform(-1, 1)
        click = exp(-t * 180) + (exp(-(t - duration + .035) * 210) if remaining <= .035 else 0)
        ratchet = exp(-45 * (phase % 1))
        whirr = sin(tau * phase * 9) + .35 * sin(tau * phase * 22)
        value = (noise - previous) * (click * .27 + ratchet * .13) + speed * (whirr * .2 + noise * .044)
        previous = noise
        sample = round(30000 * max(-1, min(1, value)) * min(1, t * 1500, remaining * 160))
        frames += struct.pack("<h", sample) * channels
    with wave.open(out, "wb") as f:
        f.setparams((channels, 2, 48000, 0, "NONE", "NONE"))
        f.writeframes(frames)
    return out.getvalue()


def pair(blob):
    return {"WIND.WAV": blob, "WIND.CRC": struct.pack("<I", zlib.crc32(blob))}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ms", type=int, default=450)
    parser.add_argument("--mono", action="store_true")
    parser.add_argument("--out", type=Path, default=Path(__file__).resolve().parents[1] /
                        "build/wind-test/FENESTRA/EMULORA")
    args = parser.parse_args()
    files = pair(motor(args.ms, 1 if args.mono else 2))
    args.out.mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        path = args.out / name
        if path.exists() and path.read_bytes() != data:
            parser.error(f"refusing to replace {path}")
    for name, data in files.items():
        path = args.out / name
        if not path.exists():
            with path.open("xb") as f:
                f.write(data)
        print(path, len(data))
