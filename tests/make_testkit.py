#!/usr/bin/env python3
# Crea WAVs de prueba en formatos variados (mono/estereo, 8/16/24 bits, float, distintas frecuencias de muestreo).
import struct, math, random, sys
d = sys.argv[1]
random.seed(1)
def wavfile(path, rate, ch, bits, frames, fmt, gen):
    data = bytearray()
    for i in range(frames):
        v = gen(i)
        for c in range(ch):
            if fmt == 3: data += struct.pack("<f", v)
            elif bits == 8: data += struct.pack("B", int(128 + v * 120))
            elif bits == 16: data += struct.pack("<h", int(v * 30000))
            elif bits == 24: data += struct.pack("<i", int(v * 8000000))[:3]
    blk = ch * bits // 8
    hdr = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, fmt, ch, rate, rate * blk, blk, bits) + b"data" + struct.pack("<I", len(data))
    open(path, "wb").write(hdr + bytes(data))
wavfile(d + "/Kick_01.wav", 22050, 1, 16, 11025, 1, lambda i: math.sin(i * 0.05) * math.exp(-i / 3000))
wavfile(d + "/snare.wav", 48000, 2, 24, 24000, 1, lambda i: random.uniform(-1, 1) * math.exp(-i / 4000))
wavfile(d + "/hihat.wav", 44100, 1, 32, 4410, 3, lambda i: random.uniform(-1, 1) * math.exp(-i / 600))
wavfile(d + "/clap.wav", 44100, 1, 8, 4410, 1, lambda i: random.uniform(-1, 1) * math.exp(-i / 800))
wavfile(d + "/perc.wav", 44100, 1, 8, 4410, 1, lambda i: random.uniform(-1, 1) * math.exp(-i / 500))
open(d + "/roto.wav", "wb").write(b"no es un wav")
