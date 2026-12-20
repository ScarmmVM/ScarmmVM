#!/usr/bin/env python3
"""Locate the RISC OS pointer (cyan/blue arrow) in an arcctl PNG screenshot; prints its tip x y."""
import sys, zlib, struct

def read_png(p):
    d = open(p, 'rb').read(); i = 8; idat = b''
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i+8])
        if t == b'IHDR': w, h = struct.unpack('>II', d[i+8:i+16])
        if t == b'IDAT': idat += d[i+8:i+8+n]
        i += 12 + n
    raw = zlib.decompress(idat)
    rows = [raw[y*(w*3+1)+1:(y+1)*(w*3+1)] for y in range(h)]  # filter 0 only (our writer)
    return w, h, rows

w, h, rows = read_png(sys.argv[1])
pts = [(x, y) for y in range(h) for x in range(w)
       if rows[y][x*3] < 0x40 and rows[y][x*3+1] > 0x80 and rows[y][x*3+2] > 0xa0]
if not pts:
    sys.exit('pointer not found')
y0 = min(p[1] for p in pts)
x0 = min(p[0] for p in pts if p[1] <= y0 + 1)
print(x0, y0)
