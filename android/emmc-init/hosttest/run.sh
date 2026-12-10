#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Host test of the map reader of q20-emmc-init: builds hosttest/map-test.c (the unchanged source with
# main renamed) with the computer's C compiler and feeds it maps made by cases.py. Needs cc and python3;
# no phone, no NDK.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
work=${TMPDIR:-/tmp}/bb2droid-emmc-init-test.$$
trap 'rm -rf "$work"' EXIT
mkdir -p "$work"
${CC:-cc} -O1 -Wall -Wextra -Werror -o "$work/map-test" "$here/map-test.c"
python3 -I "$here/cases.py" "$work/map-test" "$work"
