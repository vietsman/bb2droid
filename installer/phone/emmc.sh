# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
# shellcheck shell=ksh
#
# The eMMC file writer (fork; docs/emmc-install.md): the only script of the installer that writes Android's image
# files for the installation on the internal storage. It runs on the phone, under BB10. The installer uploads
# common.sh followed by this file as /var/addons/bb2droid/stage/emmc.sh (a 0700 root folder), registers it as trusted
# and calls it once per operation:
#	sh /var/addons/bb2droid/stage/emmc.sh <operation> ...
#
# It writes only into four regular files of BB10's own data partition, whose names are constants:
#	/var/bb2droid/emmc/system.img vendor.img userdata.img firmware.img
# Every write first checks that the target is a regular file (never a device node, never a link), and goes through the
# file system, so BB10 keeps its own view of its partition. The eMMC itself is reached only by emmc-map (the tool the
# tools step placed as /var/addons/bb2droid/data/emmc-map), which only reads it.
#
#	state                     read-only: emmc-file name=<name> state=absent|present|other bytes=<size> for each file
#	                          (other = there, but not a regular file), then emmc result=ok free_kb=<free KiB of /var>
#	create <name> <bytes>     the folders /var/bb2droid and /var/bb2droid/emmc (0700 root) and the file, made by
#	                          emmc-map prepare: in-place mode, grown to <bytes> without writing data. A file that is
#	                          there with that size is kept (action=kept); one of another size is refused (why=size)
#	hash <name> <id> <mib> <count> [<id> <mib> <count> ...]
#	                          read-only: emmc-range id=<id> sha256=<hash> of <count> MiB from MiB <mib> of the file
#	put <name> <mib> <count> <sha256>
#	                          standard input -> the file at MiB <mib>, without truncating it; then the range is read
#	                          back: emmc-put result=ok only when it has <sha256>
#	zero <name> <mib> <count> zero bytes -> the file the same way (the start of userdata, so that Android formats it)
#	area <sha256>             stage/firmware.area (made on the phone by firmware.sh compose, never sent from the
#	                          computer) -> firmware.img, read back: emmc-area result=ok only when both have <sha256>
#	map                       emmc-map verify of system, vendor and firmware (every extent read back through the
#	                          partition and through the whole user area, and compared with the file) and of userdata
#	                          with --sample (the start and the end of each extent: its contents are Android's), then
#	                          emmc-map map of the four files. The map is written to stage/emmc.map and goes back as
#	                          records: emmc-device offset= size=, emmc-mfile name= bytes= inplace=, emmc-extent name=
#	                          first= sector= sectors=, and emmc-map result=ok crc32= sha256=<of the map> extents=
#	quickmap                  the same without the read-back, and without the stage folder (its two files go to /tmp,
#	                          deleted at once; on BB10 /tmp is /dev/shmem, which holds files but no folders): the
#	                          installer compares it with the recorded map
#	remove                    delete the four files and the two folders (the uninstaller)
#
# Sizes in bytes reach past what the phone's shell can count (32 bits): they are compared as text and handed to
# emmc-map, never computed with here. Offsets and lengths of writes are in MiB.

MIB=1048576
EM=/var/bb2droid
ED=$EM/emmc
EMAP=$DATA/emmc-map
# user0's first sector on the eMMC (docs/research/emmc.md); emmc-map verify proves it by reading every extent through
# the whole user area as well
EOFFSET=2883584
EFILES="system vendor userdata firmware"
# emmc-map's output and the extracted map: in the stage folder, or for quickmap two files in /tmp
EOUT=$STG/emmc-map.out
EMAPF=$STG/emmc.map

em_path() { case $1 in system | vendor | userdata | firmware) print -r - "$ED/$1.img" ;; *) return 1 ;; esac; }
# the first character of ls -ln: - for a regular file
em_kind() { ls -ln "$1" 2> /dev/null | awk 'NR == 1 { print substr($1, 1, 1) }'; }
em_tool() { [ -x "$EMAP" ] && $PT -t "$EMAP" > /dev/null 2>&1 < /dev/null; }
em_dir() {
	[ -d "$1" ] || mkdir "$1" || return 1
	chown 0:0 "$1"; chmod 700 "$1"
	root_dir_ok "$1"
}
# sha256 of <count> MiB from MiB <mib> of a file. sha256-file opens without the large-file flag, which QNX wants for a
# file past 2 GiB, so the userdata file is read through dd from its start (offset 0 only).
em_range() {
	if [ "$1" = userdata ]; then
		[ "$2" = 0 ] || return 1
		dd if="$ED/userdata.img" bs=$MIB count="$3" 2> /dev/null < /dev/null | "$SUMT" - 2> /dev/null | awk '$1 == "SHA256FILE" && index($2, "sha256=") == 1 { print substr($2, 8) }'
	else
		"$SUMT" -m "$2" "$3" "$ED/$1.img" 2> /dev/null < /dev/null | awk '$1 == "SHA256FILE" && index($2, "sha256=") == 1 { print substr($2, 8) }'
	fi
}
# run emmc-map with the partition's offset; its output goes to $EMAP_OUT, its verdict line is checked
em_run() {
	"$EMAP" --offset $EOFFSET "$@" > "$EOUT" 2>&1 < /dev/null
	em_rc=$?
	[ $em_rc = 0 ] && awk 'END { exit ($1 == "EMMCMAP" && $2 == "RESULT" && $3 == "rc=0") ? 0 : 1 }' "$EOUT"
}
# the map lines between MAP BEGIN and MAP END of emmc-map's output -> $EMAPF, and the records
em_map_records() {
	awk 'p && $0 == "MAP END" { exit } p { print } $0 == "MAP BEGIN" { p = 1 }' "$EOUT" > "$EMAPF" || return 1
	chmod 600 "$EMAPF"
	# Each line is checked here for the one form it may have; anything else stops the map from being used. (The
	# partition node is compared in two pieces: the host tests' fake phone moves every /dev/emmc path written in a
	# script under its own folder, and this one is text in the map, not a file.)
	awk -v node="/dev/""emmc/user0" '
		BEGIN { ok = 1; n = 0 }
		NR == 1 { if ($0 != "BB2DROID-EMMC-MAP 1") ok = 0; next }
		$1 == "device" && NF == 6 && $2 == node && $3 == "offset" && $5 == "size" && $4 ~ /^[0-9]+$/ && $6 ~ /^[0-9]+$/ {
			print "B2D emmc-device offset=" $4 " size=" $6; next }
		$1 == "file" && NF == 6 && $4 ~ /^[0-9]+$/ && $3 == "bytes" && $5 == "inplace" && ($6 == "0" || $6 == "1") {
			f = $2; sub(/\.img$/, "", f)
			if ($2 != f ".img" || (f != "system" && f != "vendor" && f != "userdata" && f != "firmware")) { ok = 0; next }
			print "B2D emmc-mfile name=" f " bytes=" $4 " inplace=" $6; next }
		$1 == "extent" && NF == 5 && $3 ~ /^[0-9]+$/ && $4 ~ /^[0-9]+$/ && $5 ~ /^[0-9]+$/ {
			f = $2; sub(/\.img$/, "", f)
			if ($2 != f ".img" || (f != "system" && f != "vendor" && f != "userdata" && f != "firmware")) { ok = 0; next }
			n++; print "B2D emmc-extent name=" f " first=" $3 " sector=" $4 " sectors=" $5; next }
		$1 == "crc32" && NF == 2 && length($2) == 8 && $2 !~ /[^0-9a-f]/ { crc = $2; next }
		{ ok = 0 }
		END { if (!ok || crc == "") exit 1; print "B2D emmc-map-crc crc32=" crc " extents=" n }' "$EMAPF"
}

main() {
STEP=emmc
em_op=${1:-}
[ $# -gt 0 ] && shift
need_root
case $em_op in
state)
	for em_n in $EFILES; do
		em_p=$(em_path "$em_n")
		case $(em_kind "$em_p") in
		"") rec "emmc-file name=$em_n state=absent bytes=0" ;;
		-) rec "emmc-file name=$em_n state=present bytes=$(size_of "$em_p")" ;;
		*) rec "emmc-file name=$em_n state=other bytes=0" ;;
		esac
	done
	em_k=$(df -k /var 2> /dev/null | awk 'NF >= 4 { v = $4 } END { print v }')
	is_uint "$em_k" && [ ${#em_k} -le 9 ] || em_k=unknown
	rec "emmc result=ok free_kb=$em_k"
	;;
create)
	STEP=emmc-create
	[ $# = 2 ] && is_uint "$2" && [ ${#2} -le 12 ] || fail usage
	em_p=$(em_path "$1") || fail name
	em_tool || fail no-tool
	em_dir "$EM" || fail perms
	em_dir "$ED" || fail perms
	case $(em_kind "$em_p") in
	-)
		[ "$(size_of "$em_p")" = "$2" ] || fail size
		rec "emmc-create result=ok name=$1 action=kept"
		;;
	"")
		em_run prepare "$em_p" "$2" || fail prepare
		[ "$(em_kind "$em_p")" = - ] && [ "$(size_of "$em_p")" = "$2" ] || fail size
		chown 0:0 "$em_p"; chmod 600 "$em_p"
		rec "emmc-create result=ok name=$1 action=created"
		;;
	*) fail not-file ;;
	esac
	;;
hash)
	tool_ok || fail no-tool
	em_p=$(em_path "${1:-}") || fail name
	em_n=$1; shift
	[ "$(em_kind "$em_p")" = - ] || fail not-file
	while [ $# -ge 3 ]; do
		is_uint "$1" && is_uint "$2" && is_uint "$3" || fail usage
		em_h=$(em_range "$em_n" "$2" "$3")
		is_hex64 "$em_h" || fail read
		rec "emmc-range id=$1 sha256=$em_h"
		shift 3
	done
	rec "emmc result=ok"
	;;
put | zero)
	STEP=emmc-put
	case $em_op:$# in put:4 | zero:3) ;; *) fail usage ;; esac
	em_p=$(em_path "$1") || fail name
	is_uint "$2" && is_uint "$3" && [ ${#2} -le 7 ] && [ "$3" -ge 1 ] && [ "$3" -le 1024 ] || fail usage
	[ $em_op = zero ] || is_hex64 "$4" || fail usage
	tool_ok || fail no-tool
	[ "$(em_kind "$em_p")" = - ] || fail not-file
	# the range must lie inside the file as prepare made it: nothing here makes a file longer (awk computes the file's
	# MiB, the shell could not hold its size in bytes)
	em_m=$(size_of "$em_p" | awk '$1 ~ /^[0-9]+$/ { printf "%d", $1 / 1048576 }')
	is_uint "$em_m" || fail size
	[ $(($2 + $3)) -le "$em_m" ] || fail beyond-file
	if [ $em_op = put ]; then
		# Different input and output block sizes make dd collect the short reads of the pipe into whole 1 MiB blocks;
		# seek counts in output blocks; notrunc keeps the rest of the file.
		dd of="$em_p" ibs=65536 obs=$MIB seek="$2" conv=notrunc > /dev/null 2>&1 || fail write
		[ "$(em_range "$1" "$2" "$3")" = "$4" ] || fail readback
	else
		dd if=/dev/zero of="$em_p" bs=$MIB seek="$2" count="$3" conv=notrunc > /dev/null 2>&1 < /dev/null || fail write
		em_z=$(dd if=/dev/zero bs=$MIB count="$3" 2> /dev/null < /dev/null | "$SUMT" - 2> /dev/null | awk '$1 == "SHA256FILE" && index($2, "sha256=") == 1 { print substr($2, 8) }')
		[ "$(em_range "$1" "$2" "$3")" = "$em_z" ] || fail readback
	fi
	sync
	rec "emmc-put result=ok seek=$2 mib=$3"
	;;
area)
	STEP=emmc-area
	[ $# = 1 ] && is_hex64 "$1" || fail usage
	tool_ok || fail no-tool
	[ "$(size_of "$FA_IMG")" = $((FA_MIB * MIB)) ] || fail missing
	[ "$(sha_of "$FA_IMG")" = "$1" ] || fail staged-differs
	[ "$(em_kind "$ED/firmware.img")" = - ] && [ "$(size_of "$ED/firmware.img")" = $((FA_MIB * MIB)) ] || fail not-file
	dd if="$FA_IMG" of="$ED/firmware.img" bs=$MIB count=$FA_MIB conv=notrunc > /dev/null 2>&1 || fail write
	sync
	[ "$(em_range firmware 0 $FA_MIB)" = "$1" ] || fail readback
	rec "emmc-area result=ok"
	;;
map | quickmap)
	STEP=emmc-map
	em_tool || fail no-tool
	tool_ok || fail no-tool
	for em_n in $EFILES; do [ "$(em_kind "$(em_path $em_n)")" = - ] || fail missing; done
	if [ $em_op = map ]; then
		root_dir_ok "$STG" || fail perms
		em_run verify "$ED/system.img" "$ED/vendor.img" "$ED/firmware.img" || fail map
		em_run --sample $MIB verify "$ED/userdata.img" || fail map
	else
		EOUT=/tmp/bb2droid-emmc-map.$$.out
		EMAPF=/tmp/bb2droid-emmc-map.$$.map
		rm -f "$EOUT" "$EMAPF"
	fi
	em_q=ok
	em_run map "$ED/system.img" "$ED/vendor.img" "$ED/userdata.img" "$ED/firmware.img" && em_map_records || em_q=map
	em_h=$(sha_of "$EMAPF")
	[ $em_op = quickmap ] && rm -f "$EOUT" "$EMAPF"
	[ $em_q = ok ] || fail map
	rec "emmc-map result=ok sha256=$em_h"
	;;
remove)
	STEP=emmc-remove
	for em_n in $EFILES; do
		em_p=$(em_path "$em_n")
		case $(em_kind "$em_p") in "") ;; -) rm -f "$em_p" || fail rm ;; *) fail not-file ;; esac
	done
	rm_empty_dir "$ED" || fail rm
	rm_empty_dir "$EM" || fail rm
	sync
	rec "emmc-remove result=ok"
	;;
*)
	fail usage
	;;
esac
exit 0
}

# `put` reads the data from standard input; everything else must not touch it (the script itself may arrive there)
if [ "${1:-}" = put ]; then main "$@"; else main "$@" < /dev/null; fi
