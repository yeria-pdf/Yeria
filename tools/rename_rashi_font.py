"""The letters of Rashi that come with Yeria: Noto Rashi Hebrew (OFL) under a name of its own.

Many computers have a "Noto Rashi Hebrew" of their own, in other weights: a Word file that carries the font would be shown
with that one. python tools/rename_rashi_font.py REGULAR.ttf BOLD.ttf  (needs fontTools; writes resources/fonts)
"""
import os
import sys

from fontTools.ttLib import TTFont

FAMILY = "Yeria Rashi"
for path, style in zip(sys.argv[1:3], ("Regular", "Bold")):
    f = TTFont(path)
    names = f["name"]
    said = {1: FAMILY, 2: style, 3: f"{FAMILY} {style} (Noto Rashi Hebrew)", 4: f"{FAMILY} {style}", 6: f"YeriaRashi-{style}"}
    for r in list(names.names):
        if r.nameID in said:
            r.string = said[r.nameID]
        elif r.nameID in (16, 17, 21, 22, 25):
            names.removeNames(nameID=r.nameID)
    os2 = f["OS/2"]
    os2.ulCodePageRange1 |= 1 << 5  # (Hebrew)
    f.save(os.path.join(os.path.dirname(__file__), "..", "resources", "fonts", f"YeriaRashi-{style}.ttf"))
