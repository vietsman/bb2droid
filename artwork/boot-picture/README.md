<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->
# Boot picture

The picture the kernel shows on the panel from the handoff until Android draws
its first frame.  It is the project's 720x720 PNG, shown pixel for pixel: no
palette, no grid, any number of colours.

- The Android robot is reproduced or modified from work created and shared by Google and
  used according to terms described in the Creative Commons 3.0 Attribution License.
- No BlackBerry logo is drawn unless the picture itself has one.

| File | What it is |
|---|---|
| `q20_logo.png` | the picture: 720x720, 8-bit, non-interlaced PNG (any colour type); a transparent pixel is blended over black |
| `gen-logo-header.py` | turns the PNG into the C header `board-q20-display-logo.h`: the frame buffer's pixels (BGRx) as one raw-deflate stream; standard library only |
| `host-draw-test.py` | inflates that stream and compares every byte with the PNG: `0 differing` expected |
| `mklogo.py` | the old pixel-art generator (needs Pillow); kept as an example of how such a picture can be drawn |

## How it reaches the kernel

The kernel does not read the PNG.  The panel frame buffer is 32 bits per pixel
(BGRx), and the header holds exactly those pixels, deflated.  The display code
(`q20_fb_step_logo()` in `board-q20-display.c`) inflates the stream straight
into the frame buffer with `zlib_inflate_blob()` (`CONFIG_ZLIB_INFLATE`).

To change the picture:

    cp <new picture>.png q20_logo.png
    python3 -I gen-logo-header.py q20_logo.png -o out/board-q20-display-logo.h
    python3 -I host-draw-test.py out/board-q20-display-logo.h

Then update the kernel patch that carries the header (a new patch at the end
of `kernel/msm8960/patches`, as `CONTRIBUTING.md` says for kernel changes) and
rebuild the kernel.  The PNG must be 720x720: the picture fills the panel.

## Test

    python3 -I host-draw-test.py [out/board-q20-display-logo.h]

Needs no compiler.  It reads the header, inflates the stream, decodes the PNG
and compares all 2,073,600 bytes; it also checks the declared length.
