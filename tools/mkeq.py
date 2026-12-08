#!/usr/bin/env python3
"""Genera la tabla de filtros (RBJ biquads) del EQ por pista de DRUMSEQ. Uso: python3 tools/mkeq.py"""
import math
FS = 44100.0

def hpf(f, q=0.7071):
    w = 2 * math.pi * f / FS; c, s = math.cos(w), math.sin(w); al = s / (2 * q)
    return [(1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al]

def peak(f, db, q):
    A = 10 ** (db / 40); w = 2 * math.pi * f / FS; c, s = math.cos(w), math.sin(w); al = s / (2 * q)
    return [1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A]

def hishelf(f, db, q=0.7071):
    A = 10 ** (db / 40); w = 2 * math.pi * f / FS; c, s = math.cos(w), math.sin(w); al = s / (2 * q); sa = 2 * math.sqrt(A) * al
    return [A * ((A + 1) + (A - 1) * c + sa), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sa),
            (A + 1) - (A - 1) * c + sa, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sa]

def norm(c):
    return [c[0] / c[3], c[1] / c[3], c[2] / c[3], c[4] / c[3], c[5] / c[3]]   # b0 b1 b2 a1 a2

TRACKS = [
    ("BOMBO", []),
    ("CAJA", [hpf(90), peak(220, 1.5, 0.9), peak(4200, 2.0, 0.8)]),
    ("HAT", [hpf(380), hishelf(9000, 2.0)]),
    ("PERC", [hpf(160), peak(420, -2.0, 1.0), peak(3200, 1.5, 0.8)]),
    ("PALMA", [hpf(240), peak(1600, 2.5, 0.8)]),
    ("HAT A", [hpf(360), peak(4500, -1.5, 0.9), hishelf(9500, 1.5)]),
]
print("/* generado por tools/mkeq.py: b0 b1 b2 a1 a2 de cada seccion (Fs 44100) */")
print("#define EQ_MAX 3")
print("static const struct { int n; double c[EQ_MAX][5]; } EQ_TAB[NTRK] = {")
for name, secs in TRACKS:
    rows = ", ".join("{%s}" % ", ".join("%.10f" % v for v in norm(s)) for s in secs) or "{0,0,0,0,0}"
    print("    { %d, { %s } },   /* %s */" % (len(secs), rows, name))
print("};")
