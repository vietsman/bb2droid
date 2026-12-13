#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Compiles the speech codecs of third_party/ (see third_party/README.md) into object files, one
# for each source file, for build.sh (the phone) and for the host tests. Nothing of third_party/
# is run: its files are only read by the compiler.
#
#   sh codecs.sh SOURCE_FOLDER OUT_FOLDER COMPILER [COMPILER_FLAG ...]
#
# SOURCE_FOLDER holds third_party/. OUT_FOLDER receives nb-<name>.o (AMR encoder and decoder),
# wb-<name>.o (AMR-WB decoder) and vo-<name>.o (AMR-WB encoder); link all of them. The compiler
# is run inside SOURCE_FOLDER with relative paths, so that no path of the computer can reach an
# object file. Warnings of the third-party code are not shown (-w).
set -eu
[ $# -ge 3 ] || { echo "Usage: $0 SOURCE_FOLDER OUT_FOLDER COMPILER [FLAG ...]" >&2; exit 2; }
src=$(cd "$1" && pwd)
mkdir -p "$2"
out=$(cd "$2" && pwd)
shift 2
oc=third_party/opencore-amr
amr=$oc/opencore/codecs_v2/audio/gsm_amr
vo=third_party/vo-amrwbenc
cd "$src"
[ -d "$amr" ] && [ -d "$vo" ] || { echo "missing: third_party under $src" >&2; exit 1; }
jobs=$(getconf _NPROCESSORS_ONLN 2> /dev/null || echo 2)

# <prefix> <language flags and include folders ...> ; the source files on standard input
group() {
	prefix=$1
	shift
	# shellcheck disable=SC2016
	LC_ALL=C sort | PREFIX=$prefix OUT=$out xargs -P "$jobs" -I '{}' sh -c '
		f=$1; shift
		n=${f##*/}; n=${n%.*}
		exec "$@" -w -c -o "$OUT/$PREFIX-$n.o" "$f"' sh '{}' "$@"
}

find $amr/amr_nb $oc/amrnb -name '*.cpp' | group nb "$@" -x c -std=c99 \
	-I$oc/oscl -I$amr/amr_nb/dec/src -I$amr/amr_nb/common/include -I$amr/amr_nb/dec/include \
	-I$amr/common/dec/include -I$amr/amr_nb/enc/src
find $amr/amr_wb $oc/amrwb -name '*.cpp' | group wb "$@" -x c -std=c99 \
	-I$oc/oscl -I$amr/amr_wb/dec/src -I$amr/amr_wb/dec/include -I$amr/common/dec/include
find $vo -name '*.c' | group vo "$@" -std=c99 -I$vo/amrwbenc/inc -I$vo/common/include -I$vo
