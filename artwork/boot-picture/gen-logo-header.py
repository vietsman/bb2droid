#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Turn the boot picture PNG into the kernel header board-q20-display-logo.h.

The picture is stored as the frame buffer's own pixels (BGRx, 720x720) in one
raw-deflate stream.  The kernel inflates it into the frame buffer with
zlib_inflate_blob() (CONFIG_ZLIB_INFLATE), so there is no palette and no
cell grid: any 720x720 PNG is shown pixel for pixel.  Standard library only.

    gen-logo-header.py <picture.png> -o <header.h>

A transparent pixel is blended over black (the panel starts black).  The PNG
must be 8-bit, non-interlaced, and 720x720, the panel's size.
"""
import argparse
import struct
import sys
import zlib

WIDTH = HEIGHT = 720
SIGNATURE = b'\x89PNG\r\n\x1a\n'
# Bytes per pixel of a PNG row, by colour type (bit depth 8).
CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}


def die(message):
    sys.stderr.write('gen-logo-header: %s\n' % message)
    sys.exit(1)


def read_png(path):
    """(width, height, rows of (r, g, b, a)), filters undone and palette expanded."""
    with open(path, 'rb') as source:
        data = source.read()
    if data[:8] != SIGNATURE:
        die('%s is not a PNG' % path)
    pos, idat, palette, trans = 8, bytearray(), None, None
    header = None
    while pos + 12 <= len(data):
        length = struct.unpack('>I', data[pos:pos + 4])[0]
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        crc = struct.unpack('>I', data[pos + 8 + length:pos + 12 + length])[0]
        if len(body) != length or zlib.crc32(kind + body) & 0xffffffff != crc:
            die('a %s chunk of %s is damaged' % (kind.decode('ascii', 'replace'), path))
        pos += 12 + length
        if kind == b'IHDR':
            header = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            palette = [tuple(body[i:i + 3]) for i in range(0, len(body), 3)]
        elif kind == b'tRNS':
            trans = body
        elif kind == b'IDAT':
            idat += body
        elif kind == b'IEND':
            break
    if header is None or not idat:
        die('%s has no header or no image data' % path)
    width, height, depth, colour, compression, filter_method, interlace = header
    if depth != 8 or compression or filter_method or interlace or colour not in CHANNELS:
        die('%s: only 8-bit, non-interlaced images of colour types 0, 2, 3, 4 and 6 are read '
            '(depth %d, colour %d, interlace %d)' % (path, depth, colour, interlace))
    if colour == 3 and palette is None:
        die('%s is a palette image without a palette' % path)
    try:
        raw = zlib.decompress(bytes(idat))
    except zlib.error as problem:
        die('%s: the image data does not decompress: %s' % (path, problem))
    bpp = CHANNELS[colour]
    stride = width * bpp
    if len(raw) != height * (stride + 1):
        die('%s: the image data is %d bytes, not %d rows of %d' % (path, len(raw), height, stride))
    rows, previous, pos = [], bytearray(stride), 0
    for _y in range(height):
        filter_type = raw[pos]
        line = bytearray(raw[pos + 1:pos + 1 + stride])
        pos += stride + 1
        for i in range(stride):
            left = line[i - bpp] if i >= bpp else 0
            up = previous[i]
            up_left = previous[i - bpp] if i >= bpp else 0
            if filter_type == 1:
                line[i] = (line[i] + left) & 255
            elif filter_type == 2:
                line[i] = (line[i] + up) & 255
            elif filter_type == 3:
                line[i] = (line[i] + ((left + up) >> 1)) & 255
            elif filter_type == 4:
                estimate = left + up - up_left
                pa, pb, pc = abs(estimate - left), abs(estimate - up), abs(estimate - up_left)
                line[i] = (line[i] + (left if pa <= pb and pa <= pc else up if pb <= pc else up_left)) & 255
            elif filter_type != 0:
                die('%s: unknown row filter %d' % (path, filter_type))
        rows.append(line)
        previous = line
    pixels = []
    for line in rows:
        row = []
        for i in range(0, stride, bpp):
            if colour == 0:
                grey = line[i]
                pixel = (grey, grey, grey, 255)
            elif colour == 2:
                pixel = (line[i], line[i + 1], line[i + 2], 255)
            elif colour == 3:
                index = line[i]
                if index >= len(palette):
                    die('%s: palette index %d is out of range' % (path, index))
                red, green, blue = palette[index]
                pixel = (red, green, blue, trans[index] if trans and index < len(trans) else 255)
            elif colour == 4:
                pixel = (line[i], line[i], line[i], line[i + 1])
            else:
                pixel = (line[i], line[i + 1], line[i + 2], line[i + 3])
            row.append(pixel)
        pixels.append(row)
    return width, height, pixels


def bgrx(width, height, pixels):
    """The frame buffer bytes: B, G, R and an unused byte per pixel, alpha over black."""
    out = bytearray()
    for y in range(height):
        for x in range(width):
            red, green, blue, alpha = pixels[y][x]
            out += bytes((blue * alpha // 255, green * alpha // 255, red * alpha // 255, 0))
    return bytes(out)


def deflate(data):
    """One raw-deflate stream (no zlib header), as zlib_inflate_blob() expects it."""
    stream = zlib.compressobj(9, zlib.DEFLATED, -15)
    return stream.compress(data) + stream.flush()


def header(packed, pixels):
    lines = ['/* SPDX-License-Identifier: Apache-2.0 */',
             '/*',
             ' * The boot picture: %dx%d frame buffer pixels (BGRx), one raw-deflate stream.' % (WIDTH, HEIGHT),
             ' * Inflated into the frame buffer by q20_fb_step_logo() (board-q20-display.c).',
             ' * Generated by artwork/boot-picture/gen-logo-header.py; do not edit.',
             ' */',
             '#ifndef __MACH_MSM_BOARD_Q20_DISPLAY_LOGO_H',
             '#define __MACH_MSM_BOARD_Q20_DISPLAY_LOGO_H',
             '',
             '#define Q20_LOGO_W\t\t%d' % WIDTH,
             '#define Q20_LOGO_H\t\t%d' % HEIGHT,
             '#define Q20_LOGO_BYTES\t\t(Q20_LOGO_W * Q20_LOGO_H * 4)',
             '',
             'static const unsigned char q20_logo_z[%d] = {' % len(packed)]
    for i in range(0, len(packed), 12):
        lines.append('\t' + ' '.join('0x%02x,' % byte for byte in packed[i:i + 12]))
    lines += ['};', '', '#endif', '']
    return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('png')
    parser.add_argument('-o', '--output', required=True)
    args = parser.parse_args()
    width, height, pixels = read_png(args.png)
    if (width, height) != (WIDTH, HEIGHT):
        die('%s is %dx%d; the panel is %dx%d' % (args.png, width, height, WIDTH, HEIGHT))
    raw = bgrx(width, height, pixels)
    packed = deflate(raw)
    with open(args.output, 'w', encoding='ascii') as target:
        target.write(header(packed, pixels))
    sys.stderr.write('%s: %d bytes BGRx -> %d bytes of raw deflate\n' % (args.output, len(raw), len(packed)))


if __name__ == '__main__':
    main()
