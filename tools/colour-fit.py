#!/usr/bin/env python3
"""Fit panel gains / gamma from two photos of the colour chart (README, "Colours look wrong on yours?").

    colour-fit.py --ref mac.dng  --ref-corners "x,y x,y x,y x,y" \
                  --dev tab5.dng --dev-corners "x,y x,y x,y x,y" [--dev-rot 1] \
                  [--gain "100 75 63"]

Corners are the chart's TL TR BR BL in a 1200-px-wide preview (what you see in
any image viewer scaled to 1200 wide), counted after --*-rot quarter turns
(counter-clockwise; rotate so the grey ramp is the top row).
--gain is the R G B gain (%) the device chart was drawn with, so the answer is
the corrected gain. Needs: pip install numpy rawpy  (a venv is fine).
"""
import argparse
import numpy as np
import rawpy

COUNTS = [16, 8, 8, 8, 8, 12]  # patches per row, as in `pattern` (main.cpp)


def load(path, rot):
    r = rawpy.imread(path)
    img = r.postprocess(use_camera_wb=True, no_auto_bright=True, output_bps=16,
                        gamma=(2.222, 4.5), output_color=rawpy.ColorSpace.sRGB)
    return np.ascontiguousarray(np.rot90(img, rot)).astype(float) / 65535


def to_linear(x):
    return np.where(x <= .04045, x / 12.92, ((x + .055) / 1.055) ** 2.4)


def grey_ramp(img, corners):
    k = img.shape[1] / 1200
    tl, tr, br, bl = [np.array(c, float) * k for c in corners]
    out = []
    for i in range(16):
        vals = []
        for du in np.linspace(.3, .7, 5):
            for dv in np.linspace(.3, .7, 5):
                u, v = (i + du) / 16, dv / 6  # row 0 of 6
                x, y = ((tl * (1 - u) + tr * u) * (1 - v) + (bl * (1 - u) + br * u) * v).astype(int)
                vals.append(img[y - 8:y + 9, x - 8:x + 9].reshape(-1, 3).mean(0))
        out.append(np.median(vals, 0))
    lin = to_linear(np.array(out))
    return np.clip(lin - lin[0], 1e-4, None)  # minus the black patch


def corners(s):
    return [tuple(float(v) for v in p.split(",")) for p in s.split()]


ap = argparse.ArgumentParser()
ap.add_argument("--ref"), ap.add_argument("--ref-corners"), ap.add_argument("--ref-rot", type=int, default=0)
ap.add_argument("--dev"), ap.add_argument("--dev-corners"), ap.add_argument("--dev-rot", type=int, default=0)
ap.add_argument("--gain", default="100 100 100")
a = ap.parse_args()
ref = grey_ramp(load(a.ref, a.ref_rot), corners(a.ref_corners))
dev = grey_ramp(load(a.dev, a.dev_rot), corners(a.dev_corners))
cur = np.array([float(v) for v in a.gain.split()])

lv = np.arange(16) * 17 / 255
idx = list(range(4, 10))  # grey 68..153: above the noise, below clipping
print("level  needed linear gain (G, B vs R)   as encoded gain")
need = []
for i in range(4, 12):
    n = (ref[i, 1:] / ref[i, 0]) / (dev[i, 1:] / dev[i, 0])
    need.append(n)
    print(f"{i * 17:5d}  {n[0]:.2f} {n[1]:.2f}                   {n[0] ** (1 / 2.4):.2f} {n[1] ** (1 / 2.4):.2f}")
n = np.median(need, 0) ** (1 / 2.4)
print(f"\nnew gains (R G B %): 100 {cur[1] * n[0]:.0f} {cur[2] * n[1]:.0f}")
for c, name in enumerate("RGB"):
    sr = np.polyfit(np.log(lv[idx]), np.log(ref[idx, c]), 1)[0]
    sd = np.polyfit(np.log(lv[idx]), np.log(dev[idx, c]), 1)[0]
    print(f"{name}: slope ref {sr:.2f}, device {sd:.2f} -> extra gamma {sr / sd:.2f}")
