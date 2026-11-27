#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Draws Lightswitch's icons: a light switch (a rounded wall plate with a rocker, its upper half
# pressed in and lit).
#   app.ico            the program icon: the switch on a rounded tile shading from deep blue to violet
#   tray-on-dark.ico   the notification area icon for a dark taskbar: white plate, yellow rocker
#   tray-on-light.ico the same for a light taskbar: near-black plate, amber rocker
# Every file holds 16, 20, 24, 32, 48 and 256 px (and the sizes in between Windows asks for at
# other DPI settings). Drawn in 16 px design units with supersampling; the small sizes snap to
# whole pixels so the plate's edge and the rocker stay crisp in the tray.
# Requires Pillow; run from this folder:  python make-icons.py

import os
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SS = 16  # supersampling

APP_SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
TRAY_SIZES = [16, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 80, 256]

TOP = (20, 28, 60)       # the tile, as the earlier icon had it
BOTTOM = (88, 48, 150)
LIT = (255, 204, 38)      # the rocker's lit half


def snap(v, size):
    """Round a 16-unit coordinate to whole output pixels at small sizes (crisp edges)."""
    px = v * size / 16.0
    if size <= 32:
        px = round(px)
    return px * SS


def switch_mask(size, plate_rgb_alpha=False):
    """Masks (supersampled, L mode) for the plate ring, the slot and the lit rocker half.

    Design in 16 units: plate 3..13 x 1..15 (radius 2.2), stroke 1.6; slot 5.5..10.5 x 3.6..12.4;
    the rocker's lit (pressed) upper half fills the slot's top half, the lower half is drawn as
    an outline only, so on and off read even at 16 px."""
    S = size * SS
    u = lambda v: snap(v, size)
    stroke = max(SS, u(1.6) if size > 16 else SS * 1.0)
    plate = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(plate)
    box = [u(3), u(1), u(13) - 1, u(15) - 1]
    d.rounded_rectangle(box, radius=u(2.2), fill=255)
    inner = [box[0] + stroke, box[1] + stroke, box[2] - stroke, box[3] - stroke]
    d.rounded_rectangle(inner, radius=max(1, u(2.2) - stroke), fill=0)
    # the rocker's frame (lower half outline) and its lit upper half
    slot = [u(5.5), u(3.6), u(10.5) - 1, u(12.4) - 1]
    mid = (slot[1] + slot[3]) / 2
    rocker_line = max(SS, stroke * 0.8)
    d.rounded_rectangle([slot[0], mid, slot[2], slot[3]], radius=u(0.8), outline=255, width=int(rocker_line))
    lit = Image.new("L", (S, S), 0)
    ImageDraw.Draw(lit).rounded_rectangle([slot[0], slot[1], slot[2], mid + rocker_line], radius=u(0.8), fill=255)
    return plate, lit


def down(mask, size):
    return mask.resize((size, size), Image.LANCZOS)


def tray(size, plate_rgb, lit_rgb, halo_rgb, halo_alpha):
    plate, lit = switch_mask(size)
    plate, lit = down(plate, size), down(lit, size)
    both = Image.new("L", (size, size), 0)
    both.paste(255, (0, 0), plate)
    both.paste(255, (0, 0), lit)
    # A faint halo in the opposite colour keeps it readable on any taskbar colour (like the old icons)
    halo_px = max(1, round(size / 16))
    halo = both.filter(ImageFilter.MaxFilter(halo_px * 2 + 1)).point(lambda v: min(v, halo_alpha))
    out = Image.new("RGBA", (size, size), halo_rgb + (0,))
    layer = Image.new("RGBA", (size, size), halo_rgb + (0,))
    layer.putalpha(halo)
    out.alpha_composite(layer)
    for mask, rgb in ((plate, plate_rgb), (lit, lit_rgb)):
        g = Image.new("RGBA", (size, size), rgb + (0,))
        g.putalpha(mask)
        out.alpha_composite(g)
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
    """The tile with a solid white plate, a dark slot and the lit rocker half."""
    img = tile(size)
    S = size * SS
    u = lambda v: snap(v, size)
    # On the tile the plate is solid (it reads as a wall plate), slightly inset from the tile
    plate = Image.new("L", (S, S), 0)
    pd = ImageDraw.Draw(plate)
    pbox = [u(3.5), u(1.5), u(12.5) - 1, u(14.5) - 1]
    pd.rounded_rectangle(pbox, radius=u(2), fill=255)
    slot = [u(5.5), u(3.5), u(10.5) - 1, u(12.5) - 1]
    slot_mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(slot_mask).rounded_rectangle(slot, radius=u(0.9), fill=255)
    mid = (slot[1] + slot[3]) / 2
    lit = Image.new("L", (S, S), 0)
    inset = max(SS, u(0.6))
    ImageDraw.Draw(lit).rounded_rectangle([slot[0] + inset, slot[1] + inset, slot[2] - inset, mid], radius=u(0.6), fill=255)
    layers = [(plate, (246, 246, 250)), (slot_mask, (40, 36, 70)), (lit, LIT)]
    if size >= 48:
        # a soft shadow under the plate on the large sizes
        sh = down(plate, size).filter(ImageFilter.GaussianBlur(size / 40)).point(lambda v: v * 0.45)
        shadow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
        shadow.putalpha(sh)
        img.alpha_composite(shadow, (0, max(1, size // 64)))
    for mask, rgb in layers:
        g = Image.new("RGBA", (size, size), rgb + (0,))
        g.putalpha(down(mask, size))
        img.alpha_composite(g)
    return img


def save(name, frames, sizes):
    path = os.path.join(HERE, name)
    frames[-1].save(path, format="ICO", sizes=[(s, s) for s in sizes], append_images=frames[:-1])
    print("wrote", name, "with sizes", sizes)


if __name__ == "__main__":
    save("app.ico", [app(s) for s in APP_SIZES], APP_SIZES)
    save("tray-on-dark.ico", [tray(s, (250, 250, 250), LIT, (0, 0, 0), 70) for s in TRAY_SIZES], TRAY_SIZES)
    save("tray-on-light.ico", [tray(s, (28, 28, 32), (214, 140, 0), (255, 255, 255), 70) for s in TRAY_SIZES], TRAY_SIZES)
