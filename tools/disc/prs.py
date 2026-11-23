#!/usr/bin/env python3
"""PRS decompression (SEGA's LZ77 variant used by Sonic Adventure's .PRS files).

usage: prs.py <in.prs> <out>        decompress one file
       import prs; prs.decompress(data) -> bytes

The stream interleaves control bytes (read LSB first, a new byte whenever the
previous 8 bits are used up) with data:
  1                literal: copy the next byte
  0 1  lo hi       long copy: w = lo | hi << 8; w == 0 ends the stream;
                   offset = (w >> 3) - 8192 (-8192..-1); length = (w & 7) + 2,
                   or, if w & 7 == 0, the next byte + 1
  0 0  b1 b0  off  short copy: length = (b1 << 1 | b0) + 2, offset = off - 256
Copies may overlap their own output (offset > -length repeats bytes).
"""
import sys


def decompress(src):
    src = bytes(src)
    n = len(src)
    out = bytearray()
    i = 0
    ctrl = 0
    left = 0

    def bit():
        nonlocal ctrl, left, i
        if left == 0:
            ctrl = src[i]
            i += 1
            left = 8
        left -= 1
        b = ctrl & 1
        ctrl >>= 1
        return b

    while i < n:
        if bit():
            if i >= n:
                break
            out.append(src[i])
            i += 1
            continue
        if bit():
            if i + 1 >= n:
                break
            w = src[i] | (src[i + 1] << 8)
            i += 2
            if w == 0:
                break
            off = (w >> 3) - 8192
            cnt = w & 7
            if cnt == 0:
                cnt = src[i] + 1
                i += 1
            else:
                cnt += 2
        else:
            hi = bit()
            lo = bit()
            cnt = (hi << 1 | lo) + 2
            off = src[i] - 256
            i += 1
        start = len(out) + off
        if start < 0:  # before the start of the output: zeros (as prsx.c)
            for _ in range(cnt):
                p = len(out) + off
                out.append(out[p] if p >= 0 else 0)
        elif -off >= cnt:
            out += out[start:start + cnt]
        else:  # overlapping: the pattern of -off bytes repeats
            for k in range(cnt):
                out.append(out[start + k])
    return bytes(out)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    data = open(sys.argv[1], "rb").read()
    out = decompress(data)
    open(sys.argv[2], "wb").write(out)
    print("%s: %d -> %d bytes" % (sys.argv[1], len(data), len(out)))


if __name__ == "__main__":
    main()
