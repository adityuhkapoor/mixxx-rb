#!/usr/bin/env python3
"""Share of waveform pixels per rekordbox 3-band colour inside a box (1x pts)."""
import sys
from PIL import Image
PALETTE = {"blue": (32, 83, 217), "amber": (242, 170, 60), "brown": (169, 107, 39), "white": (255, 255, 255)}


def shares(path, box):
    im = Image.open(path).convert("RGB"); s = im.width / 1512
    px = im.crop(tuple(int(v * s) for v in box)).getdata()
    counts = dict.fromkeys(PALETTE, 0); total = 0
    for p in px:
        if max(p) < 40:
            continue  # background
        name = min(PALETTE, key=lambda k: sum((a - b) ** 2 for a, b in zip(p, PALETTE[k])))
        counts[name] += 1; total += 1
    return {k: round(v / max(total, 1), 3) for k, v in counts.items()}, total


rb_box = [int(v) for v in sys.argv[3].split(",")]; mx_box = [int(v) for v in sys.argv[4].split(",")]
a, ta = shares(sys.argv[1], rb_box); b, tb = shares(sys.argv[2], mx_box)
print(f"{'':6s} {'rekordbox':>10s} {'mixxx':>10s}")
for k in a: print(f"{k:6s} {a[k]:10} {b[k]:10}")
print(f"{'fill':6s} {round(ta/((rb_box[2]-rb_box[0])*(rb_box[3]-rb_box[1])*(Image.open(sys.argv[1]).width/1512)**2),3):10} {round(tb/((mx_box[2]-mx_box[0])*(mx_box[3]-mx_box[1])*(Image.open(sys.argv[2]).width/1512)**2),3):10}")
