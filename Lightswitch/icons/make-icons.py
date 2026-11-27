#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Draws Lightswitch's icons: a sun (a disc with eight rounded rays).
#   app.ico                  the program icon: the sun by itself, yellow shading to amber, with a
#                            thin darker edge so it reads on a light Start menu as on a dark one
#   tray-hdr-on-dark.ico     the notification area icon while HDR is on, for a dark taskbar: the
#                            warm yellow sun
#   tray-hdr-on-light.ico    the same for a light taskbar: a deeper amber sun
#   tray-hdr-off-dark.ico    while HDR is off (or there is no HDR display), for a dark taskbar: the
#                            same sun in grey (not an outline: a ring with rays reads as a gear)
#   tray-hdr-off-light.ico   the same for a light taskbar, in a darker grey
# The tray suns carry a faint halo in a darker tone so they stay readable on any taskbar colour.
# Every file holds 16, 20, 24, 32, 48 and 256 px (and the sizes in between Windows asks for at
# other DPI settings). Drawn in 16 px design units with supersampling.
# Requires Pillow; run from this folder:  python make-icons.py

import math
import os
from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SS = 16  # supersampling

APP_SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
TRAY_SIZES = [16, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 80, 256]

SUN = (255, 204, 38)       # the sun on a dark ground
AMBER = (232, 156, 0)      # the sun on a light ground
OFF_ON_DARK = (150, 150, 150)   # the grey sun on a dark taskbar
OFF_ON_LIGHT = (128, 128, 128)  # ... and on a light one
APP_TOP = (255, 224, 92)   # the program icon's sun, from its top ...
APP_BOTTOM = (247, 162, 0)  # ... to its bottom
APP_EDGE = (176, 104, 0)   # its thin edge


def sun_mask(size, scale=1.0):
    """The sun as an L-mode mask at `size` px: a core disc and eight rays with rounded ends.

    Design in 16 units around the centre: core radius 3.1, rays from 5.0 to 7.0, 1.55 wide.
    `scale` shrinks the whole glyph."""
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


def app(size):
    """The sun by itself: no tile behind it. Yellow at the top shading to amber at the bottom,
    inside a thin darker edge on the larger sizes (the small ones get a faint one: a full edge
    a pixel wide would be a third of a ray)."""
    # Small sizes fill the square so the rays still read; large ones keep a little air
    scale = 0.97 if size <= 24 else 0.9
    mask = sun_mask(size, scale)
    edge_px = max(1, round(size / 64))
    edge_alpha = 0.8 if size >= 64 else 0.45 if size >= 40 else 0.28
    wide = mask.filter(ImageFilter.MaxFilter(edge_px * 2 + 1))
    out = Image.new("RGBA", (size, size), APP_EDGE + (0,))
    edge = Image.new("RGBA", (size, size), APP_EDGE + (0,))
    edge.putalpha(wide.point(lambda v: int(v * edge_alpha)))
    out.alpha_composite(edge)
    grad = Image.new("RGBA", (size, size))
    px = grad.load()
    for y in range(size):
        t = y / max(1, size - 1)
        row = tuple(int(APP_TOP[i] + (APP_BOTTOM[i] - APP_TOP[i]) * t) for i in range(3)) + (255,)
        for x in range(size):
            px[x, y] = row
    grad.putalpha(mask)
    out.alpha_composite(grad)
    # (nothing outside the widened glyph)
    out.putalpha(ImageChops.multiply(out.getchannel("A"), wide.point(lambda v: 255 if v else 0)))
    return out


def save(name, frames, sizes):
    path = os.path.join(HERE, name)
    frames[-1].save(path, format="ICO", sizes=[(s, s) for s in sizes], append_images=frames[:-1])
    print("wrote", name, "with sizes", sizes)


if __name__ == "__main__":
    save("app.ico", [app(s) for s in APP_SIZES], APP_SIZES)
    save("tray-hdr-on-dark.ico", [tray(s, SUN, (0, 0, 0), 60) for s in TRAY_SIZES], TRAY_SIZES)
    save("tray-hdr-on-light.ico", [tray(s, AMBER, (110, 70, 0), 45) for s in TRAY_SIZES], TRAY_SIZES)
    save("tray-hdr-off-dark.ico", [tray(s, OFF_ON_DARK, (0, 0, 0), 60) for s in TRAY_SIZES], TRAY_SIZES)
    save("tray-hdr-off-light.ico", [tray(s, OFF_ON_LIGHT, (70, 70, 70), 40) for s in TRAY_SIZES], TRAY_SIZES)
