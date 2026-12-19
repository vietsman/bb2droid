<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->
# Boot chooser app

The BB10 app of the boot chooser: the **Android Switcher** icon on the BB10 home screen. It is a full-screen
native app that shows what the boot chooser is doing and lets the user start Android, run a rehearsal,
cancel, change the boot settings and pick a system when the boot chooser asks at boot.

## How it fits the handoff

The app has no authority of its own. It runs as an unsigned development-mode BAR (uid 100 and an app
gid given by the installer) and only talks to the boot chooser (`../boot-chooser`, running as root)
through two PPS objects:

- `/pps/services/bb2droid/status` (root:<app gid> 0640): read with `?wait,delta` in a thread and merged;
  the whole object is read again every 5 s.
- `/pps/services/bb2droid/request` (root:<app gid> 0620): one write per request with `req::<verb>`,
  `n::<pid+sequence>.<epoch>` and `arg::<value>`. Verbs: `hello refresh seen go cancel set reset choose`.
  The next request is sent only after the previous one was acknowledged.

The boot chooser checks every request against its allow-lists and value ranges. For `go` it checks
the lock state, battery, the sha256 of the tools and the boot bundle, and the SD card again before it
starts the handoff. The confirmation is shown on the app's screen; with `go_confirm=system` the boot
chooser adds a system dialog. While the app is in front (it sends `seen fg` every 20 s) the boot
chooser shows no dialogs of its own.

Screens: home (state, next boot, Start Android / Rehearse), progress (eight steps with start time,
duration and result, a bar with the time left, recent log lines, Cancel, and on failure the cause
and what to do), settings, details, how it works, boot choice. All text is English.

Window and input: `libscreen.so.1` is loaded with `dlopen`, the app creates a full-screen RGBX8888
window with two buffers and draws in software. Input is touch, keyboard (arrows, Enter, Esc, letter
shortcuts) and the trackpad. `libbps.so.3` is loaded with `dlopen` for navigator events (exit, back,
window state); without it the app uses screen events only. The executable links only `libc.so.3`;
its start-up code is the project's own ([`bb10/common`](../common/README.md)), and the build fails
if the link map shows anything else taken from the BB10 SDK.
The app logs to `logs/boot-chooser-app.log` in its sandbox.

## Files

| File | Purpose |
|---|---|
| `main.c` | window, input, life cycle, channel thread (phone only) |
| `ui.c`, `ui.h` | screens, layout, input handling (platform independent; the host test uses them as they are) |
| `gfx.c`, `gfx.h` | rectangles, rounded corners, circles, antialiased text |
| `chan.c`, `chan.h` | PPS read and write, merging deltas |
| `font.h`, `make-font.py`, `dejavu-2.33.sha256`, `FONT-LICENSE.txt` | bitmap font tables (`font_data.c` is generated at build time and not kept), the sha256 of the two font files they are made from, and the font licence |
| `bar-descriptor.xml` | package id, name, version, the single permission `run_native`, no system chrome |
| `make-bar.py` | packs the unsigned development-mode BAR in the format of the SDK's "BlackBerry Elf BAR Packager 1.11" `-devMode` |
| `make-icon.py` | draws the 90×90 icon with the Python standard library |
| `build.sh` | builds `out/boot-chooser.bar` |
| `install.sh` | installs the BAR on the phone through the boot chooser's `device-install.sh app` |
| `hosttest.sh`, `hosttest/uitest.c` | host tests |

The Package-Id and the installed name (`<id>.<Package-Id>`) are derived from the id in
`bar-descriptor.xml`, so they stay the same across versions; `build.sh` prints them and writes them
to `out/boot-chooser-app.info`.

## Inputs

All inputs come from the git-ignored `local/` folder at the repository root; each can be overridden.

| Variable | Default | What |
|---|---|---|
| `BB2DROID_NDK_BIN` | `local/android-ndk-r23c/toolchains/llvm/prebuilt/<host>/bin` | Android NDK r23c (clang, llvm-readelf, llvm-objdump) |
| `BB2DROID_BB10_SYSROOT` | `local/bb10-sysroot` | BB10 NDK target sysroot (`usr/include`, `armle-v7/lib`) |
| `BB2DROID_BB10_SDK_INCLUDE` | `local/bb10-sdk-include` | BB10 SDK headers for `screen/` and `bps/` (declarations only) |
| `BB2DROID_FONT_DIR` | `local/dejavu` | `DejaVuSans.ttf` and `DejaVuSans-Bold.ttf` of DejaVu Fonts 2.33 |
| `BB2DROID_BB10_IMAGE` | `bb2droid-bb10-build` | Docker image with `arm-linux-gnueabi-ld.bfd` |
| `BB2DROID_APP_DATE` | `2026-12-07` | time stamp of the entries in the BAR; fixed so the build is reproducible |

Python 3 with Pillow is needed for `make-font.py`.

### Fonts

The app uses DejaVu Fonts 2.33 (<https://dejavu-fonts.github.io/>). The release archive is
<https://sourceforge.net/projects/dejavu/files/dejavu/2.33/dejavu-fonts-ttf-2.33.tar.bz2>; put
`DejaVuSans.ttf` and `DejaVuSans-Bold.ttf` from its `ttf/` folder into `local/dejavu/`.

`make-font.py` compares the sha256 of both files with `dejavu-2.33.sha256` and stops, naming the
expected release, when one differs: another release has other glyph outlines, so the bitmaps and
the BAR would not be the ones this tree was tested with. Only glyph coverage bitmaps derived from
the fonts are compiled into the app. The DejaVu licence, `FONT-LICENSE.txt`, is the `LICENSE` file
of that release and is packed into the BAR unchanged.

### Icon

`make-icon.py` draws a green rounded tile with the white head of the Android robot and a white two-way
arrow under it. The Android robot is reproduced or modified from work created and shared by Google
and used according to terms described in the Creative Commons 3.0 Attribution License.

## Build

```sh
bash bb10/boot-chooser-app/build.sh
```

Output: `out/boot-chooser.bar`, `out/boot-chooser.bar.sha256`, `out/boot-chooser-app.info`; intermediates
in `out/work/`. The build needs no network and no phone. It fails if the executable contains a
privileged instruction, has an interpreter other than `/usr/lib/ldqnx.so.2`, or needs a library other
than `libc.so.3` at load time.

## Test

```sh
sh bb10/boot-chooser-app/hosttest.sh        # last line: app-test PASS=<n> FAIL=0
```

1. `make-bar.py` against BAR packages made by BlackBerry's SDK packager: each is rebuilt from its own
   descriptor, files and time stamp and must come out byte for byte identical. Those packages are not
   part of this repository; set `BB2DROID_APP_SDK_BARS` to a folder that holds some (`*.bar`). Without it
   this part is skipped with a notice.
2. `out/boot-chooser.bar`, if built: manifest fields, permissions, entry order, SHA-512 of the assets.
3. The screens, input and channel code built for the host and run through the scenarios in
   `hosttest/uitest.c`. Every screen is rendered into a temporary folder that is deleted afterwards.
   To look at them, set `BB2DROID_APP_SHOT_DIR` to an existing folder outside the repository; rendered
   screens are not kept in the tree.

## Install

The boot chooser must already be installed (`../boot-chooser/install.sh`). The phone's installer
must accept unsigned development-mode packages.

```sh
BB2DROID_SSH=/path/to/root-ssh-helper sh bb10/boot-chooser-app/install.sh   # last line: CHOOSER app OK ...
```

`BB2DROID_SSH` has no default: it names a program that runs its first argument as a root shell
command on the phone and passes stdin through. An installed app is replaced. To remove the app:

```sh
"$BB2DROID_SSH" 'sh -s app-remove' < bb10/boot-chooser/device-install.sh
```
