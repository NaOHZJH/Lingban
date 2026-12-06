#!/usr/bin/env python3
"""生成火柴人桌宠动画帧到 build/assets/default/appearance/{walk,idle,rest,drag}/frame_XX.png,
缺失时补一份 INI 格式的 build/assets/default/card.conf。

用法: python3 tools/generate_pet_animations.py
纯标准库; 输出 100x100 RGBA 透明底, alpha 未预乘(graphic.cpp 载入时会预乘)。
"""
import math
import os
import struct
import zlib

W = H = 100
INK = (40, 40, 44)
BODY_W, LIMB_W, HEAD_W, HEAD_R = 3.6, 3.2, 3.2, 8.5
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "assets", "default", "appearance")
CARD_CONF = """# Lingban Pet 生成的默认配置: 缺失字段走内置默认值
[meta]
version = 1

[render]
steps = 3
bake = false

[emotions]
# 情绪动作映射, 未配置时找 appearance/<情绪名>, 再缺省回退 idle
# happy = happy
# sad = sad
# curious = think
"""

BODY = (("neck", "hip"), ("l_sh", "r_sh"))
LIMBS = (("l_sh", "l_el"), ("l_el", "l_hand"), ("r_sh", "r_el"), ("r_el", "r_hand"),
         ("hip", "l_knee"), ("l_knee", "l_foot"), ("hip", "r_knee"), ("r_knee", "r_foot"))


def clamp01(v):
    return 0.0 if v < 0.0 else 1.0 if v > 1.0 else v


def blank():
    return [[0.0] * W for _ in range(H)]


def _put(canvas, x, y, cov):
    if 0 <= x < W and 0 <= y < H and cov > canvas[y][x]:
        canvas[y][x] = cov


def stroke(canvas, p, q, width):
    half = width / 2
    x0, y0 = p
    dx, dy = q[0] - x0, q[1] - y0
    den = dx * dx + dy * dy
    for y in range(max(0, int(min(y0, q[1]) - half - 1)), min(H - 1, int(max(y0, q[1]) + half + 1)) + 1):
        for x in range(max(0, int(min(x0, q[0]) - half - 1)), min(W - 1, int(max(x0, q[0]) + half + 1)) + 1):
            px, py = x + 0.5, y + 0.5
            t = 0.0 if den == 0 else max(0.0, min(1.0, ((px - x0) * dx + (py - y0) * dy) / den))
            d = math.hypot(px - x0 - t * dx, py - y0 - t * dy)
            _put(canvas, x, y, clamp01(half + 0.5 - d))


def ring(canvas, c, r, width):
    half = width / 2
    for y in range(max(0, int(c[1] - r - half - 1)), min(H - 1, int(c[1] + r + half + 1)) + 1):
        for x in range(max(0, int(c[0] - r - half - 1)), min(W - 1, int(c[0] + r + half + 1)) + 1):
            d = abs(math.hypot(x + 0.5 - c[0], y + 0.5 - c[1]) - r)
            _put(canvas, x, y, clamp01(half + 0.5 - d))


def dot(canvas, c, r):
    for y in range(max(0, int(c[1] - r - 1)), min(H - 1, int(c[1] + r + 1)) + 1):
        for x in range(max(0, int(c[0] - r - 1)), min(W - 1, int(c[0] + r + 1)) + 1):
            _put(canvas, x, y, clamp01(r + 0.5 - math.hypot(x + 0.5 - c[0], y + 0.5 - c[1])))


def draw(canvas, joints, eyes="open"):
    for a, b in BODY:
        stroke(canvas, joints[a], joints[b], BODY_W)
    for a, b in LIMBS:
        stroke(canvas, joints[a], joints[b], LIMB_W)
    ring(canvas, joints["head"], HEAD_R, HEAD_W)
    hx, hy = joints["head"]
    if eyes == "open":
        dot(canvas, (hx - 3, hy - 1.5), 1.3)
        dot(canvas, (hx + 3, hy - 1.5), 1.3)
    else:
        for ox in (-3, 3):
            stroke(canvas, (hx + ox - 1.4, hy - 1.2), (hx + ox + 1.4, hy - 1.2), 1.8)


def arm(j, side, phase, base=0.12, reach=24):
    """摆臂: phase 决定抬起量, base 是自然下垂的外张角; 前臂回折一点免得像根棍子。"""
    sh = j[side + "_sh"]
    a = (-1 if side == "l" else 1) * (base + 0.3 * max(0.0, math.sin(phase)))
    elbow = (sh[0] + reach / 2 * math.sin(a), sh[1] + reach / 2 * math.cos(a))
    fa = a * 0.55
    j[side + "_el"] = elbow
    j[side + "_hand"] = (elbow[0] + reach / 2 * math.sin(fa), elbow[1] + reach / 2 * math.cos(fa))


def rotate(pt, pivot, ang):
    c, s = math.cos(ang), math.sin(ang)
    x, y = pt[0] - pivot[0], pt[1] - pivot[1]
    return pivot[0] + x * c - y * s, pivot[1] + x * s + y * c


def pose_walk(i, n):
    p = 2 * math.pi * i / n
    sway = 1.5 * math.sin(p)  # 重心压向支撑腿
    bob = -1.7 * abs(math.sin(p))  # 抬腿时身体上浮
    j = {"head": (50 + sway * 0.6, 18 + bob), "neck": (50 + sway, 28 + bob),
         "hip": (50 + sway, 59 + bob), "l_sh": (44 + sway, 33 + bob), "r_sh": (56 + sway, 33 + bob)}
    arm(j, "l", p + math.pi)  # 对侧摆臂
    arm(j, "r", p)
    hip_x, hip_y = j["hip"]
    for side, ph, fx in (("l", p, 44), ("r", p + math.pi, 56)):
        lift = max(0.0, math.sin(ph))
        foot = (fx, 91 - 11 * lift)
        knee = ((hip_x + foot[0]) / 2, (hip_y + foot[1]) / 2 - 3 * lift)
        j[side + "_foot"], j[side + "_knee"] = foot, knee
    return j


def pose_idle(i, n):
    p = 2 * math.pi * i / n
    b = -0.8 * math.sin(p)  # 呼吸起伏
    j = {"head": (50 + 0.3 * math.sin(p), 18 + b), "neck": (50, 28 + b), "hip": (50, 59),
         "l_sh": (44, 33 + b), "r_sh": (56, 33 + b)}
    for side, sgn in (("l", -1), ("r", 1)):
        sh = j[side + "_sh"]
        a = sgn * (0.12 + 0.015 * math.sin(p))
        j[side + "_el"] = (sh[0] + 11 * math.sin(a), sh[1] + 11 * math.cos(a))
        j[side + "_hand"] = (sh[0] + 22 * math.sin(a), sh[1] + 22 * math.cos(a))
    j["l_foot"], j["l_knee"] = (43, 91), (46, 75)
    j["r_foot"], j["r_knee"] = (57, 91), (54, 75)
    return j


def pose_rest(i, n):
    p = 2 * math.pi * i / n
    b = -1.1 * math.sin(p)
    j = {"head": (50, 38 + b), "neck": (50, 48 + b), "hip": (50, 72),
         "l_sh": (43, 53 + b), "r_sh": (57, 53 + b)}
    j["l_knee"], j["l_foot"] = (35, 84), (46, 92)
    j["r_knee"], j["r_foot"] = (65, 84), (54, 92)
    for side, kx in (("l", 35), ("r", 65)):
        sh = j[side + "_sh"]
        j[side + "_el"] = ((sh[0] + kx) / 2, 66 + b * 0.5)
        j[side + "_hand"] = (kx + (-1 if side == "l" else 1), 79)
    return j


def pose_drag(i, n):
    p = 2 * math.pi * i / n
    j = {"head": (50, 20), "neck": (50, 29), "hip": (50, 60),
         "l_sh": (44, 33), "r_sh": (56, 33)}
    j["l_el"], j["l_hand"] = (38, 21), (43, 8)  # 双手举过头顶被拎着
    j["r_el"], j["r_hand"] = (62, 21), (57, 8)
    j["l_knee"], j["l_foot"] = (46, 75), (44 + 2 * math.sin(p + 0.8), 89)
    j["r_knee"], j["r_foot"] = (54, 75), (56 + 2 * math.sin(p + 0.8 + math.pi), 89)
    pivot = (50, 6)
    ang = 0.2 * math.sin(p)  # 悬空钟摆
    return {k: rotate(v, pivot, ang) for k, v in j.items()}


ANIMS = {"walk": (pose_walk, 8), "idle": (pose_idle, 12),
         "rest": (pose_rest, 12), "drag": (pose_drag, 8)}


def _chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data +
            struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))


def write_png(path, alpha):
    raw = bytearray()
    for y in range(H):
        raw.append(0)
        for x in range(W):
            cov = alpha[y][x]
            if cov <= 0:
                raw += b"\x00\x00\x00\x00"
            else:
                raw += bytes((INK[0], INK[1], INK[2], int(round(cov * 255))))
    png = (b"\x89PNG\r\n\x1a\n" +
           _chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0)) +
           _chunk(b"IDAT", zlib.compress(bytes(raw), 9)) +
           _chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def main():
    for name, (pose, n) in ANIMS.items():
        folder = os.path.join(OUT, name)
        os.makedirs(folder, exist_ok=True)
        for i in range(n):
            eyes = "closed" if name == "rest" or (name == "idle" and i in (9, 10)) else "open"
            canvas = blank()
            draw(canvas, pose(i, n), eyes)
            path = os.path.join(folder, "frame_%02d.png" % i)
            write_png(path, canvas)
            # 自检: 尺寸正确且不是空帧
            with open(path, "rb") as f:
                data = f.read()
            assert data[:8] == b"\x89PNG\r\n\x1a\n"
            assert struct.unpack(">II", data[16:24]) == (W, H)
            assert max(max(row) for row in canvas) > 0.5
        print("%-5s %2d frames -> %s" % (name, n, folder))
    card = os.path.join(os.path.dirname(OUT), "card.conf")
    if os.path.exists(card):
        print("card.conf kept -> %s" % card)
    else:
        with open(card, "w", encoding="utf-8") as f:
            f.write(CARD_CONF)
        print("card.conf -> %s" % card)


if __name__ == "__main__":
    main()
