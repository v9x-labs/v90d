#!/usr/bin/env python3
"""Reads caller ID data from 16-bit raw files at 8000 Hz, by the text of
EN 300 659-1 and -3 and for the single data message by Bellcore's format.
Shares nothing with the encoder. Usage: cid_decode.py FILE...
Needs numpy and scipy."""
import sys
import numpy as np
from scipy.signal import hilbert

PARAMS = {1: "date", 2: "number", 4: "no number", 7: "name", 8: "no name"}


def decode(path):
    x = np.fromfile(path, "<i2").astype(float)
    f = np.diff(np.unwrap(np.angle(hilbert(x)))) * 8000 / (2 * np.pi)
    # the mark signal, 180 bits after 300 bits of seizure
    mark = np.median(f[2060:3140])
    space = 2100 if abs(mark - 1300) < abs(mark - 1200) else 2200
    level = (f < (mark + space) / 2).astype(int)
    first = 0 if level[1:5].mean() < 0.5 else 1
    at = lambda bit: level[min(int((bit + 0.5) * 8000 / 1200), len(level) - 1)]
    bits = [at(k) for k in range(int(round(len(x) * 1200 / 8000)))]
    seizure = 0
    while seizure < len(bits) - 1 and bits[seizure] != bits[seizure + 1]:
        seizure += 1
    seizure += 1
    k = seizure
    while bits[k]:
        k += 1
    marks = k - seizure
    data = []
    while k + 10 <= len(bits) and bits[k] == 0:
        if bits[k + 9] != 1:
            raise ValueError("no stop bit")
        data.append(sum(b << i for i, b in enumerate(bits[k + 1:k + 9])))
        k += 10
    tail = len(bits) - k
    if sum(data) & 0xFF:
        raise ValueError("checksum")
    if data[1] != len(data) - 3:
        raise ValueError("length")
    body, out = bytes(data[2:-1]), []
    if data[0] == 0x04:
        out = [("date", body[:8].decode()), ("number", body[8:].decode())]
    elif data[0] == 0x80:
        while body:
            out.append((PARAMS[body[0]], body[2:2 + body[1]].decode()))
            body = body[2 + body[1]:]
    return dict(mark=round(float(mark)), space=space, first=first, seizure=seizure,
                marks=marks, tail=tail, type=data[0], fields=out)


bad = 0
for p in sys.argv[1:]:
    r = decode(p)
    print(p, r)
    bad += r["first"] != 0 or r["seizure"] + r["marks"] != 480 or not 1 <= r["tail"] <= 10
sys.exit(bad != 0)
