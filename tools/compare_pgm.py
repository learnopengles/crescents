#!/usr/bin/env python3
"""Compare two 16-bit binary PGMs (P5, maxval > 255) of the same size.

Usage: python3 tools/compare_pgm.py a.pgm b.pgm [--png out.png]

Prints each mean and the mean absolute difference, RMSE, 99th percentile and
maximum of |a - b|, all as fractions of full scale. --png writes an 8-bit
greyscale PNG of a | b | 4 * |a - b| side by side.
"""
import argparse
import math
import struct
import sys
import zlib


def read_pgm(path):
    with open(path, "rb") as f:
        data = f.read()
    tokens, pos = [], 0
    while len(tokens) < 4:
        while pos < len(data) and data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            while pos < len(data) and data[pos:pos + 1] != b"\n":
                pos += 1
            continue
        start = pos
        while pos < len(data) and not data[pos:pos + 1].isspace():
            pos += 1
        tokens.append(data[start:pos])
    pos += 1  # the single whitespace byte after maxval
    if tokens[0] != b"P5":
        sys.exit(f"{path}: not a binary PGM (P5)")
    w, h, maxval = int(tokens[1]), int(tokens[2]), int(tokens[3])
    if maxval < 256 or maxval > 65535:
        sys.exit(f"{path}: maxval {maxval} is not 16-bit")
    count = w * h
    if len(data) - pos < 2 * count:
        sys.exit(f"{path}: truncated pixel data")
    values = struct.unpack(f">{count}H", data[pos:pos + 2 * count])
    return w, h, [v / maxval for v in values]


def write_png(path, w, h, rows):
    raw = b"".join(b"\x00" + bytes(r) for r in rows)

    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body +
                struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("a")
    p.add_argument("b")
    p.add_argument("--png")
    args = p.parse_args()
    wa, ha, a = read_pgm(args.a)
    wb, hb, b = read_pgm(args.b)
    if (wa, ha) != (wb, hb):
        sys.exit(f"size mismatch: {args.a} is {wa}x{ha}, {args.b} is {wb}x{hb}")
    n = len(a)
    diff = [abs(x - y) for x, y in zip(a, b)]
    ranked = sorted(diff)
    p99 = ranked[min(n - 1, math.ceil(0.99 * n) - 1)]
    print(f"size {wa}x{ha}")
    print(f"mean a      {sum(a) / n:.6f}  ({args.a})")
    print(f"mean b      {sum(b) / n:.6f}  ({args.b})")
    print(f"mean |a-b|  {sum(diff) / n:.6f}")
    print(f"rmse        {math.sqrt(sum(d * d for d in diff) / n):.6f}")
    print(f"p99 |a-b|   {p99:.6f}")
    print(f"max |a-b|   {ranked[-1]:.6f}")
    if args.png:
        def byte(v):
            return max(0, min(255, round(v * 255)))
        rows = []
        for j in range(ha):
            s = slice(j * wa, (j + 1) * wa)
            rows.append([byte(v) for v in a[s]] + [byte(v) for v in b[s]] +
                        [byte(4 * v) for v in diff[s]])
        write_png(args.png, 3 * wa, ha, rows)
        print(f"png         {args.png}")


if __name__ == "__main__":
    main()
