#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Check the boot picture header against the PNG it was made from.

The header holds one raw-deflate stream of 720x720 BGRx frame buffer pixels.
This test inflates it and compares every byte with what q20_logo.png gives:
0 differing bytes expected.  Standard library only.

    host-draw-test.py [header.h]
"""
import importlib.util
import os
import re
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    generator = load('gen_logo_header', os.path.join(HERE, 'gen-logo-header.py'))
    header = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, 'out', 'board-q20-display-logo.h')
    with open(header, encoding='ascii') as source:
        text = source.read()
    declared = re.search(r'q20_logo_z\[(\d+)\]', text)
    packed = bytes(int(value, 16) for value in re.findall(r'0x([0-9a-f]{2}),', text))
    if not declared or int(declared.group(1)) != len(packed):
        sys.exit('host-draw-test: the header declares %s bytes but holds %d'
                 % (declared.group(1) if declared else 'nothing', len(packed)))
    raw = zlib.decompress(packed, -15)
    width, height, pixels = generator.read_png(os.path.join(HERE, 'q20_logo.png'))
    want = generator.bgrx(width, height, pixels)
    if len(raw) != width * height * 4:
        sys.exit('host-draw-test: inflated %d bytes, expected %d' % (len(raw), width * height * 4))
    differing = sum(1 for a, b in zip(raw, want) if a != b)
    print('host-draw-test: %dx%d, %d bytes, %d differing' % (width, height, len(raw), differing))
    sys.exit(1 if differing else 0)


if __name__ == '__main__':
    main()
