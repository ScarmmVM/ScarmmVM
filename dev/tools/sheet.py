#!/usr/bin/env python3
"""Tile engine snapshots (shots/frame*.png) into one contact sheet.
   sheet.py [out.png] [cols]"""
import os, struct, sys, zlib

def read(p):
    d = open(p, 'rb').read(); i = 8; idat = b''
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i+8])
        if t == b'IHDR': w, h = struct.unpack('>II', d[i+8:i+16])
        if t == b'IDAT': idat += d[i+8:i+8+n]
        i += 12 + n
    raw = zlib.decompress(idat)
    return w, h, [raw[y*(w*3+1)+1:(y+1)*(w*3+1)] for y in range(h)]

D = os.environ.get('SCARM_SHOTDIR', 'shots')
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(D, 'sheet.png')
cols = int(sys.argv[2]) if len(sys.argv) > 2 else 3
files = sorted(f for f in os.listdir(D) if f.startswith('frame'))
rows = (len(files) + cols - 1) // cols
W, H = 320 * cols + 4 * (cols - 1), 200 * rows + 4 * (rows - 1)
canvas = [bytearray(b'\x40' * W * 3) for _ in range(H)]
for k, f in enumerate(files):
    w, h, px = read(os.path.join(D, f))
    ox, oy = (k % cols) * 324, (k // cols) * 204
    for y in range(h): canvas[oy + y][ox * 3:(ox + w) * 3] = px[y]
raw = b''.join(b'\0' + bytes(r) for r in canvas)
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
open(out, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0)) +
                      chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
print(' '.join(f[5:10] for f in files))
