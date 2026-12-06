#!/usr/bin/env python3
"""Génère firmware/main/ui_assets.c/.h : anneaux HUD, logo et icônes météo.

Les icônes météo sont les emojis affichés par le dashboard (WEATHER_META dans
web/app.js), rendus depuis la police emoji de macOS. Nécessite Pillow.

Usage : gen-assets.py /chemin/vers/mission-control
"""
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

EMOJI_FONT = "/System/Library/Fonts/Apple Color Emoji.ttc"
EMOJI_STRIKE = 160  # seule taille bitmap assez grande de la police
OUT = Path(__file__).resolve().parent.parent / "firmware" / "main"
CYAN = (0x22, 0xD3, 0xEE)

WEATHER = {
    "sun": "☀",
    "sun_cloud": "\U0001F324",
    "cloud": "☁",
    "rain_light": "\U0001F326",
    "rain_heavy": "⛈",
}


def emoji(char, size):
    font = ImageFont.truetype(EMOJI_FONT, EMOJI_STRIKE)
    canvas = Image.new("RGBA", (240, 240), (0, 0, 0, 0))
    ImageDraw.Draw(canvas).text((120, 120), char, font=font, embedded_color=True, anchor="mm")
    box = canvas.getbbox()
    if not box:
        raise SystemExit(f"emoji vide : U+{ord(char):04X}")
    glyph = canvas.crop(box)
    side = max(glyph.size)
    square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    square.paste(glyph, ((side - glyph.width) // 2, (side - glyph.height) // 2))
    return square.resize((size, size), Image.LANCZOS)


def ring(size, radius, width, dash, gap, opacity):
    """Anneau pointillé d'un viewBox SVG 100x100, suréchantillonné."""
    scale = 8
    big = size * scale
    unit = big / 100
    img = Image.new("L", (big, big), 0)
    draw = ImageDraw.Draw(img)
    r = (radius + width / 2) * unit
    box = (big / 2 - r, big / 2 - r, big / 2 + r, big / 2 + r)
    circumference = 2 * math.pi * radius
    pos = 0.0
    while pos < circumference - dash / 2:
        start = pos / circumference * 360
        end = min(pos + dash, circumference) / circumference * 360
        draw.arc(box, start, end, fill=int(255 * opacity), width=max(1, round(width * unit)))
        pos += dash + gap
    alpha = img.resize((size, size), Image.LANCZOS)
    out = Image.new("RGBA", (size, size), CYAN + (0,))
    out.putalpha(alpha)
    return out


def robot(size):
    """Robot « grokbot » de web/index.html, recadré sur son dessin."""
    scale = 8
    big = size * scale
    unit = big / 44  # carré de 44 unités du viewBox, de (28, 22) à (72, 66)
    img = Image.new("L", (big, big), 0)
    draw = ImageDraw.Draw(img)

    def xy(x, y):
        return ((x - 28) * unit, (y - 22) * unit)

    def dot(x, y, r):
        draw.ellipse((*xy(x - r, y - r), *xy(x + r, y + r)), fill=255)

    stroke = round(2.5 * unit)
    draw.rounded_rectangle((*xy(32.75, 36.75), *xy(67.25, 65.25)), radius=5 * unit,
                           outline=255, width=stroke)
    draw.line((*xy(50, 38), *xy(50, 29)), fill=255, width=stroke)
    draw.line((*xy(43, 58), *xy(57, 58)), fill=255, width=stroke)
    for x, y in ((50, 26), (43, 48), (57, 48)):
        dot(x, y, 3)
    out = Image.new("RGBA", (size, size), CYAN + (0,))
    out.putalpha(img.resize((size, size), Image.LANCZOS))
    return out


def to_c(name, img):
    r, g, b, a = img.split()
    data = Image.merge("RGBA", (b, g, r, a)).tobytes()  # ARGB8888 LVGL : B,G,R,A
    lines = [", ".join(f"0x{v:02x}" for v in data[i:i + 16]) + ","
             for i in range(0, len(data), 16)]
    w, h = img.size
    return (f"static const uint8_t {name}_map[] = {{\n    " + "\n    ".join(lines) + "\n};\n"
            f"const lv_image_dsc_t {name} = {{\n"
            f"    .header = {{ .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_ARGB8888,\n"
            f"                .w = {w}, .h = {h}, .stride = {w * 4} }},\n"
            f"    .data_size = sizeof({name}_map),\n"
            f"    .data = {name}_map,\n}};\n")


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    logo = Image.open(Path(sys.argv[1]) / "web" / "logo.png").convert("RGBA")

    images = {
        "img_ring_outer": ring(96, 46, 1.6, 5, 7, 0.9),
        "img_ring_tick": ring(96, 40, 1.4, 1.4, 10.6, 0.75),
        "img_logo": logo.resize((60, 60), Image.LANCZOS),
        "img_robot": robot(60),
        "img_drop": emoji("\U0001F4A7", 14),
    }
    for key, char in WEATHER.items():
        for size in (24, 40, 96):
            images[f"img_wx_{key}_{size}"] = emoji(char, size)

    header = ["// Généré par scripts/gen-assets.py : ne pas modifier à la main.",
              "#pragma once", "", '#include "lvgl.h"', ""]
    header += [f"extern const lv_image_dsc_t {name};" for name in images]
    (OUT / "ui_assets.h").write_text("\n".join(header) + "\n", encoding="utf-8")
    source = ['// Généré par scripts/gen-assets.py : ne pas modifier à la main.',
              '#include "ui_assets.h"', ""]
    source += [to_c(name, img) for name, img in images.items()]
    (OUT / "ui_assets.c").write_text("\n".join(source), encoding="utf-8")

    if "--preview" in sys.argv:
        return
    print(f"{len(images)} images, {sum(i.width * i.height * 4 for i in images.values()) // 1024} Ko")


if __name__ == "__main__":
    main()
