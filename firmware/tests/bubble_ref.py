#!/usr/bin/env python3
"""把板上合成（aq_bubble_snd.c，float）和 Python 参考合成（gen_bubbles.py 的 bubble() 算法，double）逐样本对比。

板上的气泡个数、音高、间隔由固件的随机数决定（xorshift），Python 的 random 无法复现，所以对比的方式是：
固件主机测试把"气泡计划"（起点、音高、长度、上滑、衰减、幅度）写进 plan 文件，这里用同一份计划按参考算法重新合成，
再和固件输出的 WAV 比较：最大误差、均方根误差、峰值、时长、每个气泡的频谱峰位。
"""
import math
import struct
import sys
import wave

SR = 16000
HELP = """用法：bubble_ref.py <板上.wav> <plan.txt> [--write-ref <参考.wav>]

参数：
  <板上.wav>            固件主机测试（test_host --bubble-wav）写出的板上合成结果
  <plan.txt>            同一次运行写出的气泡计划
  --write-ref <文件>    另外把按参考算法合成的 WAV 写出来（用于试听对比）
  -h, -help, --help, -?  显示本用法后退出

通过条件：最大误差 <= 峰值的 2 %，均方根误差 <= 峰值的 0.5 %，时长相同，峰值等于计划里的峰值（±0.5 %），
每个气泡在其独自出现的窗口里的频谱峰位和参考一致（±4 Hz）。
"""


def bubble(f0, dur, rise, decay, amp, n, h2=0.35):
    """gen_bubbles.py 的 bubble()，n = 固件用的样本数。"""
    out = []
    ph = 0.0
    for i in range(n):
        t = i / SR
        f = f0 * (1.0 + rise * t / dur)
        ph += 2 * math.pi * f / SR
        env = math.exp(-t * decay) * min(1.0, t * 300)
        out.append(amp * env * (math.sin(ph) + h2 * math.sin(2 * ph)))
    return out


def read_plan(path):
    bubs = []
    total = peak = None
    with open(path) as f:
        for line in f:
            p = line.split()
            if p[0] == "total":
                total, peak = int(p[1]), float(p[3])
            elif p[0] == "bubble":
                bubs.append((int(p[1]), int(p[2]), *map(float, p[3:8])))
    return total, peak, bubs


def goertzel(x, hz):
    w = 2 * math.cos(2 * math.pi * hz / SR)
    s1 = s2 = 0.0
    for v in x:
        s = v + w * s1 - s2
        s2, s1 = s1, s
    return s1 * s1 + s2 * s2 - w * s1 * s2


def peak_hz(x):
    return max((goertzel(x, hz), hz) for hz in range(150, 901, 4))[1]


def main(argv):
    if any(a in ("-h", "-help", "--help", "-?") for a in argv) or len(argv) < 3:
        print(HELP)
        return 0 if len(argv) >= 2 else 2
    wav_path, plan_path = argv[1], argv[2]
    total, peak, bubs = read_plan(plan_path)
    ref = [0.0] * total
    for start, n, f0, rise, dur, decay, amp in bubs:
        for i, v in enumerate(bubble(f0, dur, rise, decay, amp, n)):
            ref[start + i] += v
    pk = max(abs(v) for v in ref)
    ref = [v / pk * peak * 32767.0 for v in ref]
    if "--write-ref" in argv:
        out = argv[argv.index("--write-ref") + 1]
        with wave.open(out, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(SR)
            w.writeframes(b"".join(struct.pack("<h", int(max(-32767, min(32767, v)))) for v in ref))
    with wave.open(wav_path, "rb") as w:
        assert w.getframerate() == SR and w.getnchannels() == 1 and w.getsampwidth() == 2
        raw = w.readframes(w.getnframes())
    got = struct.unpack("<%dh" % (len(raw) // 2), raw)
    ok = True

    def check(cond, msg):
        nonlocal ok
        print(("ok    " if cond else "FAIL  ") + msg)
        ok = ok and cond

    full = peak * 32767.0
    err = max(abs(a - b) for a, b in zip(got, ref))
    rms = math.sqrt(sum((a - b) ** 2 for a, b in zip(got, ref)) / total)
    gpk = max(abs(v) for v in got)
    check(len(got) == total, "时长 %d 样本 = %.3f 秒（参考 %d）" % (len(got), len(got) / SR, total))
    check(abs(gpk - full) <= 0.005 * full, "峰值 %d（计划 %.0f）" % (gpk, full))
    check(err <= 0.02 * full, "最大误差 %.1f（峰值的 %.2f %%）" % (err, 100 * err / full))
    check(rms <= 0.005 * full, "均方根误差 %.2f（峰值的 %.3f %%）" % (rms, 100 * rms / full))
    # 计划本身符合 F2（gen_bubbles.py 的 burst()）：f0 220-480，时长/衰减/幅度由 f0 算出，上滑 0.2-0.42，起点间隔 0.11-0.22 s
    plan_ok = True
    for k, (start, n, f0, rise, dur, decay, amp) in enumerate(bubs):
        size = (480.0 - f0) / 260.0
        plan_ok &= 220 <= f0 <= 480 and 0.2 <= rise <= 0.42
        plan_ok &= abs(dur - (0.05 + 0.10 * size) * 1.8) < 1e-4 and abs(decay - (18 + 30 * (1 - size)) / 1.8) < 1e-3
        plan_ok &= abs(amp - (0.25 + 0.2 * size)) < 1e-5 and abs(n - int(dur * SR)) <= 1
        if k:
            plan_ok &= 0.1099 <= (start - bubs[k - 1][0]) / SR <= 0.2201
    check(plan_ok and 7 <= len(bubs) <= 9 and bubs[0][0] == 320, "气泡计划符合 F2（%d 个气泡）" % len(bubs))
    for k, (start, n, f0, rise, dur, decay, amp) in enumerate(bubs):
        nxt = bubs[k + 1][0] if k + 1 < len(bubs) else start + n
        end = min(start + n, nxt, start + 1500)  # 只取下一个气泡出现之前的窗口
        if end - start < 800:
            continue
        a = peak_hz(got[start:end])
        b = peak_hz(ref[start:end])
        check(abs(a - b) <= 4, "气泡 %d 频谱峰位：板上 %d Hz，参考 %d Hz（f0 %.0f Hz）" % (k + 1, a, b, f0))
    print("PASS" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
