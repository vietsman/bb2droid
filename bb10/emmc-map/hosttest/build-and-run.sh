#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Logic test only: builds emmc-map natively for Linux against shim/shim.h inside a container (gcc)
# and runs cases.sh there. It says nothing about QNX, about the real file system or about the real
# eMMC driver.
#
#   bb10/emmc-map/hosttest/build-and-run.sh        (no arguments)
#
# Overrides: BB2DROID_BB10_IMAGE (default bb2droid-bb10-build; any Linux image with gcc and python3
#            works), BB2DROID_EMMCMAP_HOSTTEST_WORK (default ../out/work/hosttest; receives the
#            binary and hosttest-output.txt).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$here/.." && pwd)
profile=$(cd "$src/../.." && pwd)/devices/${DEVICE:-classic}/bb10
work=${BB2DROID_EMMCMAP_HOSTTEST_WORK:-$src/out/work/hosttest}
image=${BB2DROID_BB10_IMAGE:-bb2droid-bb10-build}
command -v docker >/dev/null 2>&1 || PATH=$PATH:/Applications/Docker.app/Contents/Resources/bin
mkdir -p "$work"
work=$(cd "$work" && pwd)
docker run --rm --network none --entrypoint /bin/sh -v "$src:/src:ro" -v "$src/../common:/common:ro" -v "$profile:/profile:ro" -v "$work:/t" "$image" -euc '
    gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -I /src/hosttest/shim -I /profile \
        -include /src/hosttest/shim/shim.h /src/emmc-map.c -o /t/emmc-map-linuxtest
    sh /src/hosttest/cases.sh' 2>&1 | tee "$work/hosttest-output.txt"
