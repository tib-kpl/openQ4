#!/usr/bin/env python3
"""Independent reference for the images of photometric light profiles.

Reads an LM-63 file and evaluates the two light images straight from the
geometry of a light, sharing no code with src/renderer/LightProfileCore.h:

* a projected light shows the point target + a * right + b * up at
  s = (1 + a) / 2, t = (1 - b) / 2;
* a point light shows horizontal angle -180..180 of its unit box across the
  image and the vertical angle from the nadir (0) to the zenith (180) down it.

As a script it runs the native test program over the synthetic profiles in
tools/tests/data/light_profiles and compares every texel:

    python tools/tests/light_profile_reference.py --native builddir/openq4-light-profile-core-test.exe
"""

from __future__ import annotations

import argparse
import bisect
import math
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROFILES = ROOT / "tools" / "tests" / "data" / "light_profiles"
SIZE = 256


class Profile:
    """The candela table of a type C file, opened out to a full turn."""

    def __init__(self, path: Path) -> None:
        lines = path.read_text(encoding="ascii").splitlines()
        tilt = next(i for i, line in enumerate(lines) if line.startswith("TILT="))
        words = " ".join(lines[tilt + 1:]).replace(",", " ").split()
        values = [float(word) for word in words]
        if lines[tilt] == "TILT=INCLUDE":
            values = values[2 + 2 * int(values[1]):]
        elif lines[tilt] != "TILT=NONE":
            raise ValueError(lines[tilt])
        rows, columns = int(values[3]), int(values[4])
        if int(values[5]) != 1:
            raise ValueError("not type C")
        scale = values[2] * values[10]
        if lines[0] not in ("IESNA:LM-63-1995", "IESNA:LM-63-2002"):
            scale *= values[11]
        rest = values[13:]
        self.vertical = rest[:rows]
        horizontal = rest[rows:rows + columns]
        table = [[v * scale for v in rest[rows + columns + c * rows:rows + columns + (c + 1) * rows]]
                 for c in range(columns)]
        if len(rest) != rows + columns + rows * columns:
            raise ValueError("wrong number of values")
        self.peak = max(map(max, table))

        # Every measured column at each angle of the turn that mirrors it.
        turn: dict[float, list[float]] = {}
        for angle, column in zip(horizontal, table):
            images = [angle]
            if columns == 1:
                images = [0.0, 360.0]
            elif horizontal[-1] == 90.0:
                images = [angle, 180.0 - angle, 180.0 + angle, 360.0 - angle]
            elif horizontal[-1] == 180.0:
                images = [angle, 360.0 - angle]
            elif horizontal[0] == 90.0:
                images = [angle, 540.0 - angle if angle > 180.0 else 180.0 - angle]
            for image in images:
                turn[image % 360.0] = column
        self.turn = sorted(turn)
        self.table = [turn[a] for a in self.turn]
        self.turn.append(self.turn[0] + 360.0)
        self.table.append(self.table[0])

    def candela(self, vertical: float, horizontal: float) -> float:
        if not self.vertical[0] <= vertical <= self.vertical[-1]:
            return 0.0
        row = min(max(bisect.bisect_right(self.vertical, vertical) - 1, 0), len(self.vertical) - 2)
        v = (vertical - self.vertical[row]) / (self.vertical[row + 1] - self.vertical[row])
        angle = horizontal % 360.0
        if angle < self.turn[0]:
            angle += 360.0
        column = min(max(bisect.bisect_right(self.turn, angle) - 1, 0), len(self.turn) - 2)
        h = (angle - self.turn[column]) / (self.turn[column + 1] - self.turn[column])
        near, far = self.table[column], self.table[column + 1]
        return ((near[row] * (1 - v) + near[row + 1] * v) * (1 - h)
                + (far[row] * (1 - v) + far[row + 1] * v) * h)


def unit(v):
    length = math.sqrt(sum(x * x for x in v))
    return [x / length for x in v]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def level(value: float) -> int:
    return max(0, min(255, math.floor(value * 255.0 + 0.5)))


def look(profile: Profile, direction, nadir, east, north, rotate: float) -> float:
    direction = unit(direction)
    vertical = math.degrees(math.acos(max(-1.0, min(1.0, dot(direction, nadir)))))
    x, y = dot(direction, east), dot(direction, north)
    # straight down and straight up have no horizontal angle; plane 0 speaks for them
    horizontal = math.degrees(math.atan2(y, x)) if math.hypot(x, y) > 1e-12 else rotate
    return profile.candela(vertical, horizontal - rotate)


def point_image(profile: Profile, radii, rotate=0.0, intensity=1.0, candela=0.0, size=SIZE) -> bytes:
    scale = intensity / (candela or profile.peak)
    out = bytearray()
    for j in range(size):
        vertical = math.radians(180.0 * j / (size - 1))
        for i in range(size):
            horizontal = math.radians(360.0 * i / (size - 1) - 180.0)
            box = (math.sin(vertical) * math.cos(horizontal), math.sin(vertical) * math.sin(horizontal), -math.cos(vertical))
            direction = [b * r for b, r in zip(box, radii)]
            out.append(level(look(profile, direction, (0, 0, -1), (1, 0, 0), (0, 1, 0), rotate) * scale))
    return bytes(out)


def projected_image(profile: Profile, target, right, up, rotate=0.0, intensity=1.0, candela=0.0, size=SIZE) -> bytes:
    scale = intensity / (candela or profile.peak)
    nadir = unit(target)
    along = dot(right, nadir)
    east = unit([r - along * n for r, n in zip(right, nadir)])
    # east x nadir: horizontal angles run counterclockwise seen from behind the light
    north = [east[1] * nadir[2] - east[2] * nadir[1],
             east[2] * nadir[0] - east[0] * nadir[2],
             east[0] * nadir[1] - east[1] * nadir[0]]
    out = bytearray()
    for j in range(size):
        b = 1.0 - 2.0 * (j + 0.5) / size
        for i in range(size):
            a = 2.0 * (i + 0.5) / size - 1.0
            direction = [t + a * r + b * u for t, r, u in zip(target, right, up)]
            out.append(level(look(profile, direction, nadir, east, north, rotate) * scale))
    return bytes(out)


def compare(name: str, got: bytes, expected: bytes, size=SIZE) -> bool:
    """One level apart at most: the two round the same value to eight bits.

    A file may end in a step at its last vertical angle. The texels on that
    step fall on either side of it with the last bit of an arc cosine, so a
    handful of larger differences is reported and refused only in number.
    """
    if len(got) != len(expected):
        print(f"FAIL {name}: {len(got)} texels, expected {len(expected)}")
        return False
    differences = [abs(a - b) for a, b in zip(got, expected)]
    off = sum(d == 1 for d in differences)
    far = sum(d > 1 for d in differences)
    ok = far == 0 and off <= len(expected) // 100 and max(expected) > 0
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {len(expected)} texels, {off} one level apart, {far} further "
          f"(largest {max(differences)}), levels {min(expected)}..{max(expected)}")
    return ok


CASES = (
    # rotate, intensity, reference candela, radii, target, right, up
    (0.0, 1.0, 0.0, (300, 300, 300), (0, 0, -256), (128, 0, 0), (0, 128, 0)),
    (30.0, 0.8, 0.0, (320, 160, 200), (256, 0, 0), (0, -200, 0), (0, 0, 120)),
    (-75.0, 1.0, 2500.0, (100, 400, 64), (200, 40, -90), (60, -150, 0), (0, 0, 110)),
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--native", type=Path, required=True, help="the openq4-light-profile-core-test program")
    arguments = parser.parse_args()
    ok = True
    with tempfile.TemporaryDirectory() as scratch:
        for path in sorted(PROFILES.glob("*.ies")):
            profile = Profile(path)
            for number, (rotate, intensity, candela, radii, target, right, up) in enumerate(CASES):
                prefix = Path(scratch) / f"{path.stem}-{number}"
                command = [str(arguments.native), "--images", str(path), str(prefix), rotate, intensity, candela,
                           *radii, *target, *right, *up]
                subprocess.run([str(word) for word in command], check=True)
                for kind, expected in (
                        ("point", point_image(profile, radii, rotate, intensity, candela)),
                        ("projected", projected_image(profile, target, right, up, rotate, intensity, candela))):
                    rgba = Path(f"{prefix}.{kind}.rgba").read_bytes()
                    if rgba[0::4] != rgba[1::4] or rgba[0::4] != rgba[2::4] or set(rgba[3::4]) != {255}:
                        print(f"FAIL {path.name} {kind}: not an opaque grey image")
                        ok = False
                    ok &= compare(f"{path.name} case {number} {kind}", rgba[0::4], expected)
    print("light profile reference: " + ("every image matches" if ok else "MISMATCH"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
