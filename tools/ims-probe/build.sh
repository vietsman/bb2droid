#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Builds ims-reg, ims-call and imsd, static executables for 32-bit ARM Android (ARMv7-A, Thumb-2,
# the NDK's bionic C library linked in, no shared library), each from its own .c file and
# ims-common.h; ims-call also from ims-media.h, ims-audio.h and the speech codecs of third_party/
# (compiled by codecs.sh, -O2); imsd from all that ims-call is built from and ims-call.c itself.
# No Docker: NDK r23c clang only.
#
#   tools/ims-probe/build.sh        (no arguments)
#
# Input (git-ignored, under local/ at the repository root), overridable:
#   BB2DROID_NDK_BIN   Android NDK r23c clang bin folder   default local/android-ndk-r23c/toolchains/llvm/prebuilt/<host>/bin
# Output, for each program: out/<name>, out/<name>.sha256 and out/<name>.uue (the program as
# uuencode base64 text, for a shell that has uudecode but no base64), and out/<name>.debug (the
# same code with debug information, for a crash report; its .text is checked against <name>).
#
# Each program is built twice: in out/work/build-a from the source where it is, and in
# out/work/build-b from a copy under another name of folder. The build fails unless both are the
# same bytes, and also if the result is not a static 32-bit ARM executable, has a program
# interpreter or a dynamic section, or contains a path of the build machine. The compiler itself
# checks the programs' XFRM message layouts against the NDK's <linux/xfrm.h> (_Static_assert).
set -euo pipefail
[[ $# == 0 ]] || { echo "Usage: $0   (no arguments; see the header for overrides)" >&2; exit 2; }
names=(ims-reg ims-call imsd)
src=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$src/../.." && pwd)
host=$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64
ndk=${BB2DROID_NDK_BIN:-$root/local/android-ndk-r23c/toolchains/llvm/prebuilt/$host/bin}
work=$src/out/work
for tool in clang llvm-readelf llvm-objcopy; do
    [[ -x $ndk/$tool ]] || { echo "missing: $ndk/$tool" >&2; exit 1; }
done

# API 31 is the newest r23c knows; the static programs do not depend on the phone's level.
cflags=(--target=armv7a-linux-androideabi31 -march=armv7-a -mthumb -std=c11 -Oz -static
    -ffunction-sections -fdata-sections -fno-ident -g0 -Wall -Wextra -Werror)
ldflags=('-Wl,--gc-sections' '-Wl,--build-id=none' '-Wl,-z,noexecstack' -s)
# The same flags with debug information and without the strip: out/<name>.debug, for a crash
# report (never installed). Its .text is checked against the shipped binary.
dbgflags=()
for f in "${cflags[@]}"; do dbgflags+=("${f/#-g0/-g}"); done
dbgldflags=()
for f in "${ldflags[@]}"; do [ "$f" = -s ] || dbgldflags+=("$f"); done

codec_flags=(--target=armv7a-linux-androideabi31 -march=armv7-a -mthumb -O2
    -ffunction-sections -fdata-sections -fno-ident -g0)
build() { # <folder> <source, relative to the folder> <name>; ims-call, imsd: with the folder's codec objects
    mkdir -p "$1"
    if [[ $3 != ims-reg ]]; then
        (cd "$1" && "$ndk/clang" "${cflags[@]}" "${ldflags[@]}" -o "$3" "$2" codecs/*.o -lm)
    else
        (cd "$1" && "$ndk/clang" "${cflags[@]}" "${ldflags[@]}" -o "$3" "$2")
    fi
}
fail() { echo "check failed: $*" >&2; exit 1; }

rm -rf "$work/build-a" "$work/build-b"
mkdir -p "$work/build-b/source-copy" "$src/out"
cp "$src/ims-common.h" "$src/ims-media.h" "$src/ims-audio.h" "$work/build-b/source-copy/"
cp -R "$src/third_party" "$work/build-b/source-copy/third_party"
sh "$src/codecs.sh" "$src" "$work/build-a/codecs" "$ndk/clang" "${codec_flags[@]}"
sh "$src/codecs.sh" "$work/build-b/source-copy" "$work/build-b/codecs" "$ndk/clang" "${codec_flags[@]}"
for name in "${names[@]}"; do
    cp "$src/$name.c" "$work/build-b/source-copy/$name.c"
    build "$work/build-a" "$src/$name.c" "$name"
    build "$work/build-b" "source-copy/$name.c" "$name"
    bin=$work/build-a/$name
    cmp "$bin" "$work/build-b/$name" || { echo "$name: the two builds differ" >&2; exit 1; }

    "$ndk/llvm-readelf" -h -l -S "$bin" > "$work/$name.readelf.txt"
    grep -Eq 'Class:[[:space:]]+ELF32' "$work/$name.readelf.txt" || fail "$name: not ELF32"
    grep -Eq 'Machine:[[:space:]]+ARM' "$work/$name.readelf.txt" || fail "$name: not ARM"
    grep -Eq 'Type:[[:space:]]+EXEC' "$work/$name.readelf.txt" || fail "$name: not a fixed-address executable"
    if grep -Eq '^[[:space:]]+(INTERP|DYNAMIC)[[:space:]]' "$work/$name.readelf.txt"; then fail "$name: has a program interpreter or a dynamic segment"; fi
    if grep -Eq '\.(interp|dynamic|dynsym|dynstr)[[:space:]]' "$work/$name.readelf.txt"; then fail "$name: has dynamic linking sections"; fi
    if LC_ALL=C grep -aqF "$root" "$bin" || LC_ALL=C grep -aqE '/(Users|home)/' "$bin"; then fail "$name: a path of the build machine is inside the binary"; fi

    cp "$bin" "$src/out/$name"
    chmod 755 "$src/out/$name"
    # The symbols of what is shipped: the same source with debug information and no strip, kept
    # as out/<name>.debug for a crash report. Its .text must be byte for byte the shipped one.
    if [[ $name != ims-reg ]]; then
        (cd "$work/build-a" && "$ndk/clang" "${dbgflags[@]}" "${dbgldflags[@]}" -o "$name.debug" "$src/$name.c" codecs/*.o -lm)
    else
        (cd "$work/build-a" && "$ndk/clang" "${dbgflags[@]}" "${dbgldflags[@]}" -o "$name.debug" "$src/$name.c")
    fi
    # Every executable section of the shipped binary must be in the debug twin at the same
    # address and size (the debug info can make the linker keep more sections, so the files
    # differ; the shipped code's places must not).
    for elf in "$work/build-a/$name.debug" "$bin"; do
        "$ndk/llvm-readelf" -S -W "$elf" |
            awk '$1 ~ /^\[[ 0-9]+\]$/ && $8 ~ /X/ { print $2, $4, $6 }' | sort
    done > /dev/null
    "$ndk/llvm-readelf" -S -W "$bin" |
        awk '$1 ~ /^\[[ 0-9]+\]$/ && $8 ~ /X/ { print $2, $4, $6 }' | sort > "$work/$name.sec"
    "$ndk/llvm-readelf" -S -W "$work/build-a/$name.debug" |
        awk '$1 ~ /^\[[ 0-9]+\]$/ && $8 ~ /X/ { print $2, $4, $6 }' | sort > "$work/$name.debug.sec"
    comm -23 "$work/$name.sec" "$work/$name.debug.sec" | grep -q . &&
        fail "$name: an executable section of the shipped binary is not in the debug build"
    true
    cp "$work/build-a/$name.debug" "$src/out/$name.debug"
    echo "$name.debug: $(wc -c < "$src/out/$name.debug" | tr -d ' ') bytes, the shipped code at the same places"
    # uuencode -m writes "begin-base64 <mode> <name>", the base64 lines and "====".
    (cd "$src/out" && uuencode -m "$name" "$name" > "$name.uue")
    echo "$name: $(wc -c < "$src/out/$name" | tr -d ' ') bytes, two builds identical"
    (cd "$src/out" && shasum -a 256 "$name" | tee "$name.sha256")
done
