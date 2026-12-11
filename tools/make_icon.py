#!/usr/bin/env python3
"""Export the Graphite + Amber convergence mark. Usage: make_icon.py OUT.png [OUT.svg].
Pure standard-library rasterization; the favicon and 512px tile share this geometry.
"""
import math
from pathlib import Path
import struct
import sys
import zlib

BG = (16, 18, 21)
AMBER = (232, 184, 109)
SEGMENTS = [(28,29,64,29,12),(28,99,64,99,12),
            (28,49,42,49,10),(42,49,60,64,10),
            (28,79,42,79,10),(42,79,60,64,10),(28,64,98,64,10)]


def contains(x, y):
    if x < 28:
        return False
    if x >= 64 and 29 <= math.hypot(x-64, y-64) <= 41:
        return True
    for ax, ay, bx, by, width in SEGMENTS:
        dx, dy = bx-ax, by-ay
        t = max(0, min(1, ((x-ax)*dx+(y-ay)*dy)/(dx*dx+dy*dy)))
        if math.hypot(x-ax-t*dx, y-ay-t*dy) <= width/2:
            return True
    return False


def chunk(tag, data):
    return struct.pack(">I", len(data))+tag+data+struct.pack(">I", zlib.crc32(tag+data)&0xffffffff)


def export_png(path):
    size = 512
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        for x in range(size):
            n = sum(contains((x+sx)/4, (y+sy)/4) for sx,sy in ((.25,.25),(.75,.25),(.25,.75),(.75,.75)))
            rows.extend(round(a+(b-a)*n/4) for a,b in zip(BG, AMBER))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",size,size,8,2,0,0,0))+
                     chunk(b"IDAT",zlib.compress(rows,9))+chunk(b"IEND",b""))


def export_svg(path):
    parts = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 128 128">',
             '<rect width="128" height="128" rx="24" fill="#101215"/>',
             '<defs><clipPath id="mark"><path d="M28 0h100v128H28z"/></clipPath></defs>',
             '<g clip-path="url(#mark)" fill="none" stroke="#e8b86d" stroke-linecap="round" stroke-linejoin="round">',
             '<path d="M64 29a35 35 0 0 1 0 70" stroke-width="12"/>']
    parts += [f'<path d="M{ax} {ay}L{bx} {by}" stroke-width="{w}"/>' for ax,ay,bx,by,w in SEGMENTS]
    path.write_text(''.join(parts)+"</g></svg>\n")


if __name__ == "__main__":
    export_png(Path(sys.argv[1]))
    if len(sys.argv)>2:
        export_svg(Path(sys.argv[2]))
