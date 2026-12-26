#!/usr/bin/env python3
"""Frames from a Mac-build recording (SCARM_RECORD) as PNG files.

  recframes.py REC OUTDIR FIRST LAST [STEP]     frames FIRST..LAST (record numbers), every STEP

Each record is a u32 length then zlib(320x200 pixel bytes + 48 bytes of VIDC registers).
Record numbers count presented frames, which is about the engine frame number.
"""
import os, struct, sys, zlib

def vidc_rgb(byte, regs):
    r = regs[(byte & 15) * 3:(byte & 15) * 3 + 3]
    R, G, B = (r[0] >> 4) & 7, (r[1] >> 4) & 3, (r[2] >> 4) & 7
    if byte & 0x10: R |= 8
    if byte & 0x20: G |= 4
    if byte & 0x40: G |= 8
    if byte & 0x80: B |= 8
    return R * 17, G * 17, B * 17

def write_png(path, fb, regs):
    lut = [vidc_rgb(b, regs) for b in range(256)]
    raw = b''.join(b'\0' + bytes(c for x in range(320) for c in lut[fb[y * 320 + x]]) for y in range(200))
    ch = lambda t, b: struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', 320, 200, 8, 2, 0, 0, 0))
                           + ch(b'IDAT', zlib.compress(raw, 6)) + ch(b'IEND', b''))

def frames(path):
    with open(path, 'rb') as f:
        while True:
            h = f.read(4)
            if len(h) < 4: return
            n, = struct.unpack('<I', h)
            z = f.read(n)
            if len(z) < n: return
            yield z

def main():
    rec, out, first, last = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
    step = int(sys.argv[5]) if len(sys.argv) > 5 else 1
    os.makedirs(out, exist_ok=True)
    for i, z in enumerate(frames(rec)):
        if i > last: break
        if i >= first and (i - first) % step == 0:
            raw = zlib.decompress(z)
            write_png(os.path.join(out, f'frame{i:06d}.png'), raw[:64000], raw[64000:64048])

if __name__ == '__main__':
    main()
