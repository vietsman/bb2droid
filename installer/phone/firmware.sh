# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
# shellcheck shell=ksh
#
# BB10's own Wi-Fi, Bluetooth and GPU files, for Android. Sent after common.sh to a BB10 root shell:
#	sh -s <operation> <slot>=<sha256>:<size> ...
# The files may not be passed on (the Wi-Fi and Bluetooth files are BlackBerry's and Broadcom's; the GPU microcode has
# no licence that allows it), so they never leave the phone: this script reads
# them where BB10 keeps them, checks each against the SHA-256 and size the installer gives (installer/lib/profile.py;
# a slot may be given more than once, one per known variant) and makes the image of the card's firmware area from
# those that match, in the stage folder. The card writer (card.sh area) puts that image on the card. What comes back
# is record lines with states and hashes, never a byte of the files.
#
# Slots, and where BB10 keeps the file
#	wifi-fw    /lib/firmware/bcm/firmware_bcm4334.bin                 Wi-Fi firmware of the BCM4334
#	wifi-cal   /lib/firmware/bcm/bcm_cfg_bcm4334_<variant>.ini         Wi-Fi calibration (NVRAM) text. The stock image
#	           carries one per hardware variant; the one this phone needs is the one BB10 itself links to from
#	           /var/wlan/ (seen on a phone: BB10 keeps links there to the files its Wi-Fi driver loads). Nothing that
#	           identifies the phone is read to choose it
#	bt-patch   /lib/firmware/bluetooth/BCM_BCM4334_R044_Nevada.hcd    Bluetooth patch file of the same chip
#	gpu-pm4p5  /usr/lib/graphics/msm8960/pm4_microcode_a225_v2.fw     Adreno 225 PM4 microcode for MSM8960 chips of
#	           patch level 5; Android's kernel asks for it as a225p5_pm4.fw, and only when the GPU chip id it is given
#	           says patch level 5 (the switch board_q20_gpu.chipid; its default, 2.2.0.6, takes the microcode built
#	           into the kernel). BB10's other microcode files in that folder are not taken
# The slots are in the order of the area; a new slot goes at the end, so that the files before it keep their offsets.
#
# Operations
#	check      read-only. For each slot: fw-file name=<slot> state=ok|missing|differs|unknown
#	           then: fw-check result=ok header=<sha256> area=<sha256>|unknown
#	           header = SHA-256 of the header the area gets for the files that are ok; area = SHA-256 of what the
#	           card's firmware area holds now (unknown without a card)
#	compose    writes only in the stage folder: copies each file there, checks the copy (so what was checked is what
#	           is written), and makes stage/firmware.area. The same fw-file lines, then
#	           fw-compose result=ok header=<sha256> area=<sha256 of the image>
#	ok = the file is there and matches one of the slot's values; missing = no such file; differs = a file that matches
#	none (another BB10 build, or a changed file); unknown = BB10's choice of calibration file could not be read (no
#	link, or links to more than one).
#
# The firmware area: FA_MIB MiB from MiB FA_AT of the card (common.sh), between the partition table and the BB10
# partition, outside every partition. Android's reader (q20-boot.sh firmware-import in the device tree) relies on
# this format:
#	bytes 0 to 4095  text lines: "bb2droid-firmware-area 1", then "<slot> <offset> <size> <sha256>" per file, then
#	                 "end"; zero bytes after them
#	each file at its offset: a multiple of 4096, in the order of the lines, the first at 4096
#	zero bytes everywhere else, to the end of the area
# Android trusts none of it: it checks every file it takes against its own list of values.

FWD=/lib/firmware
GFX=/usr/lib/graphics/msm8960
SLOTS="wifi-fw wifi-cal bt-patch gpu-pm4p5"
HEAD_BYTES=4096
FW_PINS=

# the arguments: <slot>=<sha256>:<size> ...
fw_pins() {
	for fp_a in "$@"; do
		case ${fp_a%%=*} in wifi-fw | wifi-cal | bt-patch | gpu-pm4p5) ;; *) fail usage ;; esac
		fp_v=${fp_a#*=}
		is_hex64 "${fp_v%%:*}" && is_uint "${fp_v#*:}" || fail usage
		FW_PINS="$FW_PINS $fp_a "
	done
	[ -n "$FW_PINS" ] || fail usage
}
# fw_pinned <slot> <sha256>:<size>: does it match one of the slot's values
fw_pinned() { case $FW_PINS in *" $1=$2 "*) return 0 ;; esac; return 1; }

# The name of the calibration file BB10 uses: the one file in /lib/firmware/bcm/ named bcm_cfg_bcm4334_<variant>.ini
# that BB10's links in /var/wlan/ point to. Nothing when there is no such link, or links to two different files.
fw_cal_name() {
	ls -ln /var/wlan 2> /dev/null | awk -v p="$FWD/bcm/bcm_cfg_bcm4334_" -v d="$FWD/bcm/" '
		substr($0, 1, 1) == "l" && $(NF - 1) == "->" {
			t = $NF
			if (index(t, p) != 1 || substr(t, length(t) - 3) != ".ini") next
			n = substr(t, length(d) + 1)
			if (n ~ /[^A-Za-z0-9_.-]/ || index(n, "..")) next
			if (!(n in seen)) { seen[n] = 1; c++; name = n }
		}
		END { if (c == 1) print name }'
}
# where BB10 keeps the file of a slot (nothing for wifi-cal when BB10's choice is not known)
fw_source() {
	case $1 in
	wifi-fw) print -r - "$FWD/bcm/firmware_bcm4334.bin" ;;
	bt-patch) print -r - "$FWD/bluetooth/BCM_BCM4334_R044_Nevada.hcd" ;;
	gpu-pm4p5) print -r - "$GFX/pm4_microcode_a225_v2.fw" ;;
	wifi-cal) fs_n=$(fw_cal_name); [ -n "$fs_n" ] && print -r - "$FWD/bcm/$fs_n" ;;
	esac
}
# fw_check <slot> <source> <file to hash>: FS_STATE, and FS_KEY=<sha256>:<size> when it is ok
fw_check() {
	FS_KEY=
	if [ -z "$2" ]; then FS_STATE=unknown; return 0; fi
	if [ ! -f "$2" ] || [ ! -f "$3" ]; then FS_STATE=missing; return 0; fi
	fc_h=$(sha_of "$3"); fc_z=$(size_of "$3")
	if ! is_hex64 "$fc_h" || ! is_uint "$fc_z"; then FS_STATE=missing; return 0; fi
	case $1 in
	wifi-cal)
		# BB10 chose this file itself (fw_cal_name); every hardware variant has its own. Its
		# hash and size are recorded in the area header, not compared with a pin: the file only
		# has to look like calibration text.
		if [ "$fc_z" -gt 0 ] && [ "$fc_z" -le 65536 ]; then FS_STATE=ok; FS_KEY=$fc_h:$fc_z; else FS_STATE=differs; fi
		;;
	*)
		if fw_pinned "$1" "$fc_h:$fc_z"; then FS_STATE=ok; FS_KEY=$fc_h:$fc_z; else FS_STATE=differs; fi
		;;
	esac
}
# The header for the files <slot>=<sha256>:<size> ... (in slot order). Fails when they do not fit into the area.
fw_head() {
	print -r - "bb2droid-firmware-area 1"
	fh_o=$HEAD_BYTES
	for fh_a in "$@"; do
		fh_v=${fh_a#*=}; fh_z=${fh_v#*:}
		print -r - "${fh_a%%=*} $fh_o $fh_z ${fh_v%%:*}"
		fh_o=$((fh_o + (fh_z + 4095) / 4096 * 4096))
	done
	print -r - "end"
	[ $fh_o -le $((FA_MIB * 1048576)) ]
}
# SHA-256 of standard input
sha_in() { "$SUMT" - 2> /dev/null | awk '$1 == "SHA256FILE" && index($2, "sha256=") == 1 { print substr($2, 8) }'; }
# <n> zero bytes on standard output (n under 4096, or a multiple of it)
fw_zeros() {
	[ "$1" -gt 0 ] || return 0
	if [ $(($1 % 4096)) = 0 ]; then dd if=/dev/zero bs=4096 count=$(($1 / 4096)) 2> /dev/null
	else dd if=/dev/zero bs="$1" count=1 2> /dev/null; fi
}

main() {
fw_op=${1:-}
[ $# -gt 0 ] && shift
STEP=fw-$fw_op
case $fw_op in check | compose) ;; *) STEP=fw-check; fail usage ;; esac
need_root
tool_ok || fail no-tool
fw_pins "$@"
if [ "$fw_op" = compose ]; then
	root_dir_ok "$STG" || fail perms
	rm -f "$FA_IMG" "$STG/fw.head"
fi
fw_in=
for fw_s in $SLOTS; do
	fw_f=$(fw_source "$fw_s")
	fw_c=$fw_f
	if [ "$fw_op" = compose ]; then
		# the copy is what is checked and what goes on the card
		fw_c=$STG/fw.$fw_s
		rm -f "$fw_c"
		[ -n "$fw_f" ] && [ -f "$fw_f" ] && cp "$fw_f" "$fw_c" 2> /dev/null
	fi
	fw_check "$fw_s" "$fw_f" "$fw_c"
	rec "fw-file name=$fw_s state=$FS_STATE"
	if [ "$FS_STATE" = ok ]; then fw_in="$fw_in $fw_s=$FS_KEY"; elif [ "$fw_op" = compose ]; then rm -f "$fw_c"; fi
done
# shellcheck disable=SC2086
fw_h=$(fw_head $fw_in | sha_in)
is_hex64 "$fw_h" || fail unreadable
if [ "$fw_op" = check ]; then
	fw_a=
	[ -e "$CARD" ] && fw_a=$("$SUMT" -m "$FA_AT" "$FA_MIB" "$CARD" 2> /dev/null | awk '$1 == "SHA256FILE" && index($2, "sha256=") == 1 { print substr($2, 8) }')
	is_hex64 "$fw_a" || fw_a=unknown
	rec "fw-check result=ok header=$fw_h area=$fw_a"
	exit 0
fi
# shellcheck disable=SC2086
fw_head $fw_in > "$STG/fw.head" || fail usage
fw_z=$(size_of "$STG/fw.head")
is_uint "$fw_z" && [ "$fw_z" -lt $HEAD_BYTES ] || fail usage
{
	cat "$STG/fw.head"
	fw_zeros $((HEAD_BYTES - fw_z))
	for fw_a in $fw_in; do
		fw_v=${fw_a#*=}; fw_z=${fw_v#*:}
		cat "$STG/fw.${fw_a%%=*}"
		fw_zeros $(((fw_z + 4095) / 4096 * 4096 - fw_z))
	done
} > "$FA_IMG" || fail write
fw_z=$(size_of "$FA_IMG")
is_uint "$fw_z" && [ "$fw_z" -le $((FA_MIB * 1048576)) ] || fail write
fw_zeros $((FA_MIB * 1048576 - fw_z)) >> "$FA_IMG" || fail write
[ "$(size_of "$FA_IMG")" = $((FA_MIB * 1048576)) ] || fail write
chmod 600 "$FA_IMG"
fw_a=$(sha_of "$FA_IMG")
is_hex64 "$fw_a" || fail unreadable
rm -f "$STG"/fw.*
rec "fw-compose result=ok header=$fw_h area=$fw_a"
exit 0
}

main "$@" < /dev/null
