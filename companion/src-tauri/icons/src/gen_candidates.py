#!/usr/bin/env python3
"""生成鱼缸 Companion 图标候选 A/B/C：SVG 源 -> PNG -> ICO，并拼 preview.png。用法：python3 gen.py"""
import io
import struct
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

if "-h" in sys.argv or "--help" in sys.argv:
    print("用法：python3 gen.py  生成 A/B/C 三版 svg、png、ico 和 preview.png 到输出目录")
    sys.exit(0)

OUT = Path("logo-candidates")
BODY = ("M66.42,297.78c-38.87,86.15,43.9,107.75,104.95,57.33,17.94,56.54,85.28,14.37,109.42-29.43,"
        "53.23-96.53,31.73-195.01,26.21-215.32-37.84-138.52-226.95-138.66-259.5.71-7.6,24.39-7.73,52.13-12.04,80.93"
        "-2.17,14.52-3.7,23.79-9.32,39.07-3.23,8.78-7.68,16.58-14.66,29.73-13.8,21.1.25,64.24,54.93,36.99h0Z")
EYE1 = ("M178.76,170.3c-15.52,0-17.84-18.55-17.84-29.61,0-9.98,1.79-17.91,5.18-22.94,2.98-4.42,7.24-6.67,12.67-6.67"
        "s10.07,2.28,13.36,6.78c3.74,5.12,5.71,13.02,5.71,22.83,0,18.54-7.13,29.61-19.07,29.61h0Z")
EYE2 = ("M242.59,170.3c-15.52,0-17.84-18.55-17.84-29.61,0-9.98,1.79-17.91,5.18-22.94,2.98-4.42,7.24-6.67,12.67-6.67"
        "s10.07,2.28,13.36,6.78c3.74,5.12,5.71,13.02,5.71,22.83,0,18.54-7.13,29.61-19.07,29.61h0Z")
WHITE, EYE = "#FFFFFF", "#0B2545"
GREEN, ORANGE = "#35D07F", "#FF9F1C"


def ghost(tx, ty, s):
    return (f'<g transform="translate({tx},{ty}) scale({s})"><path d="{BODY}" fill="{WHITE}"/>'
            f'<path d="{EYE1}" fill="{EYE}"/><path d="{EYE2}" fill="{EYE}"/></g>')


def weed(d, w=26):
    return f'<path d="{d}" fill="none" stroke="{GREEN}" stroke-width="{w}" stroke-linecap="round" stroke-linejoin="round"/>'


def svg(inner, defs=""):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512">'
            f'<defs>{defs}</defs>{inner}</svg>\n')


# 小尺寸（16/24/32）只留小鬼加底色，小鬼放大
SMALL = {"A": ("#1E88E5", 0.98), "B": ("#0B5CAD", 0.98), "C": None}
A_BG, B_BG, C_NAVY, C_WATER = "#1E88E5", "#0B5CAD", "#0F2A4A", "#2FB8E8"


def full(v):
    if v == "A":
        return svg(f'<rect width="512" height="512" rx="112" fill="{A_BG}"/>'
                   + weed("M104,476 C60,420 148,390 100,326 C80,298 96,276 110,262")
                   + weed("M410,476 C452,426 372,396 412,336 C430,308 416,284 400,270")
                   + ghost(146, 62, 0.70))
    if v == "B":
        fish = (f'<g fill="{ORANGE}"><ellipse cx="372" cy="388" rx="64" ry="42"/>'
                f'<path d="M424,388 L480,346 L480,430 Z"/></g><circle cx="344" cy="378" r="9" fill="{EYE}"/>')
        bub = ''.join(f'<circle cx="{x}" cy="{y}" r="{r}" fill="none" stroke="#BFE6FF" stroke-width="12"/>'
                      for x, y, r in ((420, 120, 26), (458, 182, 15)))
        return svg(f'<rect width="512" height="512" rx="112" fill="{B_BG}"/>'
                   + ghost(60, 70, 0.70) + fish + bub)
    water = f'<circle cx="256" cy="262" r="214" fill="{C_WATER}"/>'
    clip = '<clipPath id="c"><circle cx="256" cy="262" r="214"/></clipPath>'
    weeds = (f'<g clip-path="url(#c)">'
             + weed("M150,490 C110,430 190,400 148,346 C132,322 144,300 156,290", 24)
             + weed("M368,490 C406,436 332,408 366,356 C380,334 370,314 358,304", 24) + '</g>')
    return svg(f'<rect width="512" height="512" rx="112" fill="{C_NAVY}"/>' + water
               + weeds + ghost(158, 98, 0.62)
               + f'<circle cx="256" cy="262" r="214" fill="none" stroke="#EAF6FF" stroke-width="14"/>', clip)


def small(v):
    if v == "C":
        return svg(f'<rect width="512" height="512" rx="112" fill="{C_NAVY}"/>'
                   f'<circle cx="256" cy="256" r="226" fill="{C_WATER}"/>' + ghost(112, 60, 0.80))
    bg, s = SMALL[v]
    return svg(f'<rect width="512" height="512" rx="112" fill="{bg}"/>'
               + ghost((512 - 322.47 * s) / 2, (512 - 388.86 * s) / 2, s))


def render(src, px):
    data = subprocess.run(["rsvg-convert", "-w", str(px), "-h", str(px)], input=src.encode(),
                          check=True, capture_output=True).stdout
    return Image.open(io.BytesIO(data)).convert("RGBA")


def write_ico(path, imgs):
    blobs = []
    for im in imgs:
        b = io.BytesIO()
        im.save(b, "PNG")
        blobs.append(b.getvalue())
    head = struct.pack("<HHH", 0, 1, len(imgs))
    off = 6 + 16 * len(imgs)
    ent = b""
    for im, b in zip(imgs, blobs):
        w = im.width
        ent += struct.pack("<BBBBHHII", 0 if w >= 256 else w, 0 if w >= 256 else w, 0, 0, 1, 32, len(b), off)
        off += len(b)
    path.write_bytes(head + ent + b"".join(blobs))


SIZES = [16, 24, 32, 48, 64, 128, 256]
imgs_by = {}
for v in "ABC":
    d = OUT / v
    d.mkdir(parents=True, exist_ok=True)
    f, s = full(v), small(v)
    (d / f"aquarium-{v}.svg").write_text(f, encoding="utf-8")
    (d / f"aquarium-{v}-small.svg").write_text(s, encoding="utf-8")
    ico, got = [], {}
    for px in SIZES + [512, 1024]:
        im = render(s if px <= 32 else f, px)
        im.save(d / f"aquarium-{v}-{px}.png")
        got[px] = im
        if px in SIZES:
            ico.append(im)
    write_ico(d / f"aquarium-{v}.ico", ico)
    imgs_by[v] = got

# preview
try:
    F = ImageFont.truetype("/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf", 34)
    f2 = ImageFont.truetype("/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", 15)
except OSError:
    F = f2 = ImageFont.load_default()
CW, H = 500, 1280
P = Image.new("RGB", (CW * 3 + 40, H), (110, 118, 130))
dr = ImageDraw.Draw(P)
DARK, LIGHT = (32, 32, 36), (243, 243, 245)
for i, v in enumerate("ABC"):
    x0 = 20 + i * CW
    dr.text((x0 + 10, 14), v, font=F, fill="white")
    g = imgs_by[v]
    y = 70
    for label, scale, sizes in (("1:1", 1, (256, 48, 32, 16)), ("x4 nearest", 4, (48, 32, 16))):
        dr.text((x0 + 10, y), label, font=f2, fill="white")
        y += 24
        for bg in (DARK, LIGHT):
            h = max(sizes) * scale + 30
            dr.rounded_rectangle((x0, y, x0 + CW - 20, y + h), 6, fill=bg)
            x = x0 + 16
            for s in sizes:
                im = g[s]
                if scale > 1:
                    im = im.resize((s * scale, s * scale), Image.NEAREST)
                P.paste(im, (x, y + (h - im.height) // 2), im)
                x += im.width + 18
            y += h + 12
        y += 10
P.save(OUT / "preview.png")
print("ok", OUT)
