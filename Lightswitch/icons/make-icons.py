#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Draws Lightswitch's icons: a yellow sun (a disc with eight rounded rays).
#   app.ico            the program icon: the sun on a rounded tile shading from deep blue to violet
#   tray-on-dark.ico   the notification area icon for a dark taskbar: warm yellow sun
#   tray-on-light.ico the same for a light taskbar: a deeper amber sun
# The tray suns carry a faint halo in a darker tone so they stay readable on any taskbar colour.
# Every file holds 16, 20, 24, 32, 48 and 256 px (and the sizes in between Windows asks for at
# other DPI settings). Drawn in 16 px design units with supersampling.
# Requires Pillow; run from this folder:  python make-icons.py

import math
import os
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SS = 16  # supersampling

APP_SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
TRAY_SIZES = [16, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 80, 256]

TOP = (20, 28, 60)       # the program icon's tile
BOTTOM = (88, 48, 150)
SUN = (255, 204, 38)     # the sun on a dark ground
AMBER = (232, 156, 0)    # the sun on a light ground


def sun_mask(size, scale=1.0):
    """The sun as an L-mode mask at `size` px: a core disc and eight rays with rounded ends.

    Design in 16 units around the centre: core radius 3.1, rays from 5.0 to 7.0, 1.55 wide.
    `scale` shrinks the whole glyph (the program icon leaves a margin for its tile)."""
    S = size * SS
    img = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(img)
    c = S / 2
    u = S / 16.0 * scale

    r_core = 3.1 * u
    d.ellipse([c - r_core, c - r_core, c + r_core, c + r_core], fill=255)

    r_in, r_out, w = 5.0 * u, 7.0 * u, 1.55 * u
    for i in range(8):
        a = i * math.pi / 4
        x0, y0 = c + math.cos(a) * r_in, c + math.sin(a) * r_in
        x1, y1 = c + math.cos(a) * r_out, c + math.sin(a) * r_out
        d.line([x0, y0, x1, y1], fill=255, width=int(round(w)))
        for (x, y) in ((x0, y0), (x1, y1)):
            d.ellipse([x - w / 2, y - w / 2, x + w / 2, y + w / 2], fill=255)

    return img.resize((size, size), Image.LANCZOS)


def tray(size, fg, halo_rgb, halo_alpha):
    mask = sun_mask(size)
    # Halo: the glyph widened by about one pixel per 16, in a darker tone at low opacity
    halo_px = max(1, round(size / 16))
    halo = mask.filter(ImageFilter.MaxFilter(halo_px * 2 + 1)).point(lambda v: min(v, halo_alpha))
    out = Image.new("RGBA", (size, size), halo_rgb + (0,))
    layer = Image.new("RGBA", (size, size), halo_rgb + (0,))
    layer.putalpha(halo)
    out.alpha_composite(layer)
    glyph = Image.new("RGBA", (size, size), fg + (0,))
    glyph.putalpha(mask)
    out.alpha_composite(glyph)
    return out


def tile(size):
    S = size * SS
    grad = Image.new("RGBA", (1, S))
    for y in range(S):
        t = y / (S - 1)
        grad.putpixel((0, y), tuple(int(TOP[i] + (BOTTOM[i] - TOP[i]) * t) for i in range(3)) + (255,))
    grad = grad.resize((S, S))
    mask = Image.new("L", (S, S), 0)
    r = S * 0.22
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=r, fill=255)
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    img.paste(grad, (0, 0), mask)
    rim = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(rim).rounded_rectangle([0, 0, S - 1, S - 1], radius=r, outline=(255, 255, 255, 60), width=max(1, S // 48))
    img.alpha_composite(rim)
    return img.resize((size, size), Image.LANCZOS)


def app(size):
    """The tile with the yellow sun on it, a soft glow behind the sun on the large sizes."""
    img = tile(size)
    # Small sizes fill the tile so the rays still read; large ones keep a margin
    scale = 0.92 if size <= 24 else 0.8
    mask = sun_mask(size, scale)
    if size >= 48:
        glow = mask.filter(ImageFilter.GaussianBlur(size / 18)).point(lambda v: v * 0.55)
        g = Image.new("RGBA", (size, size), SUN + (0,))
        g.putalpha(glow)
        img.alpha_composite(g)
    g = Image.new("RGBA", (size, size), SUN + (0,))
    g.putalpha(mask)
    img.alpha_composite(g)
    return img


def save(name, frames, sizes):
    path = os.path.join(HERE, name)
    frames[-1].save(path, format="ICO", sizes=[(s, s) for s in sizes], append_images=frames[:-1])
    print("wrote", name, "with sizes", sizes)


if __name__ == "__main__":
    save("app.ico", [app(s) for s in APP_SIZES], APP_SIZES)
    save("tray-on-dark.ico", [tray(s, SUN, (0, 0, 0), 60) for s in TRAY_SIZES], TRAY_SIZES)
    save("tray-on-light.ico", [tray(s, AMBER, (110, 70, 0), 45) for s in TRAY_SIZES], TRAY_SIZES)
