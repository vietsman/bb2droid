#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Check a QCOM-packed colour-bar frame for lost CSI bytes.

The CSID turns the sensor's MIPI RAW10 byte stream (4 pixels in 5 bytes:
four high bytes, then one byte with the four 2-bit low parts) into 10-bit
pixels.  When bytes are lost before that step, the 5-byte groups slip:
a pixel takes its high 8 bits from a low-bits byte, or its low 2 bits
from a high byte.  With 100 % colour bars (every pixel 0 or 1023) the
slip can be read back.  Each 4-pixel group is matched against the five
possible byte phases.  A steady loss shows as a phase that moves by the
same step every few groups.

    mipi-phase.py frame.raw                  (front: 1612x1208, stride 2160)
    mipi-phase.py frame.raw --width 1640 --height 926 --stride 2192 --lines 0,1,600

Output: per line, the runs of (phase, groups).  At the end: the most common
phase step between runs, the run length, and the byte ratio that implies.
For example, +3 every 5 groups means 2 of every 27 input bytes were lost
(input/consumed 27/25).
"""
import argparse
import collections
import struct
import sys


def qcom_line(data, y, stride, width):
    words = struct.unpack_from('<%dQ' % (stride // 8), data, y * stride)
    px = []
    for w in words:
        px += [(w >> (10 * i)) & 0x3FF for i in range(6)]
    return px[:width]


def phase_of(group):
    """0: aligned; 1..4: the high-bits byte of pixel 4-o is a low-bits byte; -1: no phase fits."""
    hi = [p >> 2 for p in group]
    lo = [p & 3 for p in group]
    if all(h in (0, 255) for h in hi) and all((l == 3) == (h == 255) for h, l in zip(hi, lo)):
        return 0
    for o in (1, 2, 3, 4):
        k = 4 - o
        if all(h in (0, 255) for i, h in enumerate(hi) if i != k):
            return o
    return -1


def runs_of(px):
    out = []
    cur, n = None, 0
    for g in range(0, len(px) - 3, 4):
        p = phase_of(px[g:g + 4])
        if p == cur:
            n += 1
        else:
            if cur is not None:
                out.append((cur, n))
            cur, n = p, 1
    out.append((cur, n))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('raw')
    ap.add_argument('--width', type=int, default=1612)
    ap.add_argument('--height', type=int, default=1208)
    ap.add_argument('--stride', type=int, default=2160)
    ap.add_argument('--lines', default='0,1,2,600,1200', help='lines to print (comma separated)')
    a = ap.parse_args(argv)
    data = open(a.raw, 'rb').read()
    if len(data) < a.stride * a.height:
        sys.exit('%s: %d bytes, %dx%d with stride %d needs %d' % (a.raw, len(data), a.width, a.height, a.stride,
                                                                  a.stride * a.height))
    show = {int(x) for x in a.lines.split(',') if x}
    steps = collections.Counter()
    lengths = collections.Counter()
    for y in range(a.height):
        r = runs_of(qcom_line(data, y, a.stride, a.width))
        if y in show:
            print('line %d: %s%s' % (y, r[:16], ' ...' if len(r) > 16 else ''))
        # phase steps between neighbouring runs that both have a phase other than 0 (0 is also the
        # reading of a flat bar, where every phase looks aligned)
        for (p1, n1), (p2, _n2) in zip(r, r[1:]):
            if p1 > 0 and p2 > 0:
                steps[(p2 - p1) % 5] += 1
                lengths[n1] += 1
    if not steps:
        print('no phase steps: the bytes look aligned (or the frame has no alternating bars)')
        return 0
    step, count = steps.most_common(1)[0]
    run, _c = lengths.most_common(1)[0]
    print('phase step %+d (mod 5) in %d of %d steps; most common run %d groups (%d pixels, %d bytes)'
          % (step, count, sum(steps.values()), run, 4 * run, 5 * run))
    lost = (5 - step) % 5
    print('=> about %d byte(s) lost every %d bytes: input/consumed %d/%d = %.3f'
          % (lost, 5 * run + lost, 5 * run + lost, 5 * run, (5 * run + lost) / (5.0 * run)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
