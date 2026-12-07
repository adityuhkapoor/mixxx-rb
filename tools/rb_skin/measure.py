#!/usr/bin/env python3
"""Measure text/elements in two window captures (rekordbox vs Mixxx).

Boxes are in 1x points (window width 1512). For each element reports:
  bg      most common colour in the box
  ink_h   height of the ink (pixels differing from bg) in points
  ink_w   width of the ink in points
  ink     median colour of the strongest ink pixels (the text colour)
  weight  fraction of ink pixels inside the ink bbox (stroke weight proxy)
Usage: measure.py rb.png mx.png boxes.json
"""
import json, sys
from collections import Counter
from PIL import Image


def measure(img, box, scale):
    x0, y0, x1, y1 = [int(round(v * scale)) for v in box]
    crop = img.crop((x0, y0, x1, y1)).convert("RGB")
    px = list(crop.getdata())
    bg = Counter(px).most_common(1)[0][0]
    w, h = crop.size
    def dist(c):
        return max(abs(c[0] - bg[0]), abs(c[1] - bg[1]), abs(c[2] - bg[2]))
    ink = [(i % w, i // w, c, dist(c)) for i, c in enumerate(px) if dist(c) > 48]
    if not ink:
        return dict(bg="#%02x%02x%02x" % bg, ink_h=0, ink_w=0, ink="-", weight=0)
    xs = [p[0] for p in ink]; ys = [p[1] for p in ink]
    bw = max(xs) - min(xs) + 1; bh = max(ys) - min(ys) + 1
    strong = sorted(ink, key=lambda p: -p[3])[: max(1, len(ink) // 3)]
    med = tuple(sorted(c[2][k] for c in strong)[len(strong) // 2] for k in range(3))
    return dict(bg="#%02x%02x%02x" % bg, ink_h=round(bh / scale, 1), ink_w=round(bw / scale, 1),
                ink="#%02x%02x%02x" % med, weight=round(len(ink) / (bw * bh), 3))


def main():
    rb, mx, boxes = Image.open(sys.argv[1]), Image.open(sys.argv[2]), json.load(open(sys.argv[3]))
    srb, smx = rb.width / 1512, mx.width / 1512
    print(f"{'element':14s} | {'rb ink_h':>8s} {'mx ink_h':>8s} {'ratio':>5s} | {'rb ink':8s} {'mx ink':8s} | {'rb wt':>5s} {'mx wt':>5s} | {'rb bg':8s} {'mx bg':8s}")
    for name, b in boxes.items():
        a = measure(rb, b["rb"], srb); m = measure(mx, b["mx"], smx)
        ratio = round(m["ink_h"] / a["ink_h"], 2) if a["ink_h"] else 0
        print(f"{name:14s} | {a['ink_h']:8} {m['ink_h']:8} {ratio:5} | {a['ink']:8s} {m['ink']:8s} | {a['weight']:5} {m['weight']:5} | {a['bg']:8s} {m['bg']:8s}")


main()
