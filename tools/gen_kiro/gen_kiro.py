#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成彩蛋「Kiro 小鬼」的精灵数据 firmware/aquarium/src/aq_kiro_assets.c 和 include/aq_kiro_assets.h。

输入：assets/kiro/AWS_KIRO_Ghost_Outline.svg（取自键盘仓库 firmware/assets/，Kiro 小鬼轮廓，赛博鱼缸允许使用）。
做法：用 rsvg-convert 把 SVG 栅格化成 48 px 高，按线条/眼睛/身体分层，生成
      白天版（白色小鬼、海军蓝描边）和夜间版（霓虹青白描边 + 紫色发光、青色眼睛），各 4 帧：
      0..5 是裙边飘动循环的 6 个相位（只有下 30% 的裙边做亚像素线性插值的低频水平位移，起始行位移为 0，
      上身和轮廓上部不动），6..11 是同相位加眨眼。每帧 46x54 像素（四周各留 3 px 给发光），RGB565 + 8 位透明度。
      同时把源文件的 sha256 写入 assets/kiro/SHA256SUMS。

用法：
  python3 tools/gen_kiro/gen_kiro.py [--check] [--png <目录>]
  -h, -help, --help, -?   显示本用法

--check：只检查生成结果与已提交文件一致，不写文件，不一致时退出码 1。
--png：另存各帧的 4 倍放大预览图（需要 Pillow）。
需要：rsvg-convert、Pillow、numpy。找不到 rsvg-convert 时，--check 直接通过。
"""
import hashlib
import io
import math
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SVG = os.path.join(ROOT, "assets", "kiro", "AWS_KIRO_Ghost_Outline.svg")
SUMS = os.path.join(ROOT, "assets", "kiro", "SHA256SUMS")
OUT_C = os.path.join(ROOT, "firmware", "aquarium", "src", "aq_kiro_assets.c")
OUT_H = os.path.join(ROOT, "firmware", "aquarium", "include", "aq_kiro_assets.h")
H0 = 48
PAD = 3
NH = 6          # 裙边飘动循环帧数
NF = 2 * NH     # 另有 NH 帧是同相位的眨眼


def rasterize():
    from PIL import Image
    png = subprocess.run(["rsvg-convert", "-h", str(H0), SVG], check=True, capture_output=True).stdout
    return Image.open(io.BytesIO(png)).convert("RGBA")


def label(mask):
    """4 连通域标记，返回 (labels, count)。"""
    import numpy as np
    h, w = mask.shape
    lab = np.zeros((h, w), dtype=int)
    n = 0
    for y in range(h):
        for x in range(w):
            if mask[y, x] and not lab[y, x]:
                n += 1
                stack = [(y, x)]
                lab[y, x] = n
                while stack:
                    cy, cx = stack.pop()
                    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                        ny, nx = cy + dy, cx + dx
                        if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and not lab[ny, nx]:
                            lab[ny, nx] = n
                            stack.append((ny, nx))
    return lab, n


def dilate(mask, r):
    import numpy as np
    out = mask.copy()
    for _ in range(r):
        o = out.copy()
        o[1:, :] |= out[:-1, :]
        o[:-1, :] |= out[1:, :]
        o[:, 1:] |= out[:, :-1]
        o[:, :-1] |= out[:, 1:]
        out = o
    return out


def layers(im):
    """返回 (alpha, outline, eyes, body)，都是 0..1 的 float 数组（含 PAD 边）。眼睛 = 与外轮廓不连通的深色块。"""
    import numpy as np
    a = np.asarray(im).astype(float)
    a = np.pad(a, ((PAD, PAD), (PAD, PAD), (0, 0)))
    alpha = a[..., 3] / 255.0
    lum = a[..., :3].mean(axis=2) / 255.0
    ink = alpha * (1.0 - lum)               # 描边和眼睛的墨色权重
    dark = ink > 0.45
    lab, n = label(dark)
    sizes = [(lab == i).sum() for i in range(1, n + 1)]
    outline_id = 1 + sizes.index(max(sizes))
    em = dilate(dark & (lab != outline_id), 1) & ~(lab == outline_id)
    eyes = np.where(em, ink, 0.0)
    outline = np.where(em, 0.0, ink)
    body = np.clip(alpha - ink, 0.0, 1.0)
    return alpha, outline, eyes, body


HEM_AMP = 1.6   # 裙边最下端的最大水平位移（像素）


def hem_dx(y, phase, h):
    """第 y 行的水平位移（浮点像素）。起始行为 0，位移随高度线性长大，整个裙边高度内只有半个空间周期，
    所以相邻行的位移差 <= HEM_AMP * (1 + pi) / 裙边行数 < 0.5 px。"""
    y0 = PAD + H0 * 0.70
    k = (y - y0) / max(1.0, PAD + H0 - y0)
    if k <= 0.0:
        return 0.0
    return HEM_AMP * k * math.sin(phase + math.pi * k)


def shift_hem(arr, phase):
    """下 30% 的行按低频正弦做亚像素（线性插值）水平位移，模拟裙边飘动；起始行以上不动。"""
    import numpy as np
    out = np.zeros_like(arr)
    h, w = arr.shape[:2]
    xs = np.arange(w, dtype=float)
    for y in range(h):
        dx = hem_dx(y, phase, h)
        if dx == 0.0:
            out[y] = arr[y]
        else:  # out[x] = arr[x - dx]，两侧补 0
            out[y] = np.interp(xs - dx, xs, arr[y], left=0.0, right=0.0)
    return out


def blur(arr, r):
    import numpy as np
    from PIL import Image, ImageFilter
    im = Image.fromarray((np.clip(arr, 0, 1) * 255).astype("uint8"))
    return np.asarray(im.filter(ImageFilter.GaussianBlur(r))).astype(float) / 255.0


def over(dst_rgb, dst_a, rgb, a):
    """straight-alpha 'over'。"""
    import numpy as np
    oa = a + dst_a * (1 - a)
    safe = np.where(oa > 1e-6, oa, 1.0)
    orgb = (np.array(rgb)[None, None, :] * a[..., None] + dst_rgb * (dst_a * (1 - a))[..., None]) / safe[..., None]
    return orgb, oa


def compose(theme, alpha, outline, eyes, body, blink):
    import numpy as np
    h, w = alpha.shape
    yy = np.linspace(0.0, 1.0, h)[:, None] * np.ones((1, w))
    if theme == 0:  # day: white body, faint lavender shade at the bottom, navy outline and eyes
        rgb = np.stack([255 - 40 * yy, 255 - 32 * yy, 255 - 8 * yy], axis=2)
        al = alpha.copy()
        rgb, al = over(rgb, al, (36, 48, 112), np.clip(outline, 0, 1))
        if not blink:
            rgb, al = over(rgb, al, (36, 48, 112), np.clip(eyes, 0, 1))
    else:  # night: dark translucent body, violet glow, cyan-white outline, cyan eyes
        rgb = np.zeros((h, w, 3))
        al = np.zeros((h, w))
        glow = np.clip(blur(outline + eyes * 0.8, 2.2) * 2.2, 0, 1)
        rgb, al = over(rgb, al, (150, 60, 255), glow * 0.75)
        rgb, al = over(rgb, al, (28, 18, 70), alpha * 0.55)
        rgb, al = over(rgb, al, (150, 255, 255), np.clip(outline * 1.2, 0, 1))
        if not blink:
            rgb, al = over(rgb, al, (90, 255, 255), np.clip(eyes * 1.3, 0, 1))
    return rgb, al


def build():
    import numpy as np
    im = rasterize()
    alpha, outline, eyes, body = layers(im)
    h, w = alpha.shape
    frames = []
    for theme in (0, 1):
        fr = []
        for f in range(NF):  # 0..NH-1 裙边相位 2*pi*f/NH，NH..2*NH-1 同相位加眨眼
            ph = 2.0 * math.pi * (f % NH) / NH
            A, O, E, B = (shift_hem(x, ph) for x in (alpha, outline, eyes, body))
            rgb, al = compose(theme, A, O, E, B, blink=(f >= NH))
            col = []
            for y in range(h):
                for x in range(w):
                    r, g, b = (int(round(np.clip(v, 0, 255))) for v in rgb[y, x])
                    col.append(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))
            fr.append((col, [int(round(np.clip(v, 0, 1) * 255)) for v in al.reshape(-1)]))
        frames.append(fr)
    return w, h, frames


def to_c(w, h, frames):
    n = w * h
    o = ["/* GENERATED by tools/gen_kiro/gen_kiro.py from assets/kiro/AWS_KIRO_Ghost_Outline.svg -- do not edit by hand.\n"
         " * Kiro ghost easter egg sprites: %d x %d, %d frames, theme 0 = day, 1 = night. RGB565 straight colour + 8-bit alpha. */\n" % (w, h, NF),
         '#include "aq_kiro_assets.h"\n']
    o.append("const uint16_t aq_kiro_col[2][AQ_KIRO_FRAMES][AQ_KIRO_N] = {")
    for t in range(2):
        o.append("  {")
        for f in range(NF):
            col = frames[t][f][0]
            o.append("    {" + ",".join("0x%04X" % c for c in col) + "},")
        o.append("  },")
    o.append("};\n")
    o.append("const uint8_t aq_kiro_al[2][AQ_KIRO_FRAMES][AQ_KIRO_N] = {")
    for t in range(2):
        o.append("  {")
        for f in range(NF):
            o.append("    {" + ",".join(str(a) for a in frames[t][f][1]) + "},")
        o.append("  },")
    o.append("};\n")
    hdr = ("/* GENERATED by tools/gen_kiro/gen_kiro.py -- do not edit by hand. */\n#ifndef AQ_KIRO_ASSETS_H\n#define AQ_KIRO_ASSETS_H\n\n"
           "#include <stdint.h>\n\n#define AQ_KIRO_W %d\n#define AQ_KIRO_H %d\n#define AQ_KIRO_N (AQ_KIRO_W * AQ_KIRO_H)\n"
           "#define AQ_KIRO_FRAMES %d\n#define AQ_KIRO_HEM %d /* frames 0..HEM-1: hem cycle, HEM..2*HEM-1: same phases blinking */\n\nextern const uint16_t aq_kiro_col[2][AQ_KIRO_FRAMES][AQ_KIRO_N];\n"
           "extern const uint8_t  aq_kiro_al[2][AQ_KIRO_FRAMES][AQ_KIRO_N];\n\n#endif\n" % (w, h, NF, NH))
    return "\n".join(o), hdr


def main():
    a = sys.argv[1:]
    if any(x in ("-h", "-help", "--help", "-?") for x in a):
        print(__doc__)
        return 0
    check = "--check" in a
    if shutil.which("rsvg-convert") is None:
        if check:
            print("提示：找不到 rsvg-convert，沿用已提交的 aq_kiro_assets.c")
            return 0
        raise SystemExit("需要 rsvg-convert")
    sys.path.insert(0, HERE)
    w, h, frames = build()
    c, hdr = to_c(w, h, frames)
    if "--png" in a:
        from PIL import Image
        d = a[a.index("--png") + 1]
        os.makedirs(d, exist_ok=True)
        for t, nm in ((0, "day"), (1, "night")):
            sheet = Image.new("RGBA", (w * NH, h), (0, 0, 0, 0))
            for f in range(NH):
                col, al = frames[t][f]
                im = Image.new("RGBA", (w, h))
                im.putdata([(((c_ >> 11) & 31) << 3, ((c_ >> 5) & 63) << 2, (c_ & 31) << 3, a_) for c_, a_ in zip(col, al)])
                sheet.paste(im, (f * w, 0))
            bg = Image.new("RGBA", sheet.size, (20, 60, 100, 255) if t == 0 else (6, 4, 20, 255))
            bg.alpha_composite(sheet)
            bg.resize((sheet.width * 4, sheet.height * 4), Image.NEAREST).save(os.path.join(d, "kiro_%s.png" % nm))
    if check:
        ok = (os.path.exists(OUT_C) and open(OUT_C, encoding="utf-8").read() == c and os.path.exists(OUT_H)
              and open(OUT_H, encoding="utf-8").read() == hdr)
        print("一致" if ok else "aq_kiro_assets 与源 SVG 不一致，请重新生成")
        return 0 if ok else 1
    with open(OUT_C, "w", encoding="utf-8", newline="\n") as f:
        f.write(c)
    with open(OUT_H, "w", encoding="utf-8", newline="\n") as f:
        f.write(hdr)
    sha = hashlib.sha256(open(SVG, "rb").read()).hexdigest()
    with open(SUMS, "w", encoding="utf-8", newline="\n") as f:
        f.write("%s  AWS_KIRO_Ghost_Outline.svg\n" % sha)
    print("精灵 %dx%d，%d 帧 x 2 主题 -> %s" % (w, h, NF, OUT_C))
    return 0


if __name__ == "__main__":
    sys.exit(main())
