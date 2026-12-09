#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Copies the BCM4334 Wi-Fi and Bluetooth files out of YOUR OWN extracted stock BB10 root file
# system into the git-ignored local/firmware/ folder.
#
#   sh tools/wifi-diagnostics/stage-wifi-firmware.sh <extracted-stock-rootfs>
#
#   <extracted-stock-rootfs>  folder that holds lib/firmware/bcm/ and lib/firmware/bluetooth/
#                             of the stock image of your phone (BB10 10.3.3.3216)
#
# Result (override the folder with OUT):
#   local/firmware/stock/    files under their stock names
#   local/firmware/android/  the same bytes under the names the Android vendor image uses
#   local/firmware/alt/      alternative firmware, if you put one there yourself (only listed)
#   local/firmware/SHA256SUMS
#
# These files are BlackBerry's and Broadcom's. This project does not ship them and gives no
# permission to pass them on: keep them on your machine, never commit or publish them.
#
# The script does not touch the phone and does not change file contents.
# The firmware and Bluetooth patch files are checked against the sha256 of the 10.3.3.3216
# image; a different file stops the script. The NVRAM calibration text
# (bcm_cfg_bcm4334_classicrow_7.ini) is board data: its checksum is compared with the one seen
# in that image, but a difference only prints a notice. Its macaddr line in the stock image is
# a placeholder shared by all phones; the real address is passed on the Linux command line
# (androidboot.wifimacaddr=) at boot and is never written into the repository.
set -eu

[ $# = 1 ] && [ -n "$1" ] || {
	echo "Usage: $0 <extracted-stock-rootfs>" >&2
	echo "  the folder must hold lib/firmware/bcm/ from your own phone's stock image" >&2
	exit 2
}
SRC=$1
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
OUT=${OUT:-$ROOT/local/firmware}

[ -d "$SRC/lib/firmware/bcm" ] || { echo "!! $SRC/lib/firmware/bcm not found: not an extracted stock root file system" >&2; exit 1; }

sha() { shasum -a 256 "$1" | awk '{print $1}'; }

# source path | expected sha256 | check: must, note, none | stock name | android path (- if none)
LIST='
lib/firmware/bcm/firmware_bcm4334.bin|88b544951be2bbea9c50177ef8cb86480235301d1015e1e63ac14ddd4360b48a|must|firmware_bcm4334.bin|vendor/etc/wifi/bcmdhd_sta.bin
lib/firmware/bcm/firmware_bcm4334.bin|88b544951be2bbea9c50177ef8cb86480235301d1015e1e63ac14ddd4360b48a|must|firmware_bcm4334.bin|vendor/etc/wifi/bcmdhd_apsta.bin
lib/firmware/bcm/bcm_cfg_bcm4334_classicna_7.ini|a427484a5bca7ec09e8ce5907b2c0094e48b9e82506afe09697276b3bf5a25df|note|bcm_cfg_bcm4334_classicna_7.ini|vendor/etc/wifi/nvram_net.txt
lib/firmware/bluetooth/BCM_BCM4334_R044_Nevada.hcd|99856a92be72df50df6bf67a675073ed1a7eb950de1f2b5ef33fd6635db5d460|must|BCM_BCM4334_R044_Nevada.hcd|vendor/firmware/BCM4334B0.hcd
lib/firmware/bcm/firmware-plt_bcm4334.bin|4c43146ff23a8e7249625a933e2e0d0f90a48a19f4514b71269e584aa16732c0|must|firmware-plt_bcm4334.bin|-
lib/firmware/bcm/bcm_cfg_bcm4334.ini|-|none|bcm_cfg_bcm4334.ini|-
lib/firmware/bcm/wlan_sar_classicrow.cfg|-|none|wlan_sar_classicrow.cfg|-
lib/firmware/bcm/lte_coex/lte_coex_classicrow.cfg|-|none|lte_coex_classicrow.cfg|-
lib/firmware/bcm/wlan_performance/wlan_performance_classicrow.cfg|-|none|wlan_performance_classicrow.cfg|-
'

mkdir -p "$OUT/stock" "$OUT/android"
rc=0
echo "$LIST" | while IFS='|' read -r rel want check stock android; do
	[ -n "$rel" ] || continue
	f="$SRC/$rel"
	[ -f "$f" ] || { echo "!! missing: $f" >&2; exit 1; }
	got=$(sha "$f")
	if [ "$check" = must ] && [ "$got" != "$want" ]; then
		echo "!! sha256 mismatch: $rel ($got); expected the file of BB10 10.3.3.3216" >&2
		exit 1
	fi
	if [ "$check" = note ] && [ "$got" != "$want" ]; then
		echo "note: $rel differs from the one in the 10.3.3.3216 image ($got); staged as it is" >&2
	fi
	cp -p "$f" "$OUT/stock/$stock"
	[ "$(sha "$OUT/stock/$stock")" = "$got" ] || { echo "!! copy of $rel does not match its source" >&2; exit 1; }
	if [ "$android" != "-" ]; then
		mkdir -p "$OUT/android/$(dirname "$android")"
		cp -p "$f" "$OUT/android/$android"
		[ "$(sha "$OUT/android/$android")" = "$got" ] || { echo "!! copy of $rel does not match its source" >&2; exit 1; }
	fi
done || rc=$?
[ "$rc" = 0 ] || exit "$rc"

# alt/ holds an alternative firmware you downloaded yourself, if any (see README.md).
( cd "$OUT" && find stock android $([ -d alt ] && echo alt) -type f | LC_ALL=C sort | while read -r f; do
	printf '%s  %s\n' "$(shasum -a 256 "$f" | awk '{print $1}')" "$f"
done > SHA256SUMS )

echo "== $OUT (local copy for your own phone; do not commit or publish)"
cat "$OUT/SHA256SUMS"
echo "== firmware version strings"
for f in "$OUT/stock/firmware_bcm4334.bin" "$OUT/stock/firmware-plt_bcm4334.bin"; do
	printf '%s: ' "$(basename "$f")"
	strings -n 20 "$f" | grep 'Version:' | tail -1
done
printf 'BCM_BCM4334_R044_Nevada.hcd: '
strings -n 10 "$OUT/stock/BCM_BCM4334_R044_Nevada.hcd" | sed -n 1p
echo "== macaddr lines in the NVRAM (value not printed): $(grep -c -i '^macaddr=' "$OUT/stock/bcm_cfg_bcm4334_classicrow_7.ini")"
