#!/usr/bin/env python3
"""Reads caller ID signals from 16-bit raw files at 8000 Hz, by the text of
EN 300 659-1 and -3, SIN 242, NTT's technical reference 4.2.5, ES 201 235-2,
and for the single data message by Bellcore's format. Shares nothing with the
encoder. The file's name says what to expect: ntt*, bt*, dtmf*, or data.
Usage: cid_decode.py FILE...
Needs numpy and scipy."""
import os
import sys
import numpy as np
from scipy.signal import hilbert

PARAMS = {1: "date", 2: "number", 3: "called", 4: "no number", 7: "name", 8: "no name", 0x16: "from"}
LOW, HIGH = [697, 770, 852, 941], [1209, 1336, 1477, 1633]


def fsk(x):
    """the bits of the signal, and the tones it uses"""
    f = np.diff(np.unwrap(np.angle(hilbert(x)))) * 8000 / (2 * np.pi)
    low = f[(f > 1100) & (f < 1500)]
    mark = np.median(low)
    space = 2100 if abs(mark - 1300) < abs(mark - 1200) else 2200
    level = (f < (mark + space) / 2).astype(int)
    at = lambda bit: level[min(int((bit + 0.5) * 8000 / 1200), len(level) - 1)]
    return [int(at(k)) for k in range(int(round(len(x) * 1200 / 8000)))], round(float(mark)), space


def octets(bits, k):
    data = []
    while k + 10 <= len(bits) and bits[k] == 0:
        if bits[k + 9] != 1:
            raise ValueError("no stop bit")
        data.append(sum(b << i for i, b in enumerate(bits[k + 1:k + 9])))
        k += 10
    return data, len(bits) - k


def message(data):
    if sum(data) & 0xFF:
        raise ValueError("checksum")
    if data[1] != len(data) - 3:
        raise ValueError("length")
    body = bytes(data[2:-1])
    if data[0] == 0x04:
        return [("date", body[:8].decode()), ("number", body[8:].decode())]
    out = []
    while body:
        out.append((PARAMS[body[0]], body[2:2 + body[1]].decode()))
        body = body[2 + body[1]:]
    return out


def ntt(data):
    """polynomial division over the bits in the order of the line; the
    remainder's highest bit is the first one of the CRC on the line"""
    part, crc = data[2:-2], data[-2:]
    bits = [d >> i & 1 for d in part for i in range(8)] + [0] * 16
    for i in range(len(bits) - 16):
        if bits[i]:
            for k in (0, 4, 11, 16):        # X16 + X12 + X5 + 1
                bits[i + k] ^= 1
    if bits[-16:] != [d >> i & 1 for d in crc for i in range(8)]:
        raise ValueError("CRC")
    for d in data[:-2]:
        if bin(d).count("1") & 1:
            raise ValueError("parity")
    seven = [d & 127 for d in data[:-2]]
    if seven[:6] != [0x10, 1, 7, 0x10, 2, 0x40] or seven[-2:] != [0x10, 3]:
        raise ValueError("frame")
    body = seven[6:-2]
    if body[0] == 0x10:
        body = body[1:]
    length, body = body[0], body[1:]
    if length != len(body):
        raise ValueError("length")
    out = []
    while body:
        kind, body = body[0], body[1:]
        if body[0] == 0x10:
            body = body[1:]
        out.append((PARAMS[kind], bytes(body[1:1 + body[0]]).decode()))
        body = body[1 + body[0]:]
    return out


def tones(x):
    """the digits, the shortest and longest tone and pause, and the levels"""
    on = np.convolve(np.abs(x) > 0, np.ones(41), "same") > 0
    edge = np.flatnonzero(np.diff(np.concatenate(([0], on.astype(int), [0]))))
    text, length, gap, low, high = "", [], [], [], []
    for a, b in zip(edge[::2], edge[1::2]):
        s = x[a + 40:b - 40]
        t = np.arange(len(s)) / 8000
        power = [2 * abs(np.dot(s, np.exp(-2j * np.pi * f * t))) / len(s) for f in LOW + HIGH]
        r, c = int(np.argmax(power[:4])), int(np.argmax(power[4:]))
        text += "123A456B789C*0#D"[4 * r + c]
        length.append((b - a - 40) / 8)
        low.append(power[r])
        high.append(power[4 + c])
    gap = [(b - a + 40) / 8 for a, b in zip(edge[1::2], edge[2::2])]
    twist = 20 * np.log10(np.mean(high) / np.mean(low))
    ok = min(length) >= 65 and max(length) <= 75 and min(gap) >= 65 and max(gap) <= 75 and 1 <= twist <= 4
    return dict(digits=text, on=(min(length), max(length)), off=(min(gap), max(gap)), twist=round(twist, 1)), ok


def decode(path):
    x = np.fromfile(path, "<i2").astype(float)
    name = os.path.basename(path)
    if name.startswith("dtmf"):
        return tones(x)
    bits, mark, space = fsk(x)
    seizure = 0
    if not name.startswith("ntt"):
        while seizure < len(bits) - 1 and bits[seizure] != bits[seizure + 1]:
            seizure += 1
        seizure += 1
    marks = bits.index(0, seizure) - seizure
    data, tail = octets(bits, seizure + marks)
    fields = ntt(data) if name.startswith("ntt") else message(data)
    ms = lambda n: n * 1000 / 1200
    if name.startswith("ntt"):
        ok = ms(marks) >= 60 and abs(mark - 1300) <= 10
    elif name.startswith("bt"):
        ok = 80 <= ms(seizure) <= 262 and 45 <= ms(marks) <= 75 and abs(mark - 1300) <= 10
    else:
        ok = seizure + marks == 480
    ok = ok and 1 <= tail <= 10 and (seizure == 0 or bits[0] == 0)
    return dict(mark=mark, space=space, seizure=seizure, marks=marks, tail=tail, type=data[0], fields=fields), ok


bad = 0
for p in sys.argv[1:]:
    r, good = decode(p)
    print(p, r, "" if good else "OUT OF ITS LIMITS")
    bad += not good
sys.exit(bad != 0)
