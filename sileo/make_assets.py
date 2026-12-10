#!/usr/bin/env python3
"""Generate the committed app icon and Sileo source icon.

Run from anywhere:  python sileo/make_assets.py
Requires Pillow (only at asset-authoring time; CI uses the PNGs already in git).
"""

from pathlib import Path
import math

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "ios" / "app"
ASSETS = ROOT / "sileo" / "assets"

INK = (7, 10, 8)
PANEL = (18, 26, 21)
SIGNAL = (201, 247, 90)
SIGNAL_SOFT = (108, 134, 54)

SS = 4  # supersample factor


def radar_icon(size: int) -> Image.Image:
    n = 1024 * SS
    img = Image.new("RGB", (n, n), INK)
    px = img.load()

    # subtle radial field, not a glow: centre 6% lighter than the corners
    cx = cy = n / 2
    max_d = math.hypot(cx, cy)
    for y in range(0, n, 2):
        for x in range(0, n, 2):
            d = math.hypot(x - cx, y - cy) / max_d
            t = max(0.0, 1.0 - d) ** 2
            c = tuple(int(INK[i] + (PANEL[i] - INK[i]) * t * 1.5) for i in range(3))
            for dy in range(2):
                for dx in range(2):
                    if x + dx < n and y + dy < n:
                        px[x + dx, y + dy] = c

    layer = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)

    def ring(r, alpha, width):
        box = [cx - r, cy - r, cx + r, cy + r]
        d.ellipse(box, outline=SIGNAL + (alpha,), width=width)

    ring(n * 0.20, 150, int(4 * SS))
    ring(n * 0.34, 90, int(3 * SS))
    ring(n * 0.48, 50, int(2 * SS))

    # sweep wedge, the one moving part of a radar
    box = [cx - n * 0.48, cy - n * 0.48, cx + n * 0.48, cy + n * 0.48]
    d.pieslice(box, start=-58, end=-16, fill=SIGNAL + (26,))
    d.line([(cx, cy), (cx + n * 0.48 * math.cos(-0.30),
                        cy + n * 0.48 * math.sin(-0.30))],
           fill=SIGNAL + (110,), width=int(3 * SS))

    # crosshair
    arm = n * 0.055
    gap = n * 0.014
    w = int(3 * SS)
    for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        d.line([(cx + dx * gap, cy + dy * gap),
                (cx + dx * arm, cy + dy * arm)],
               fill=SIGNAL + (220,), width=w)

    r = n * 0.012
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=SIGNAL + (255,))

    # corner registration ticks
    m = n * 0.09
    l = n * 0.035
    tw = int(2 * SS)
    for x0, y0, x1, y1 in (
        (m, m, m + l, m), (m, m, m, m + l),
        (n - m, m, n - m - l, m), (n - m, m, n - m, m + l),
        (m, n - m, m + l, n - m), (m, n - m, m, n - m - l),
        (n - m, n - m, n - m - l, n - m), (n - m, n - m, n - m, n - m - l),
    ):
        d.line([(x0, y0), (x1, y1)], fill=SIGNAL_SOFT + (180,), width=tw)

    img = Image.alpha_composite(img.convert("RGBA"), layer).convert("RGB")
    return img.resize((size, size), Image.LANCZOS)


def main():
    APP.mkdir(parents=True, exist_ok=True)
    ASSETS.mkdir(parents=True, exist_ok=True)

    radar_icon(120).save(APP / "AppIcon60x60@2x.png", optimize=True)
    radar_icon(180).save(APP / "AppIcon60x60@3x.png", optimize=True)
    radar_icon(1024).save(APP / "AppIcon1024.png", optimize=True)
    radar_icon(512).save(ASSETS / "CydiaIcon.png", optimize=True)
    print("wrote app icons and sileo/assets/CydiaIcon.png")


if __name__ == "__main__":
    main()
