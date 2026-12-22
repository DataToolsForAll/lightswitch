#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Lightswitch contributors
# Draws side.bmp, the picture on the left of the installer's first and last page: the program's
# sun on a plain dark ground. Twice the size NSIS shows at 100 % scale, so it stays sharp on
# larger ones; 256 colors, which is all it needs.
# Requires Pillow; run from any folder:  python installer/make-side.py
import importlib.util
import os
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("icons", os.path.join(HERE, "..", "Lightswitch", "icons", "make-icons.py"))
icons = importlib.util.module_from_spec(spec)
spec.loader.exec_module(icons)

WIDTH, HEIGHT = 328, 628
GROUND = (32, 36, 44)
SUN = 208

side = Image.new("RGBA", (WIDTH, HEIGHT), GROUND + (255,))
side.alpha_composite(icons.app(SUN), ((WIDTH - SUN) // 2, 120))
side.convert("RGB").quantize(256, dither=Image.Dither.NONE).save(os.path.join(HERE, "side.bmp"))
print("wrote side.bmp")
