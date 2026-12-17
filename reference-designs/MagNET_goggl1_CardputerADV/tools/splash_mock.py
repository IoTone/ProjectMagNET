#!/usr/bin/env python3
"""splash_mock.py: render the start-up splash on the host, frame by frame.

Uses the same asset the firmware uses (assets/generated/splash_logo.h, made by
gen_splash_logo.py) and the same timeline and gear maths (design brief
section 12), so what this draws is what the panels will draw. Fonts are
host stand-ins for the M5GFX fonts named in the brief.

Writes, under docs/images/splash/ by default:
  splash.gif           the whole sequence, both panels side by side, 2x
  frame-<ms>.png       key frames for the brief and the mockup canvas

Usage:
  python3 tools/splash_mock.py [--out docs/images/splash] [--fps 20]

Needs Pillow and numpy.
"""
import argparse
import math
import os
import re
import sys

try:
    import numpy as np
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    sys.exit("splash_mock.py needs Pillow and numpy: pip install pillow numpy")

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
HDR = os.path.join(ROOT, "assets", "generated", "splash_logo.h")

# ---- palette (brief section 12.2) -------------------------------------------
BG = (5, 7, 10)            # the device's normal background
GROUND = (14, 45, 104)     # cyanotype blueprint blue
GRID = (24, 63, 128)
GRID_MAJOR = (33, 80, 150)
INK = [None, (70, 112, 184), (141, 180, 240), (244, 247, 255)]  # levels 1..3
PEN = (127, 231, 255)
TERM_BG = (4, 16, 31)
TERM_FG = (159, 211, 255)
TERM_DIM = (90, 130, 170)
TERM_OK = (60, 203, 127)

# ---- timeline in ms (brief section 12.1) ------------------------------------
T_GROUND = (0, 300)
T_GRID = (300, 650)
T_SWEEP = (650, 1650)
T_GEAR = (1650, 2350)
T_NAME = (2350, 2750)      # "IoTone, Inc." types in
T_TITLE = (2750, 3050)     # 天気時計 fades in
T_READY = 3800             # in the mock, the network is ready here
T_EXIT = (4000, 4400)      # blueprint rolls up
T_END = 4600

LOGO_X, LOGO_Y = 16, 34

BOOT_LOG = [  # (ms, text, status) — sample timings; the firmware prints real ones
    (150, "ESPIDFORTH 0.5  heap 182K", ""),
    (450, "SD card ", "ok"),
    (750, "ext panel ", "ok"),
    (1050, "touch ", "ok"),
    (1350, "BLE tenki-dokei ", "3:00"),
    (1700, "WiFi ", "..."),
    (3200, "WiFi ", "ok"),
    (3450, "clock ", "ok"),
    (3700, "JMA ", "ok"),
]


def font(paths, size):
    for p in paths:
        try:
            return ImageFont.truetype(p, size)
        except OSError:
            continue
    return ImageFont.load_default()


SYS = "/System/Library/Fonts/"
F_NAME = font([SYS + "Supplemental/Courier New Bold.ttf", "DejaVuSansMono-Bold.ttf"], 15)
F_JP = font([SYS + "ヒラギノ角ゴシック W6.ttc", "NotoSansCJK-Bold.ttc"], 26)
F_JP_S = font([SYS + "ヒラギノ角ゴシック W3.ttc", "NotoSansCJK-Regular.ttc"], 11)
F_MONO = font([SYS + "Menlo.ttc", "DejaVuSansMono.ttf"], 9)
F_MONO_S = font([SYS + "Menlo.ttc", "DejaVuSansMono.ttf"], 8)


def load_logo():
    txt = open(HDR).read()
    d = {k: int(v) for k, v in re.findall(r"#define (SPLASH_\w+) (\d+)", txt)}
    arr = txt[txt.index("{") + 1: txt.rindex("}")]
    data = bytes(int(b, 16) for b in re.findall(r"0x([0-9a-f]{2})", arr))
    w, h, stride = d["SPLASH_LOGO_W"], d["SPLASH_LOGO_H"], d["SPLASH_LOGO_STRIDE"]
    lv = np.zeros((h, w), dtype=np.uint8)
    for y in range(h):
        for x in range(w):
            lv[y, x] = (data[y * stride + x // 4] >> (6 - 2 * (x % 4))) & 3
    return lv, d


def ease_io(t):
    return 0.5 - 0.5 * math.cos(math.pi * min(1, max(0, t)))


def ease_out_back(t, k=1.6):
    t = min(1, max(0, t)) - 1
    return 1 + (k + 1) * t ** 3 + k * t ** 2


def phase(ms, span):
    return (ms - span[0]) / (span[1] - span[0])


def mix(a, b, t):
    t = min(1, max(0, t))
    return tuple(round(a[i] + (b[i] - a[i]) * t) for i in range(3))


def gear_level(px, py, d, angle_deg):
    """Ink level 0..3 of the gear at logo pixel (px, py), 3x3 supersampled.
    The same per-pixel test the firmware runs over the gear's bounding box."""
    cx, cy = d["SPLASH_GEAR_CX10"] / 10, d["SPLASH_GEAR_CY10"] / 10
    r_tip, r_root = d["SPLASH_GEAR_R_TIP10"] / 10, d["SPLASH_GEAR_R_ROOT10"] / 10
    r_so, r_si = d["SPLASH_GEAR_R_SLOT_OUT10"] / 10, d["SPLASH_GEAR_R_SLOT_IN10"] / 10
    r_hub = d["SPLASH_GEAR_R_HUB10"] / 10
    n, half = d["SPLASH_GEAR_TEETH"], d["SPLASH_GEAR_SPOKE_HALF_DEG"]
    period = 360 / n
    hit = 0
    for sy in (-1 / 3, 0, 1 / 3):
        for sx in (-1 / 3, 0, 1 / 3):
            dx, dy = px + 0.5 + sx - cx, py + 0.5 + sy - cy
            r = math.hypot(dx, dy)
            th = (math.degrees(math.atan2(dy, dx)) - angle_deg) % 360
            if r < r_hub or r > r_tip:
                continue
            if r > r_root and (th % period) > period * 0.52:
                continue                       # between teeth
            if r_si < r < r_so:
                k = (th - 45) % 90             # distance from a diagonal spoke
                if min(k, 90 - k) > half:
                    continue                   # window slot
            hit += 1
    return 0 if hit < 2 else 1 if hit < 4 else 2 if hit < 7 else 3


def gear_angle(ms):
    if ms < T_GEAR[0]:
        return -120.0
    if ms < T_GEAR[1]:
        return -120.0 + 120.0 * ease_out_back(phase(ms, T_GEAR))
    if ms < T_READY:  # waiting for the network: one tooth every 500 ms, escapement-style
        steps = (ms - T_GEAR[1]) // 500
        frac = min(1, ((ms - T_GEAR[1]) % 500) / 120)
        return (steps + ease_io(frac)) * 22.5
    return ((T_READY - T_GEAR[1]) // 500 + 1) * 22.5


def render_ext(ms, lv, d):
    W, H = 320, 240
    img = Image.new("RGB", (W, H), BG)
    px = img.load()
    ground = mix(BG, GROUND, phase(ms, T_GROUND))
    roll = 0  # exit: blueprint rolls up, revealing the dark background
    if ms >= T_EXIT[0]:
        roll = round(H * ease_io(phase(ms, T_EXIT)))
    dr = ImageDraw.Draw(img)
    dr.rectangle([0, 0, W, H - roll], fill=ground)
    off = -roll

    # grid, drawn top to bottom
    g = phase(ms, T_GRID)
    if g > 0:
        ymax = int(H * min(1, g))
        for y in range(8, ymax, 16):
            dr.line([(0, y + off), (W, y + off)], fill=GRID_MAJOR if (y - 8) % 64 == 0 else GRID)
        for x in range(8, W, 16):
            dr.line([(x, off), (x, ymax + off)], fill=GRID_MAJOR if (x - 8) % 64 == 0 else GRID)

    # logo, revealed by the plotter sweep
    sw = phase(ms, T_SWEEP)
    if sw > 0:
        lh, lw = lv.shape
        reveal = int(lw * ease_io(sw)) if sw < 1 else lw
        for y in range(lh):
            yy = LOGO_Y + y + off
            if not (0 <= yy < H - roll):
                continue
            for x in range(reveal):
                l = lv[y, x]
                if l:
                    px[LOGO_X + x, yy] = INK[l]
        if sw < 1:
            xpen = LOGO_X + reveal
            dr.line([(xpen, LOGO_Y - 6 + off), (xpen, LOGO_Y + lh + 6 + off)], fill=PEN, width=2)
            dr.ellipse([xpen - 3, LOGO_Y - 9 + off, xpen + 3, LOGO_Y - 3 + off], outline=PEN)

    # the gear, drawn as shapes so it can turn
    if ms >= T_GEAR[0] - 200:
        a = gear_angle(ms)
        cx, cy, rt = d["SPLASH_GEAR_CX10"] / 10, d["SPLASH_GEAR_CY10"] / 10, d["SPLASH_GEAR_R_TIP10"] / 10
        fade = min(1, (ms - (T_GEAR[0] - 200)) / 200)
        for y in range(int(cy - rt - 1), int(cy + rt + 2)):
            for x in range(int(cx - rt - 1), int(cx + rt + 2)):
                l = gear_level(x, y, d, a)
                yy = LOGO_Y + y + off
                if l and 0 <= yy < H - roll:
                    px[LOGO_X + x, yy] = mix(ground, INK[l], fade)

    # dimension line under the logo, then the company name types in
    lw = lv.shape[1]
    ydim = LOGO_Y + lv.shape[0] + 10 + off
    if ms >= T_SWEEP[1]:
        t = min(1, (ms - T_SWEEP[1]) / 300)
        c = mix(ground, INK[1], t)
        dr.line([(LOGO_X, ydim), (LOGO_X + lw, ydim)], fill=c)
        for xe, s in ((LOGO_X, 1), (LOGO_X + lw, -1)):
            dr.line([(xe, ydim - 4), (xe, ydim + 4)], fill=c)
            dr.polygon([(xe, ydim), (xe + 6 * s, ydim - 2), (xe + 6 * s, ydim + 2)], fill=c)
    name = "IoTone, Inc."
    n = 0 if ms < T_NAME[0] else min(len(name), 1 + int((ms - T_NAME[0]) / 30))
    if n:
        tw = dr.textlength(name, font=F_NAME)
        x0 = (W - tw) / 2
        dr.rectangle([x0 - 6, ydim - 8, x0 + tw + 6, ydim + 8], fill=ground)
        dr.text((x0, ydim - 9), name[:n], font=F_NAME, fill=INK[3])
        if n < len(name) or (ms // 500) % 2 == 0 and ms < T_READY:
            cx_ = x0 + dr.textlength(name[:n], font=F_NAME) + 1
            dr.rectangle([cx_, ydim - 6, cx_ + 6, ydim + 6], fill=PEN)

    # title
    tt = phase(ms, T_TITLE)
    if tt > 0:
        title = "天気時計"
        tw = dr.textlength(title, font=F_JP)
        dr.text(((W - tw) / 2, 168 + off + round(6 * (1 - ease_io(tt)))), title, font=F_JP,
                fill=mix(ground, INK[3], tt))
        dr.text((10, 224 + off), "tenki-dokei", font=F_MONO, fill=mix(ground, INK[1], tt))
        v = "v0.1.0"
        dr.text((W - 10 - dr.textlength(v, font=F_MONO), 224 + off), v, font=F_MONO,
                fill=mix(ground, INK[1], tt))
    return img


def render_int(ms):
    W, H = 240, 135
    img = Image.new("RGB", (W, H), BG)
    dr = ImageDraw.Draw(img)
    a = phase(ms, T_GROUND)
    if ms >= T_EXIT[1]:
        return img
    dr.rectangle([0, 0, W, H], fill=mix(BG, TERM_BG, a))
    if a < 1:
        return img
    dr.rectangle([0, 0, W, 16], fill=GROUND)
    dr.text((6, 3), "IoTone, Inc.", font=F_MONO, fill=INK[3])
    dr.text((W - 6 - dr.textlength("天気時計 v0.1.0", font=F_JP_S), 1), "天気時計 v0.1.0",
            font=F_JP_S, fill=INK[2])
    shown = {}
    for t, label, st in BOOT_LOG:
        if ms >= t:
            shown[label] = (label, st)
    y = 20
    for label, st in shown.values():
        if not st:
            dr.text((6, y), label, font=F_MONO, fill=TERM_DIM)
        else:
            dots = "." * max(2, 24 - len(label))
            dr.text((6, y), label + dots, font=F_MONO, fill=TERM_FG)
            col = TERM_OK if st == "ok" else PEN
            dr.text((6 + dr.textlength(label + dots + " ", font=F_MONO), y), st, font=F_MONO, fill=col)
        y += 11
    if (ms // 500) % 2 == 0:
        dr.rectangle([6, y + 1, 11, y + 9], fill=TERM_FG)
    dr.text((6, H - 12), "hold G0: pair   Fn+`: ok>", font=F_MONO_S, fill=TERM_DIM)
    return img


def compose(ms, lv, d, scale=2):
    ext = render_ext(ms, lv, d).resize((640, 480), Image.NEAREST)
    it = render_int(ms).resize((480, 270), Image.NEAREST)
    pad = 24
    out = Image.new("RGB", (pad * 3 + 640 + 480, pad * 2 + 480), (14, 17, 22))
    out.paste(ext, (pad, pad))
    out.paste(it, (pad * 2 + 640, pad))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "docs", "images", "splash"))
    ap.add_argument("--fps", type=int, default=20)
    args = ap.parse_args()
    if not os.path.exists(HDR):
        sys.exit("run tools/gen_splash_logo.py first")
    lv, d = load_logo()
    os.makedirs(args.out, exist_ok=True)
    frames = []
    step = 1000 // args.fps
    for ms in range(0, T_END + 1, step):
        frames.append(compose(ms, lv, d).quantize(colors=96, method=Image.MEDIANCUT))
    frames[0].save(os.path.join(args.out, "splash.gif"), save_all=True, append_images=frames[1:],
                   duration=step, loop=0, optimize=True)
    for ms in (450, 1100, 1900, 2600, 3300, 4200):
        compose(ms, lv, d).save(os.path.join(args.out, f"frame-{ms:04d}.png"))
    print(f"wrote {len(frames)} frames to {os.path.relpath(args.out, ROOT)}")


if __name__ == "__main__":
    main()
