#!/usr/bin/env python3
"""从图标 B 的 SVG 源生成 Companion 用的全部图标（icons/ 下）：各尺寸 png、icon.ico、icon.icns、macOS 1024 png。

用法：python3 make_icons.py
需要：rsvg-convert（librsvg）和 Pillow。
源文件：aquarium-B.svg（完整版，>= 48 px 用）、aquarium-B-small.svg（简化版，16/24/32 px 用，只留小鬼加底色）。
gen_candidates.py 是当初生成 A/B/C 三个候选的脚本（输出目录写死在评审目录），留作以后改图标的参考；改 SVG 后用本脚本重出图标。
"""
import io
import struct
import subprocess
import sys
from pathlib import Path

if len(sys.argv) > 1 and sys.argv[1] in ("-h", "-help", "--help", "-?"):
    print(__doc__)
    sys.exit(0)

from PIL import Image

SRC = Path(__file__).resolve().parent
OUT = SRC.parent
FULL = (SRC / "aquarium-B.svg").read_bytes()
SMALL = (SRC / "aquarium-B-small.svg").read_bytes()


def render(px: int) -> Image.Image:
    svg = SMALL if px <= 32 else FULL
    data = subprocess.run(["rsvg-convert", "-w", str(px), "-h", str(px)], input=svg, check=True, capture_output=True).stdout
    return Image.open(io.BytesIO(data)).convert("RGBA")


def png_bytes(im: Image.Image) -> bytes:
    b = io.BytesIO()
    im.save(b, "PNG", optimize=True)
    return b.getvalue()


def write_ico(path: Path, imgs: list[Image.Image]) -> None:
    blobs = [png_bytes(im) for im in imgs]
    head = struct.pack("<HHH", 0, 1, len(imgs))
    off = 6 + 16 * len(imgs)
    ent = b""
    for im, b in zip(imgs, blobs):
        w = 0 if im.width >= 256 else im.width
        ent += struct.pack("<BBBBHHII", w, w, 0, 0, 1, 32, len(b), off)
        off += len(b)
    path.write_bytes(head + ent + b"".join(blobs))


# icns entry type -> pixel size (PNG payload)
ICNS = [("icp4", 16), ("icp5", 32), ("icp6", 64), ("ic07", 128), ("ic08", 256), ("ic09", 512), ("ic10", 1024),
        ("ic11", 32), ("ic12", 64), ("ic13", 256), ("ic14", 512)]


def write_icns(path: Path, by_size: dict[int, Image.Image]) -> None:
    body = b""
    for kind, px in ICNS:
        data = png_bytes(by_size[px])
        body += kind.encode() + struct.pack(">I", 8 + len(data)) + data
    path.write_bytes(b"icns" + struct.pack(">I", 8 + len(body)) + body)


sizes = sorted({16, 24, 32, 48, 64, 128, 256, 512, 1024} | {px for _, px in ICNS})
im = {px: render(px) for px in sizes}
for px in (16, 24, 48, 64):
    im[px].save(OUT / f"{px}x{px}.png", optimize=True)
im[32].save(OUT / "32x32.png", optimize=True)  # also the tray icon (simplified version)
im[128].save(OUT / "128x128.png", optimize=True)
im[256].save(OUT / "128x128@2x.png", optimize=True)
im[512].save(OUT / "icon.png", optimize=True)  # Tauri's default window / Linux icon
im[1024].save(OUT / "icon-macos-1024.png", optimize=True)
write_ico(OUT / "icon.ico", [im[s] for s in (16, 24, 32, 48, 64, 128, 256)])
write_icns(OUT / "icon.icns", im)
print("ok", OUT)
