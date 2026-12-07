#!/usr/bin/env python3
"""Replay a DDJ-400-like wheel through Mixxx's scratch alpha-beta filter.

Mirrors ControllerScriptInterfaceLegacy::scratchProcess: 1 ms timer, each tick
observation = dx * accumulated ticks, dx = 1 / (720 * 33.33 / 60).
Variants: stock (alpha 1/8, beta alpha/32) and 'twin' (OpenDJ PR #406 idea:
a 3x alpha / 9x beta filter; when the two disagree by more than the twin's
quantisation wobble, the smooth filter takes the twin's velocity)."""
import math, sys

TPR, RPM, DT = 720, 100/3, 0.001
TPS = TPR * RPM / 60          # ticks per second at normal speed (400)
DX = 1 / TPS

class AB:
    def __init__(s, a, b): s.x = 0.0; s.v = 0.0; s.a = a; s.b = b
    def obs(s, dx):
        px = s.x + s.v * DT; r = dx - px
        s.x = px + r * s.a; s.v = s.v + r * s.b / DT; s.x -= dx

def run(hand, T, mode, trust):
    a, b = 1/8, 1/8/32
    f = AB(a, b); q = AB(3*a, 9*b)
    pos = 0.0; sent = 0; acc = 0; out = []
    for i in range(int(T / DT)):
        t = i * DT
        pos += hand(t) * DT * TPS            # true hand position in ticks
        if i % 2 == 0:                        # DDJ sends a message every 2 ms
            n = int(math.floor(pos)) - sent; sent += n; acc += n
        f.obs(DX * acc); q.obs(DX * acc); acc = 0
        if mode == "twin" and abs(q.v - f.v) > trust * 16 / TPS:
            f.v = q.v
        out.append(f.v)
    return out

def report(mode, trust=1.0):
    step = run(lambda t: 0.0 if t < 0.1 else 1.0, 0.6, mode, trust)
    t50 = next(i for i, v in enumerate(step) if i > 100 and v >= 0.5) - 100
    t90 = next(i for i, v in enumerate(step) if i > 100 and v >= 0.9) - 100
    steady = step[400:600]; wob = (max(steady) - min(steady)) / 2 * 100
    f = 8.0; hand = lambda t: 3.0 * math.sin(2 * math.pi * f * t)
    bs = run(hand, 1.0, mode, trust)[500:]
    peak = max(bs)
    # lag via cross-correlation with the hand
    hv = [hand((500 + i) * DT) for i in range(len(bs))]
    best = max(range(0, 60), key=lambda L: sum(hv[i] * bs[i + L] for i in range(len(bs) - 60)))
    print(f"{mode:5s} trust={trust:<4} 50%={t50:3d}ms 90%={t90:3d}ms baby-lag={best:2d}ms peak={peak:4.2f}x wobble={wob:.2f}%")

report("stock")
for tr in (0.5, 1.0, 2.0):
    report("twin", tr)
