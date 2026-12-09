#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Copy the last frame of the camera test node (/proc/q20_cam_frame on the phone) to the host
# over the serial shell, in base64 pieces, and check it with md5.
#
# usage: pull-frame.sh <out.raw> [piece size in KiB, default 192]
#
# Then: tools/camera-probe/raw2png.py out.raw out.png --sensor front (or rear, rear-full)
# The frame's size, sensor and Bayer order are in `cat /proc/q20_cam_cap` (line "frame:").
# Needs the serial watcher of tools/host-run (see its README). Reads only; writes nothing on the phone.
set -eu
HR=$(cd "$(dirname "$0")/../host-run" && pwd)
OUT=${1:?usage: pull-frame.sh <out.raw> [KiB]}
KB=${2:-192}
# serial-cmd.sh frames the answer with ==Q<id> marker lines; keep them out of the numbers and the data.
size=$(sh "$HR/serial-cmd.sh" -c 'wc -c < /proc/q20_cam_frame' 60 | grep -v '^==Q' | tr -dc '0-9')
want=$(sh "$HR/serial-cmd.sh" -c 'md5sum /proc/q20_cam_frame' 120 | sed -n 's/^\([0-9a-f]\{32\}\).*/\1/p' | head -1)
[ -n "$size" ] && [ "$size" -gt 0 ] || { echo "pull-frame: no frame on the phone (grab one first)" >&2; exit 1; }
n=$(( (size + KB * 1024 - 1) / (KB * 1024) ))
echo "pull-frame: $size bytes in $n pieces of $KB KiB, md5 $want"
tmp=$OUT.part
: > "$tmp"
i=0
while [ "$i" -lt "$n" ]; do
	BB2DROID_SERIAL_RAW=1 sh "$HR/serial-cmd.sh" \
		-c "dd if=/proc/q20_cam_frame bs=1024 skip=$((i * KB)) count=$KB 2>/dev/null | base64" 300 |
		tr -d '\r' | grep -v '^==Q' | grep -E '^[A-Za-z0-9+/=]+$' | base64 -d >> "$tmp"
	i=$((i + 1))
	printf '\rpull-frame: %d/%d' "$i" "$n"
done
echo
got=$( (md5sum "$tmp" 2>/dev/null || md5 -r "$tmp") | cut -c1-32)
if [ "$(wc -c < "$tmp" | tr -dc 0-9)" != "$size" ] || [ "$got" != "$want" ]; then
	echo "pull-frame: size or md5 differs (got $(wc -c < "$tmp") bytes, md5 $got): kept as $tmp" >&2
	exit 1
fi
mv "$tmp" "$OUT"
echo "pull-frame: $OUT ($size bytes, md5 $got)"
