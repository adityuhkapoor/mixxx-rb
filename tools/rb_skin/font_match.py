#!/usr/bin/env python3
"""Score candidate fonts against text cropped from a rekordbox capture.

Renders the exact string in each font, scales it to the crop's ink box and
reports width error and pixel mismatch (lower = better match)."""
import sys
from PIL import Image, ImageDraw, ImageFont, ImageChops

CANDIDATES = [
    ("Arial", "/System/Library/Fonts/Supplemental/Arial.ttf", 0, None),
    ("Arial Bold", "/System/Library/Fonts/Supplemental/Arial Bold.ttf", 0, None),
    ("Helvetica", "/System/Library/Fonts/Helvetica.ttc", 0, None),
    ("Helvetica Bold", "/System/Library/Fonts/Helvetica.ttc", 1, None),
    ("Helvetica Neue", "/System/Library/Fonts/HelveticaNeue.ttc", 0, None),
    ("Helvetica Neue Bold", "/System/Library/Fonts/HelveticaNeue.ttc", 1, None),
    ("Helvetica Neue Medium", "/System/Library/Fonts/HelveticaNeue.ttc", 10, None),
    ("SF Regular", "/System/Library/Fonts/SFNS.ttf", 0, b"Regular"),
    ("SF Semibold", "/System/Library/Fonts/SFNS.ttf", 0, b"Semibold"),
    ("SF Bold", "/System/Library/Fonts/SFNS.ttf", 0, b"Bold"),
    ("Lucida Grande", "/System/Library/Fonts/LucidaGrande.ttc", 0, None),
    ("Lucida Grande Bold", "/System/Library/Fonts/LucidaGrande.ttc", 1, None),
]


def ink(img, thresh=110):
    m = img.point(lambda v: 255 if v > thresh else 0)
    return m.crop(m.getbbox()) if m.getbbox() else m


def render(text, path, idx, var, size):
    f = ImageFont.truetype(path, size, index=idx)
    if var:
        try:
            f.set_variation_by_name(var)
        except Exception:
            pass
    w = int(f.getlength(text)) + 20
    im = Image.new("L", (w, size * 2), 0)
    ImageDraw.Draw(im).text((10, size // 2), text, fill=255, font=f)
    return im


def score(target, text):
    t = ink(target)
    out = []
    for name, path, idx, var in CANDIDATES:
        try:
            r = ink(render(text, path, idx, var, 80))
        except Exception as e:
            continue
        # scale rendering to target ink height, compare width + shape
        s = t.height / r.height
        rw = r.width * s
        width_err = (rw - t.width) / t.width
        rr = r.resize((t.width, t.height))
        diff = ImageChops.difference(rr, t)
        mismatch = sum(1 for v in diff.getdata() if v > 128) / (t.width * t.height)
        tw = sum(1 for v in t.getdata() if v > 128) / (t.width * t.height)
        rwt = sum(1 for v in rr.getdata() if v > 128) / (t.width * t.height)
        out.append((abs(width_err) + mismatch, name, width_err, mismatch, rwt - tw))
    for total, name, we, mm, wt in sorted(out)[:6]:
        print(f"  {name:22s} width {we:+.3f}  mismatch {mm:.3f}  weight {wt:+.3f}")


for crop, text in [a.split("=", 1) for a in sys.argv[1:]]:
    print(f"{crop}: {text!r}")
    score(Image.open(crop).convert("L"), text)
