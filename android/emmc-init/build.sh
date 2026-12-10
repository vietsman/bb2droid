#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Builds q20-emmc-init, the first step of the ramdisk for the installation on the internal storage
# (fork): a static ARMv7 executable for Linux, from q20-emmc-init.c.
#
#   android/emmc-init/build.sh        -> android/emmc-init/out/q20-emmc-init (+ .sha256)
#
# Input: a complete Android NDK (with its sysroot and static libc), r27c or later, in
# local/android-ndk-r27c, or the NDK folder named by BB2DROID_NDK_FULL. The r23c of local/ that the
# BB10 side uses holds only the LLVM tools and cannot link this.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
ndk=${BB2DROID_NDK_FULL:-$root/local/android-ndk-r27c}
host=$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64
cc=$ndk/toolchains/llvm/prebuilt/$host/bin/armv7a-linux-androideabi30-clang
[ -x "$cc" ] || { echo "missing: $cc (a complete NDK, see the header)" >&2; exit 1; }
mkdir -p "$here/out"
"$cc" -static -O2 -Wall -Wextra -Werror -fno-stack-protector -o "$here/out/q20-emmc-init" "$here/q20-emmc-init.c"
"$ndk/toolchains/llvm/prebuilt/$host/bin/llvm-strip" "$here/out/q20-emmc-init"
file "$here/out/q20-emmc-init" 2>/dev/null | grep -q 'statically linked' || { echo "not a static executable" >&2; exit 1; }
(cd "$here/out" && shasum -a 256 q20-emmc-init | tee q20-emmc-init.sha256)
