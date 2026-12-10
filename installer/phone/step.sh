# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
# shellcheck shell=ksh
#
# The small steps of installation and removal that run on the phone. Sent after common.sh to a BB10 root shell:
#	sh -s <step> [arguments] < common.sh+step.sh
# The installer (installer/bb2droid) decides the order; each step checks its own preconditions, acts, verifies and
# answers in record lines (common.sh). Placing the boot chooser's files and the app is not here: that is
# bb10/boot-chooser/device-install.sh, removal of them bb10/boot-chooser/device-remove.sh, the autostart hook
# bb10/autostart-hook/device-hook.sh and the card card.sh.
#
# Installation
#	lock [break]              take the lock folder (one installer at a time); `break` removes a leftover one first
#	unlock                    give it back
#	prepare <release> <flavour>
#	                          add-on and state folders 0700 root, manifest with state=installing, and the off file
#	                          state/disable so that nothing starts Android from a half-placed installation
#	stage / unstage           make the upload folder stage/ (0700 root, emptied) / delete it
#	trust-stage card.sh|emmc.sh
#	                          make the uploaded card writer (or eMMC file writer) executable and register it as trusted
#	pre-files <name>=<sha256> ...     manifest records (done=0) of the files device-install.sh is about to place
#	check-files <name>=<sha256> ...   read-only: file name=<name> state=ok|missing|differs for each; the result line
#	                          has state=ok only when, besides, the manifest records every file as done and the
#	                          marker key exists (that is: the tools step has nothing left to do)
#	done-files <name>=<sha256> ...    the same check; on success the records become done=1
#	marker-key                create the secret key of the card markers when there is none (the value never leaves)
#	firmware                  SHA-256 and size of the two stock programs (the installer compares them)
#	sticky-check / sticky     is /var/rootdata sticky / set the bit, recording the mode it had
#	app-check <sha256:size>   is the app of that package installed (current|other|absent), or installed but not
#	                          yet in the manifest (unrecorded)
#	app-record                copy what device-install.sh recorded about the app into the manifest
#	disarm                    armed=0 (after new tools or a new bundle were placed on an installed phone)
#	card-state                the manifest's card record
#	card-begin <mbr> <system> <vendor> [update] / card-done <mbr> <system> <vendor> <cert>
#	                          the manifest's card record: state=writing (the whole card is being written; nothing
#	                          on it is kept), state=updating (the partition table and the BB10 partition are kept,
#	                          also by a run that continues; system and vendor are being replaced, and the start of
#	                          the user data is zeroed only by a run that was asked to), state=written
#	fw-state                  read-only: the manifest's firmware record (fw-manifest state=writing|written|none ...)
#	fw-begin <header> <area> / fw-done <header> <area>
#	                          the manifest's firmware record: state=writing (the card's firmware area is being given
#	                          the image of hash <area>, made on the phone by firmware.sh for the header <header>),
#	                          state=written (card.sh read it back). On the internal storage the area is the file
#	                          firmware.img, written by emmc.sh area
#	emmc-state                read-only: the manifest's eMMC record (emmc-manifest state=writing|written|none ...)
#	emmc-begin <system> <vendor> <userdata bytes> / emmc-done <system> <vendor> <userdata bytes> <map>
#	                          (fork, internal storage) the manifest's eMMC record: state=writing (the image files in
#	                          /var/bb2droid/emmc are being made or written; emmc-begin also records whether
#	                          /var/bb2droid existed before), state=written (system and vendor read back, the map of hash
#	                          <map> verified); <map> may be `none` until the map step
#	storage sd|emmc           the chooser's setting storage= (state/settings): where Android's images are
#	storage-state             read-only: storage result=ok storage=sd|emmc (no line, or no settings file, is sd)
#	phone-lock                read-only: phone-lock state=unlocked|locked|unknown. The stock app installer answers no
#	                          install job while the phone is locked (seen on a phone), so the app step asks first
#	finish                    turn the chooser back on if the installer turned it off, state=installed; then start
#	                          the chooser's app service, which otherwise starts only at the next start of BB10
#	chooser-check             read-only, after finish: what the chooser's own `status` says about its app service
#	                          (running | stopped | off = the chooser is turned off) and its run folder (ok | bad)
# Removal
#	manifest-check            is the manifest one this installer wrote (every line, every path)
#	un-begin                  state=removing; cancel a running flow and turn the chooser off
#	un-sticky                 clear the sticky bit only if the manifest says the installer set it
#	fw-drop                   take the firmware record out of the manifest (after the area was cleared, or when the
#	                          card is not there to clear)
#	emmc-drop                 take the eMMC record out of the manifest (after emmc.sh remove deleted the files)
#	un-dirs                   delete the folders outside the add-on that the manifest says did not exist before
#	un-final                  delete /var/addons/bb2droid (the manifest goes last, with it)
#	un-empty                  remove an add-on folder that holds nothing (an interrupted run left it); never one
#	                          that holds a file
#	leftovers                 read-only: leftover name=<what> present=0|1

path_of() {
	case $1 in
	sha256-file | boot-chooser.sh | handoff-loader | pmem-object | tzwdt-state | physmem-read) print -r - "$DATA/$1" ;;
	start.sh) print -r - "$A/init/start.sh" ;;
	boot.bundle) print -r - "$S/boot.bundle" ;;
	emmc-map) print -r - "$DATA/emmc-map" ;;
	emmc.map) print -r - "$S/emmc.map" ;;
	*) return 1 ;;
	esac
}
mode_of() { case $1 in boot.bundle | emmc.map) print 600 ;; *) print 755 ;; esac; }
ADDON_FILES=" $DATA/sha256-file $DATA/boot-chooser.sh $DATA/handoff-loader $DATA/pmem-object $DATA/tzwdt-state $DATA/physmem-read $A/init/start.sh $S/boot.bundle $DATA/sums $DATA/trusted $DATA/trusted.full $S/settings $S/marker.key $DATA/emmc-map $S/emmc.map "
# The image files of the internal storage live outside the add-on, in this folder (installer/phone/emmc.sh).
EMMC_DIR=/var/bb2droid
# Folders outside the add-on: `prepare` records the first two at every installation, `emmc-begin` the third.
PREP_DIRS=" $RD/bb2droid $RD/bb2droid-install "
OUTSIDE_DIRS=" $RD/bb2droid $RD/bb2droid-install $EMMC_DIR "

# every line of the manifest must be one the installer writes, and every path one it may own
manifest_ok() {
	root_dir_ok "$A" || return 1
	case $(perm_of "$MAN") in "-rw------- 0 "*) ;; *) return 1 ;; esac
	# (no awk functions: only what the oldest awk has)
	awk -v files="$ADDON_FILES" -v dirs="$OUTSIDE_DIRS" -v rd="$RD" -v hpre="/apps/sys.smartcardnfcdriver." -v hsuf="/native/lib/libslog2.so.1" -v apre="org.bb2droid.bootchooser.testDev_" '
		BEGIN { ok = 1 }
		NR == 1 { if ($0 != "manifest=1") ok = 0; next }
		index($0, " ") == 0 {
			i = index($0, "="); k = substr($0, 1, i - 1); v = substr($0, i + 1)
			if (k == "release") { if (v == "" || v ~ /[^A-Za-z0-9._-]/) ok = 0 }
			else if (k == "flavour") { if (v != "standard" && v != "dev") ok = 0 }
			else if (k == "state") { if (v != "installing" && v != "installed" && v != "removing") ok = 0 }
			else if (k == "cert") { if (length(v) != 64 || v ~ /[^0-9a-f]/) ok = 0 }
			else ok = 0
			next
		}
		{
			for (k in f) delete f[k]
			for (n = 3; n <= NF; n++) { j = index($n, "="); if (j < 2) ok = 0; else f[substr($n, 1, j - 1)] = substr($n, j + 1) }
			h = f["sha256"]; hashok = (h == "-" || (length(h) == 64 && h !~ /[^0-9a-f]/))
		}
		$1 == "file" {
			if (NF != 5 || index(files, " " $2 " ") == 0 || !hashok || (f["mode"] != "755" && f["mode"] != "600") || (f["done"] != "0" && f["done"] != "1")) ok = 0
			next }
		$1 == "dir" { if (NF != 3 || index(dirs, " " $2 " ") == 0 || (f["created"] != "0" && f["created"] != "1")) ok = 0; next }
		$1 == "sticky" {
			if (NF != 4 || $2 != rd || length(f["before"]) != 10 || f["before"] !~ /^d[rwxsStT-]*$/ || (f["set"] != "0" && f["set"] != "1")) ok = 0
			next }
		$1 == "disable" { if (NF != 3 || $2 != "-" || (f["placed"] != "0" && f["placed"] != "1")) ok = 0; next }
		$1 == "hook" {
			s = f["state"]; l = f["libdir"]
			if (NF != 5 || !hashok || (s != "placing" && s != "placed" && s != "external" && s != "none" && s != "removed") || (l != "created" && l != "existing" && l != "na")) ok = 0
			if ($2 != "-") {
				mid = substr($2, length(hpre) + 1, length($2) - length(hpre) - length(hsuf))
				if (index($2, hpre) != 1 || substr($2, length($2) - length(hsuf) + 1) != hsuf || mid == "" || mid ~ /[^A-Za-z0-9_.-]/) ok = 0	# the folder name has dots on a phone
			}
			next }
		$1 == "app" {
			b = f["bar"]; z = substr(b, 66)
			if (NF != 4 || index($2, apre) != 1 || $2 ~ /[^A-Za-z0-9._]/ || f["pkgid"] == "" || f["pkgid"] ~ /[^A-Za-z0-9_]/ || index(b, ":") != 65 || substr(b, 1, 64) ~ /[^0-9a-f]/ || z == "" || z ~ /[^0-9]/) ok = 0
			next }
		$1 == "card" {
			s = f["state"]
			if (NF != 6 || $2 != "-" || (s != "writing" && s != "updating" && s != "written")) ok = 0
			for (n = 4; n <= 6; n++) { v = substr($n, index($n, "=") + 1); if (length(v) != 64 || v ~ /[^0-9a-f]/) ok = 0 }
			if (f["mbr"] == "" || f["system"] == "" || f["vendor"] == "") ok = 0
			next }
		$1 == "firmware" {
			s = f["state"]
			if (NF != 5 || $2 != "-" || (s != "writing" && s != "written")) ok = 0
			for (n = 4; n <= 5; n++) { v = substr($n, index($n, "=") + 1); if (length(v) != 64 || v ~ /[^0-9a-f]/) ok = 0 }
			if (f["header"] == "" || f["area"] == "") ok = 0
			next }
		$1 == "emmc" {
			s = f["state"]; m = f["map"]; u = f["userdata"]
			if (NF != 7 || $2 != "-" || (s != "writing" && s != "written")) ok = 0
			for (n = 4; n <= 5; n++) { v = substr($n, index($n, "=") + 1); if (length(v) != 64 || v ~ /[^0-9a-f]/) ok = 0 }
			if (f["system"] == "" || f["vendor"] == "" || u == "" || u ~ /[^0-9]/ || length(u) > 12) ok = 0
			if (m != "none" && (length(m) != 64 || m ~ /[^0-9a-f]/)) ok = 0
			next }
		{ ok = 0 }
		END { exit ok ? 0 : 1 }' "$MAN"
}
need_manifest() { [ -f "$MAN" ] || fail no-manifest; manifest_ok || fail bad-manifest; }

main() {
STEP=${1:-}
[ $# -gt 0 ] && shift
need_root
case $STEP in
lock)
	if [ ! -d "$A" ]; then mkdir "$A" || fail mkdir; chown 0:0 "$A"; chmod 700 "$A"; fi
	root_dir_ok "$A" || fail perms
	[ "${1:-}" = break ] && rm_empty_dir "$LOCK" 2> /dev/null
	mkdir "$LOCK" 2> /dev/null || fail locked
	rec "lock result=ok"
	;;
unlock)
	rm_empty_dir "$LOCK" 2> /dev/null || fail unlock
	rec "unlock result=ok"
	;;
prepare)
	case ${1:-} in "" | *[!A-Za-z0-9._-]*) fail usage ;; esac
	case ${2:-} in standard | dev) ;; *) fail usage ;; esac
	for st_d in "$A" "$S"; do
		if [ ! -d "$st_d" ]; then mkdir "$st_d" || fail mkdir; fi
		chown 0:0 "$st_d"; chmod 700 "$st_d"
		root_dir_ok "$st_d" || fail perms
	done
	if [ -f "$MAN" ]; then
		manifest_ok || fail bad-manifest
	else
		print -r - "manifest=1" > "$MAN" || fail manifest
		chmod 600 "$MAN"
	fi
	man_head release "$1"; man_head flavour "$2"; man_head state installing
	# Nothing may start Android from a half-placed installation: the off file comes before any other file. Who made it
	# is recorded, so that a chooser the user had turned off stays off.
	st_r=$(man_rec disable)
	if [ -z "$st_r" ]; then
		if [ -f "$S/disable" ]; then man_put disable - placed=0; else man_put disable - placed=1; fi
	fi
	if [ ! -f "$S/disable" ]; then
		if [ -f "$DATA/boot-chooser.sh" ] && [ -f "$DATA/trusted" ]; then
			sh "$DATA/boot-chooser.sh" disable > /dev/null 2>&1
		fi
		: > "$S/disable"
	fi
	for st_d in $PREP_DIRS; do
		[ -n "$(man_rec dir "$st_d")" ] && continue
		if [ -e "$st_d" ]; then man_put dir "$st_d" created=0; else man_put dir "$st_d" created=1; fi
	done
	# The boot chooser keeps the loader's step log and the watchdog state in $RD/bb2droid and does not create the folder
	# itself (seen on a phone: without it the Android path stops at the export).
	if [ ! -e "$RD/bb2droid" ]; then mkdir "$RD/bb2droid" || fail mkdir; fi
	chown 0:0 "$RD/bb2droid"; chmod 755 "$RD/bb2droid"
	sync
	rec "prepare result=ok"
	;;
stage)
	root_dir_ok "$A" || fail perms
	rm -rf "$STG"
	mkdir "$STG" || fail mkdir
	chown 0:0 "$STG"; chmod 700 "$STG"
	root_dir_ok "$STG" || fail perms
	rec "stage result=ok"
	;;
unstage)
	rm -rf "$STG"
	rec "unstage result=ok"
	;;
trust-stage)
	case ${1:-} in card.sh | emmc.sh) ;; *) fail name ;; esac
	root_dir_ok "$STG" || fail perms
	[ -f "$STG/$1" ] || fail missing
	chown 0:0 "$STG/$1"; chmod 700 "$STG/$1"
	$PT "!$STG/$1" > /dev/null 2>&1
	$PT -t "$STG/$1" > /dev/null 2>&1 || fail untrusted
	rec "trust-stage result=ok"
	;;
pre-files)
	need_manifest
	for st_a in "$@"; do
		st_p=$(path_of "${st_a%%=*}") || fail name
		is_hex64 "${st_a#*=}" || fail usage
		man_put file "$st_p" "sha256=${st_a#*=}" "mode=$(mode_of "${st_a%%=*}")" done=0
	done
	for st_p in "$DATA/sums" "$DATA/trusted" "$DATA/trusted.full" "$S/settings" "$S/marker.key"; do
		[ -n "$(man_rec file "$st_p")" ] || man_put file "$st_p" sha256=- mode=600 done=0
	done
	rec "pre-files result=ok"
	;;
check-files | done-files)
	st_t=1; tool_ok || st_t=0
	st_bad=0
	for st_a in "$@"; do
		st_n=${st_a%%=*}
		st_p=$(path_of "$st_n") || fail name
		if [ ! -f "$st_p" ] || [ $st_t = 0 ]; then st_s=missing
		elif [ "$(sha_of "$st_p")" = "${st_a#*=}" ]; then st_s=ok
		else st_s=differs; fi
		[ $st_s = ok ] || st_bad=1
		rec "file name=$st_n state=$st_s"
	done
	if [ "$STEP" = done-files ]; then
		[ $st_bad = 0 ] || fail files
		need_manifest
		for st_a in "$@"; do
			man_put file "$(path_of "${st_a%%=*}")" "sha256=${st_a#*=}" "mode=$(mode_of "${st_a%%=*}")" done=1
		done
		for st_p in "$DATA/sums" "$DATA/trusted" "$DATA/trusted.full" "$S/settings"; do
			[ -f "$st_p" ] || fail files
			man_put file "$st_p" sha256=- mode=600 done=1
		done
	fi
	if [ "$STEP" = check-files ]; then
		st_s=ok
		[ $st_bad = 0 ] && [ -f "$S/marker.key" ] || st_s=missing
		for st_a in "$@"; do
			st_r=$(man_rec file "$(path_of "${st_a%%=*}")")
			[ "$(man_field "$st_r" done)" = 1 ] && [ "$(man_field "$st_r" sha256)" = "${st_a#*=}" ] || st_s=missing
		done
		for st_p in "$DATA/sums" "$DATA/trusted" "$DATA/trusted.full" "$S/settings" "$S/marker.key"; do
			[ "$(man_field "$(man_rec file "$st_p")" done)" = 1 ] || st_s=missing
		done
		rec "check-files result=ok state=$st_s"
	else
		rec "$STEP result=ok"
	fi
	;;
marker-key)
	need_manifest
	tool_ok || fail no-tool
	if [ -f "$S/marker.key" ]; then
		rec "marker-key result=ok action=kept"
	else
		# 32 bytes from the system's random source, hashed: 64 hexadecimal digits. Made here and never sent anywhere.
		st_k=$("$SUMT" -n 32 /dev/urandom 2> /dev/null < /dev/null | awk '$1 == "SHA256FILE" && index($2, "sha256=") == 1 { print substr($2, 8) }')
		is_hex64 "$st_k" || fail random
		rm -f "$S/marker.key.new"
		print -r - "$st_k" > "$S/marker.key.new" && chmod 600 "$S/marker.key.new" && mv -f "$S/marker.key.new" "$S/marker.key" || fail write
		st_k=
		rec "marker-key result=ok action=created"
	fi
	man_put file "$S/marker.key" sha256=- mode=600 done=1
	;;
firmware)
	tool_ok || fail no-tool
	for st_n in bide-msm8x60 trustzone-msm8x60; do
		st_h=$(sha_of "/proc/boot/$st_n"); st_z=$(size_of "/proc/boot/$st_n")
		is_hex64 "$st_h" && is_uint "$st_z" || fail unreadable
		rec "firmware name=$st_n sha256=$st_h size=$st_z"
	done
	rec "firmware result=ok"
	;;
sticky-check)
	case $(perm_of "$RD") in d????????[tT]" "*) rec "sticky result=ok state=set" ;; d*) rec "sticky result=ok state=unset" ;; *) fail no-rootdata ;; esac
	;;
sticky)
	need_manifest
	st_m=$(perm_of "$RD"); st_m=${st_m%% *}
	case $st_m in
	d????????[tT])
		[ -n "$(man_rec sticky)" ] || man_put sticky "$RD" "before=$st_m" set=0
		rec "sticky result=ok action=none"
		;;
	d?????????)
		# Without the bit anyone could rename the run folder away before root writes into it; the boot chooser refuses
		# to export the watchdog state while that is possible.
		[ -n "$(man_rec sticky)" ] || man_put sticky "$RD" "before=$st_m" set=1
		chmod +t "$RD" || fail chmod
		case $(perm_of "$RD") in d????????[tT]" "*) ;; *) fail chmod ;; esac
		rec "sticky result=ok action=set"
		;;
	*) fail no-rootdata ;;
	esac
	;;
app-check)
	st_s=absent
	if [ -f "$S/app" ]; then
		st_d=$(kv "$S/app" dname)
		case $st_d in "" | *[!A-Za-z0-9._]*) st_d=none ;; esac
		if [ -d "/apps/$st_d" ]; then
			if [ "$(kv "$S/app" bar)" != "${1:-}" ]; then st_s=other
			elif [ "$(man_field "$(man_rec app "$st_d")" bar)" = "${1:-}" ]; then st_s=current
			else st_s=unrecorded; fi
		fi
	fi
	rec "app result=ok state=$st_s"
	;;
app-record)
	need_manifest
	st_d=$(kv "$S/app" dname); st_k=$(kv "$S/app" pkgid); st_b=$(kv "$S/app" bar)
	case $st_d$st_k in "" | *[!A-Za-z0-9._]*) fail record ;; esac
	[ -d "/apps/$st_d" ] || fail missing
	man_drop app
	man_put app "$st_d" "pkgid=$st_k" "bar=$st_b"
	manifest_ok || fail record
	rec "app result=ok state=current"
	;;
disarm)
	if [ -f "$S/settings" ] && [ -f "$DATA/boot-chooser.sh" ]; then
		sh "$DATA/boot-chooser.sh" set armed 0 > /dev/null 2>&1
		[ "$(kv "$S/settings" armed)" = 0 ] || fail armed
	fi
	rec "disarm result=ok"
	;;
card-state)
	st_r=$(man_rec card)
	if [ -n "$st_r" ] && manifest_ok; then
		st_c=$(man_headget cert); is_hex64 "$st_c" || st_c=none
		rec "card-manifest state=$(man_field "$st_r" state) mbr=$(man_field "$st_r" mbr) system=$(man_field "$st_r" system) vendor=$(man_field "$st_r" vendor) cert=$st_c"
	else
		rec "card-manifest state=none"
	fi
	;;
card-begin | card-done)
	need_manifest
	is_hex64 "${1:-}" && is_hex64 "${2:-}" && is_hex64 "${3:-}" || fail usage
	if [ "$STEP" = card-begin ]; then
		case ${4:-} in "") st_s=writing ;; update) st_s=updating ;; *) fail usage ;; esac
		man_put card - "state=$st_s" "mbr=$1" "system=$2" "vendor=$3"
	else
		is_hex64 "${4:-}" || fail usage
		man_put card - state=written "mbr=$1" "system=$2" "vendor=$3"
		man_head cert "$4"
	fi
	sync
	rec "$STEP result=ok"
	;;
fw-state)
	st_r=
	[ -f "$MAN" ] && manifest_ok && st_r=$(man_rec firmware)
	if [ -n "$st_r" ]; then
		rec "fw-manifest state=$(man_field "$st_r" state) header=$(man_field "$st_r" header) area=$(man_field "$st_r" area)"
	else
		rec "fw-manifest state=none"
	fi
	;;
fw-begin | fw-done)
	need_manifest
	is_hex64 "${1:-}" && is_hex64 "${2:-}" || fail usage
	if [ "$STEP" = fw-begin ]; then st_s=writing; else st_s=written; fi
	man_put firmware - "state=$st_s" "header=$1" "area=$2"
	sync
	rec "$STEP result=ok"
	;;
fw-drop)
	need_manifest
	man_drop firmware
	sync
	rec "fw-drop result=ok"
	;;
emmc-state)
	st_r=
	[ -f "$MAN" ] && manifest_ok && st_r=$(man_rec emmc)
	if [ -n "$st_r" ]; then
		rec "emmc-manifest state=$(man_field "$st_r" state) system=$(man_field "$st_r" system) vendor=$(man_field "$st_r" vendor) userdata=$(man_field "$st_r" userdata) map=$(man_field "$st_r" map)"
	else
		rec "emmc-manifest state=none"
	fi
	;;
emmc-begin | emmc-done)
	need_manifest
	is_hex64 "${1:-}" && is_hex64 "${2:-}" && is_uint "${3:-}" && [ ${#3} -le 12 ] || fail usage
	if [ "$STEP" = emmc-begin ]; then
		st_s=writing; st_m=none
		# whether the folder of the image files was there before: removal deletes it only when the installer made it
		if [ -z "$(man_rec dir "$EMMC_DIR")" ]; then
			if [ -e "$EMMC_DIR" ]; then man_put dir "$EMMC_DIR" created=0; else man_put dir "$EMMC_DIR" created=1; fi
		fi
	else
		st_s=written; st_m=${4:-}
		[ "$st_m" = none ] || is_hex64 "$st_m" || fail usage
	fi
	man_put emmc - "state=$st_s" "system=$1" "vendor=$2" "userdata=$3" "map=$st_m"
	sync
	rec "$STEP result=ok"
	;;
emmc-drop)
	need_manifest
	man_drop emmc
	sync
	rec "emmc-drop result=ok"
	;;
storage-state)
	STEP=storage
	st_v=$(kv "$S/settings" storage)
	[ "$st_v" = emmc ] || st_v=sd
	rec "storage result=ok storage=$st_v"
	;;
storage)
	case ${1:-} in sd | emmc) ;; *) fail usage ;; esac
	[ -f "$S/settings" ] || fail missing
	# the line storage= is replaced, or added; every other line stays as it is
	awk -v v="$1" 'index($0, "storage=") == 1 { if (!d) print "storage=" v; d = 1; next } { print } END { if (!d) print "storage=" v }' "$S/settings" > "$S/settings.new" || fail write
	chmod 600 "$S/settings.new" && mv -f "$S/settings.new" "$S/settings" || fail write
	[ "$(kv "$S/settings" storage)" = "$1" ] || fail write
	sync
	rec "storage result=ok storage=$1"
	;;
phone-lock)
	# isDeviceLocked of the navigator's state object (seen on a phone: notLocked, passwordLocked). Nothing else of the
	# object is read or printed. On the phone the line carries a PPS qualifier: "[n]isDeviceLocked::passwordLocked".
	# awk cannot read a PPS object itself on the phone ("Message too long"); cat can, as the boot chooser does.
	st_v=$(cat /pps/services/navigator/state 2> /dev/null | awk '{ sub(/^\[[^]]*\]/, ""); i = index($0, ":"); if (i == 0 || substr($0, 1, i - 1) != "isDeviceLocked") next; r = substr($0, i + 1); j = index(r, ":"); print substr(r, j + 1); exit }')
	case $st_v in notLocked) st_s=unlocked ;; "") st_s=unknown ;; *) st_s=locked ;; esac
	rec "phone-lock result=ok state=$st_s"
	;;
finish)
	need_manifest
	st_r=$(man_rec disable)
	if [ "$(man_field "$st_r" placed)" = 1 ] && [ -f "$S/disable" ]; then
		sh "$DATA/boot-chooser.sh" enable > /dev/null 2>&1
		[ -f "$S/disable" ] && fail enable
	fi
	man_drop disable
	man_head state installed
	rm -rf "$STG"
	sync
	# The app talks to the chooser's resident loop (`serve`). start.sh starts it at every start of BB10, but during
	# the installation the off file was there, so in this boot it is not running (seen on a phone: the app had nobody
	# to talk to until BB10 was restarted). It is started here the way start.sh does it: detached, immune to the hangup
	# at the end of this connection, its output in the chooser's log. `serve` itself does nothing when one is already
	# running (its pid file) or when the chooser is turned off. chooser-check reports whether it came up.
	if [ ! -f "$S/disable" ] && [ -f "$DATA/boot-chooser.sh" ]; then
		trap "" HUP
		( sh "$DATA/boot-chooser.sh" serve >> "$S/boot.log" 2>&1 < /dev/null & )
	fi
	rec "finish result=ok"
	;;
chooser-check)
	STEP=chooser
	[ -f "$DATA/boot-chooser.sh" ] || fail missing
	st_v=stopped; st_d=bad; st_n=0
	while :; do
		# two words: is the line "serve: pid <n>" there, is the line "run folder (tzwdt state): OK" there
		set -- $(sh "$DATA/boot-chooser.sh" status 2> /dev/null < /dev/null | awk 'index($0, " serve: pid ") { s = 1 } index($0, " run folder (tzwdt state): OK") { r = 1 } END { print s + 0, r + 0 }')
		[ "${2:-0}" = 1 ] && st_d=ok
		if [ "${1:-0}" = 1 ]; then st_v=running; break; fi
		if [ -f "$S/disable" ]; then st_v=off; break; fi
		# the service was started a moment ago and writes its pid file first thing: give it a few seconds
		st_n=$((st_n + 1))
		[ $st_n -ge 8 ] && break
		/usr/bin/sleep 1
	done
	rec "chooser result=ok serve=$st_v rundir=$st_d"
	;;
manifest-check)
	need_manifest
	rec "manifest result=ok state=$(man_headget state)"
	;;
un-begin)
	need_manifest
	man_head state removing
	if [ -d "$S" ]; then : > "$S/cancel"; : > "$S/disable"; fi
	[ -f "$DATA/boot-chooser.sh" ] && [ -f "$DATA/trusted" ] && sh "$DATA/boot-chooser.sh" disable > /dev/null 2>&1
	sync
	rec "un-begin result=ok"
	;;
un-sticky)
	need_manifest
	st_r=$(man_rec sticky)
	if [ "$(man_field "$st_r" set)" = 1 ]; then
		chmod -t "$RD" || fail chmod
		case $(perm_of "$RD") in d????????[tT]" "*) fail chmod ;; esac
		man_drop sticky
		rec "sticky result=ok action=cleared"
	else
		rec "sticky result=ok action=none"
	fi
	;;
un-dirs)
	need_manifest
	for st_d in $OUTSIDE_DIRS; do
		st_r=$(man_rec dir "$st_d")
		if [ "$(man_field "$st_r" created)" = 1 ]; then
			rm -rf "$st_d"
			[ -e "$st_d" ] && fail rm
		fi
	done
	rec "un-dirs result=ok"
	;;
un-final)
	need_manifest
	[ "$(man_headget state)" = removing ] || fail state
	rm -rf "$A"
	[ -e "$A" ] && fail rm
	sync
	rec "un-final result=ok"
	;;
un-empty)
	[ -f "$MAN" ] && fail state
	if [ -d "$A" ]; then
		rm_empty_dir "$LOCK" 2> /dev/null
		rm_empty_dir "$A" 2> /dev/null
		[ -e "$A" ] && fail rm
	fi
	rec "un-empty result=ok"
	;;
leftovers)
	lo() { if [ -e "$2" ]; then rec "leftover name=$1 present=1"; else rec "leftover name=$1 present=0"; fi; }
	lo addon "$A"
	lo channel /pps/services/bb2droid
	lo rundir "$RD/bb2droid"
	lo appdir "$RD/bb2droid-install"
	lo emmc "$EMMC_DIR"
	st_n=0
	for st_d in /apps/org.bb2droid.bootchooser.*; do [ -e "$st_d" ] && st_n=1; done
	rec "leftover name=app present=$st_n"
	st_n=0
	# the hook, or the start count it keeps (bb10/autostart-hook/README.md)
	for st_d in /apps/sys.smartcardnfcdriver.*/native/lib/libslog2.so.1 "$RD/bb2droid-autostart-hook.count"; do [ -e "$st_d" ] && st_n=1; done
	rec "leftover name=hook present=$st_n"
	case $(perm_of "$RD") in d????????[tT]" "*) rec "leftover name=sticky present=1" ;; *) rec "leftover name=sticky present=0" ;; esac
	rec "leftovers result=ok"
	;;
*)
	fail usage
	;;
esac
exit 0
}

main "$@" < /dev/null
