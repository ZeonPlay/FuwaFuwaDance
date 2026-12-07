#!/usr/bin/env python3
"""Preview FuwaFuwaDance's built-in toon ramps (toon01..10).

Reads the ramp table (kRamps) straight from
src/renderer.cpp, draws each ramp as a strip plus a skin-toned sphere shaded
the way the renderer looks toons up (row = (0.5 - 0.5 * N.L) * 31, lit at
the top), and optionally puts a second row from a folder of toonNN.bmp/.png
under it for comparison.

    tools/toon_preview.py out.png [--ref DIR] [--export DIR]

--export writes the built-in ramps as toon01..10.png (32x32).
Needs Python 3 with numpy and Pillow.
"""
import argparse
import pathlib
import re

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = pathlib.Path(__file__).resolve().parent.parent


def builtin_ramps():
    src = (ROOT / "src/renderer.cpp").read_text()
    table = re.search(r"kRamps\[11\] = \{(.*?)\};", src, re.S).group(1)
    ramps = []
    for line in table.splitlines():
        line = line.split("//")[0]
        nums = [float(x) for x in re.findall(r"-?[\d.]+", line)]
        if len(nums) < 13:
            continue
        lit, shade = nums[0:3], nums[3:6]
        start, width, lo, hi = nums[6:10]
        band = nums[10:13]
        col = []
        for y in range(32):
            t = min(max((y - start) / width, 0.0), 1.0)
            base = band if lo >= 0 and lo <= y <= hi else lit
            col.append([round(base[c] + t * (shade[c] - base[c])) for c in range(3)])
        ramps.append(np.array(col, dtype=np.uint8))
    assert len(ramps) == 11, len(ramps)
    return ramps


def ref_ramps(folder):
    ramps = [None] * 11
    for slot in range(11):
        for ext in ("bmp", "png", "BMP", "PNG"):
            p = pathlib.Path(folder) / f"toon{slot:02d}.{ext}"
            if p.exists():
                im = Image.open(p).convert("RGB")
                im = im.resize((im.width, 32), Image.NEAREST)
                ramps[slot] = np.asarray(im)[:, im.width // 2]
                break
    return ramps


def sphere(ramp, r=56):
    yy, xx = np.mgrid[-r:r, -r:r] / r
    inside = xx**2 + yy**2 <= 1
    nz = np.sqrt(np.clip(1 - xx**2 - yy**2, 0, 1))
    light = np.array([-0.5, -0.6, 0.62])
    light /= np.linalg.norm(light)
    ndl = xx * light[0] + yy * light[1] + nz * light[2]
    row = np.clip(((0.5 - 0.5 * ndl) * 31).round().astype(int), 0, 31)
    img = np.full((2 * r, 2 * r, 3), 46, np.uint8)
    img[inside] = (ramp.astype(float)[row[inside]] * np.array([255, 232, 220]) / 255).astype(np.uint8)
    return Image.fromarray(img)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--ref", help="folder with toon01..10 to compare against")
    ap.add_argument("--export", help="write the built-in ramps as toonNN.png here")
    args = ap.parse_args()

    rows = [("Built-in (FuwaFuwaDance)", builtin_ramps())]
    if args.ref:
        rows.append((f"Reference ({args.ref})", ref_ramps(args.ref)))
    if args.export:
        out = pathlib.Path(args.export)
        out.mkdir(parents=True, exist_ok=True)
        for slot in range(1, 11):
            Image.fromarray(np.repeat(rows[0][1][slot][:, None, :], 32, axis=1)).save(out / f"toon{slot:02d}.png")

    cell, rowh = 150, 210
    canvas = Image.new("RGB", (40 + 10 * cell, 30 + len(rows) * rowh), (46, 46, 52))
    draw = ImageDraw.Draw(canvas)
    try:
        font = ImageFont.truetype("/usr/share/fonts/noto/NotoSans-Regular.ttf", 16)
    except OSError:
        font = ImageFont.load_default()
    for r, (name, ramps) in enumerate(rows):
        y0 = 40 + r * rowh
        draw.text((20, y0 - 28), name, fill=(235, 235, 240), font=font)
        for i, slot in enumerate(range(1, 11)):
            x0 = 20 + i * cell
            if ramps[slot] is not None:
                strip = Image.fromarray(np.repeat(ramps[slot][:, None, :], 18, axis=1)).resize((18, 112), Image.NEAREST)
                canvas.paste(strip, (x0, y0))
                canvas.paste(sphere(ramps[slot]), (x0 + 24, y0))
            draw.text((x0 + 40, y0 + 118), f"toon{slot:02d}", fill=(170, 170, 180), font=font)
    canvas.save(args.out)
    print(args.out)


if __name__ == "__main__":
    main()
