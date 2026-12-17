#!/system/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# BlackBerry Classic (Q20): boot helper script. Installed as /vendor/bin/q20-boot.sh
# The q20-* services of init.classic.rc call it as "/system/bin/sh /vendor/bin/q20-boot.sh <action>"
# (userdebug, seclabel su).
# Why a script file: init expands '$' inside service arguments as a property reference, so shell
# variables and command substitution cannot be written directly in an rc file.
#
# Actions
#   stayon      keep the screen from turning off by itself (for as long as no input device can wake
#               it): 60 seconds after boot mWakefulness became Asleep and, without an input device,
#               the phone could not be woken.
#   stayon-off  put those two settings back to the AOSP defaults (command line androidboot.q20.stayon=0).
#   suw-skip    skip the LineageOS setup wizard (and the Google one when present). A Google account
#               is then added in Settings → Accounts.
#   wdt-guard   reboot cleanly before q20_wdt_max seconds of the command line have passed. Started
#               only when /data is the card (ext4).
#   data-prep   format p4 as ext4 without BLKDISCARD when it is blank (default with data=sd; does
#               not run with androidboot.q20.mkfs=fsmgr).
#   data-check  after the mount_all of data=sd, verify /data and fall back to tmpfs when the card
#               did not mount.
#   gsf-id      (by hand) show the Google Services Framework ID as a notification on the phone's
#               screen only. The value is not printed to the shell or the log.
#   acm-guard   restore the ACM serial gadget configuration when it changes or is disabled (started
#               only with androidboot.q20.usb=acm on the command line).
#   wifi-mac    fix the Wi-Fi address to a locally administered one that differs per phone (the
#               NVRAM file carries the same placeholder address on every phone).
#   firmware-import  check BB10's Wi-Fi, Bluetooth and GPU files in the card's firmware area against
#               the vendor image's list and put those that match into /mnt/vendor/q20-firmware.

case "$1" in
stayon)
	# 7 = any of AC|USB|wireless power (BatteryManager.BATTERY_PLUGGED_*), the value
	# `svc power stayon true` writes.
	# PowerManagerService sets mStayOn only while power is connected. That verdict depends on the
	# health HAL, so the screen-off timeout is also set to the largest value
	# (getScreenOffTimeoutLocked, long arithmetic).
	cmd settings put global stay_on_while_plugged_in 7
	cmd settings put system screen_off_timeout 2147483647
	# Wake it if it is already asleep. Changing the settings alone does not.
	cmd input keyevent KEYCODE_WAKEUP
	;;
stayon-off)
	cmd settings put global stay_on_while_plugged_in 0
	cmd settings put system screen_off_timeout 60000
	;;
suw-skip)
	# Leave it alone when already done (from the second boot on, when /data is the card).
	if [ "$(cmd settings get secure user_setup_complete)" = 1 ] &&
	   [ "$(cmd settings get global device_provisioned)" = 1 ]; then
		exit 0
	fi
	cmd settings put secure user_setup_complete 1
	cmd settings put global device_provisioned 1
	# The wizard is already up as HOME. Disabling the package takes that activity down and the
	# launcher becomes HOME.
	# To undo: pm enable org.lineageos.setupwizard (and set the two settings above to 0).
	cmd package disable-user --user 0 org.lineageos.setupwizard
	# The Google setup wizard (present only with Q20_GMS_SET=full) grabs HOME as well. Disable it
	# only when it exists.
	# To undo: pm enable com.google.android.setupwizard
	if [ -n "$(cmd package path com.google.android.setupwizard 2>/dev/null)" ]; then
		cmd package disable-user --user 0 com.google.android.setupwizard
	fi
	cmd input keyevent KEYCODE_HOME
	;;
wdt-guard)
	# The kernel (board-q20.c) stops petting the AP watchdog once q20_wdt_max seconds of uptime have
	# passed, and the bite follows within 45 seconds.
	# A bite with the card's ext4 mounted is not a clean shutdown. Go down before that through
	# init's reboot path (stop services → umount).
	# Do nothing when q20_wdt_max is absent, 0 (pet for ever) or at most 600 (a deadline made short
	# on purpose for a test).
	max=$(tr ' ' '\n' < /proc/cmdline | sed -n 's/^q20_wdt_max=\([0-9][0-9]*\)$/\1/p' | tail -n 1)
	[ -n "$max" ] || exit 0
	[ "$max" -gt 600 ] || exit 0
	limit=$((max - 180))
	while :; do
		up=$(cut -d. -f1 /proc/uptime)
		[ "$up" -ge "$limit" ] && break
		sleep 20
	done
	echo "q20-wdt-guard: uptime $up s >= $limit s, clean reboot before the watchdog deadline q20_wdt_max=$max" > /dev/kmsg
	setprop sys.powerctl reboot
	;;
data-prep)
	# The commands of the formattable path of fs_mgr (fs_mgr_format.cpp), plus -E nodiscard.
	# By default mke2fs issues BLKDISCARD over the whole device (mke2fs.c). SD erase has never been
	# exercised on this board.
	# The device of /data in the fstab: mmcblk0p4 on the microSD card, dm-2 on the eMMC (fork).
	dev=$(awk '$2 == "/data" { print $1; exit }' /vendor/etc/fstab.classic)
	[ -n "$dev" ] || dev=/dev/block/mmcblk0p4
	[ -b "$dev" ] || exit 0
	# Format only when the first 4096 bytes are all zero. partition_wiped() of fs_mgr (libcutils
	# partition_utils.cpp) also counts all-0xff as blank. That case is skipped here and left to the
	# mount_all that follows.
	if [ -n "$(head -c 4096 "$dev" | od -An -v -tx1 | tr -d ' \n0')" ]; then
		exit 0
	fi
	echo "q20-data-prep: $dev is blank, mke2fs -E nodiscard" > /dev/kmsg
	/system/bin/mke2fs -t ext4 -b 4096 -E nodiscard "$dev" || {
		echo "q20-data-prep: mke2fs failed" > /dev/kmsg
		exit 1
	}
	/system/bin/e2fsdroid -e -a /data "$dev"
	echo "q20-data-prep: done rc=$?" > /dev/kmsg
	;;
data-check)
	# Runs right after mount_all in "on late-fs && property:vendor.q20.data=sd" of init.classic.rc.
	# sd when card p4 is mounted read-write on /data. Otherwise the same tmpfs as data=ram is
	# mounted (the data of that boot is lost at reboot).
	# The device of /data in the fstab: mmcblk0p4 on the microSD card, dm-2 on the eMMC (fork).
	dev=$(awk '$2 == "/data" { print $1; exit }' /vendor/etc/fstab.classic)
	[ -n "$dev" ] || dev=/dev/block/mmcblk0p4
	say() { echo "q20-data-check: $*" > /dev/kmsg; }
	# The fourth field of /proc/mounts holds the options. The line must start with rw there.
	line=$(grep " /data " /proc/mounts | tail -n 1)
	case "$line" in
	"$dev /data ext4 rw"*)
		setprop vendor.q20.data_state sd
		say "/data = $dev ext4 rw"
		exit 0
		;;
	esac
	say "/data is not the card ($dev) read-write: '${line:-not mounted}'. falling back to tmpfs; this boot's data is lost at reboot"
	mount -t tmpfs -o nosuid,nodev,noatime,mode=0771,uid=1000,gid=1000,size=640m tmpfs /data || {
		say "tmpfs mount failed"
		exit 1
	}
	restorecon /data 2>/dev/null
	if [ -n "$(getprop ro.crypto.state)" ]; then
		# init has already raised nonencrypted (for example the device is absent, so mount_all
		# skipped it and ended in success).
		setprop vendor.q20.data_state ram-fallback
	else
		# mount_all failed, so init raised neither ro.crypto.state nor nonencrypted. Satisfy the
		# condition of zygote-start; the property action of init.classic.rc then raises
		# nonencrypted (class_start main and late_start).
		setprop ro.crypto.state unsupported
		setprop vendor.q20.data_state ram-fallback-trigger
	fi
	say "fallback done: data_state=$(getprop vendor.q20.data_state) ro.crypto.state=$(getprop ro.crypto.state)"
	;;
gsf-id)
	# The GSF ID to enter on the registration page for uncertified devices
	# (https://www.google.com/android/uncertified/). It identifies the phone, so it must not end up
	# in a log or a file.
	# The value is not printed to the shell; it is shown only as a notification (tag q20-gsf) on the
	# phone's screen, where the user reads it and registers it by hand.
	# The value exists only after GSF has finished its first check-in (a few minutes after the
	# network comes up). When done, swipe the notification away on the screen (cmd notification of
	# 12L has no command to remove one: see the command list in NotificationShellCmd.java).
	# The database that holds the value is on the GSF side or on the GMS side, depending on the GMS
	# version. Both are tried.
	# Note: clearing the app data of GSF (pm clear com.google.android.gsf) produces a new ID, which
	# then has to be registered again.
	id=
	for db in /data/data/com.google.android.gsf/databases/gservices.db \
		/data/user/0/com.google.android.gms/databases/gservices.db; do
		[ -f "$db" ] || continue
		v=$(sqlite3 "$db" "select value from main where name='android_id';" 2>/dev/null | tail -n 1)
		case "$v" in
		''|*[!0-9]*) ;;
		*) id=$v; break ;;
		esac
	done
	[ -n "$id" ] || { echo "gsf-id: no ID yet (before the first check-in). Wait a few minutes after Wi-Fi connects and try again" >&2; exit 1; }
	cmd notification post -t "GSF ID (for uncertified-device registration, decimal)" q20-gsf "$id" > /dev/null 2>&1 ||
		{ echo "gsf-id: could not post the notification" >&2; exit 1; }
	echo "gsf-id: posted as a notification on the phone's screen (${#id} digits). The value is not printed here"
	;;
acm-guard)
	# Writes again the values of "on init && property:ro.boot.q20.usb=acm" in init.classic.usb.rc.
	# No known path changes this configuration (sys.usb.configfs=2 puts the AOSP gadget rules to
	# sleep). This is insurance against losing the shell to an unknown one. Every restore makes USB
	# enumerate again, so the count is capped at five.
	g=/sys/class/android_usb/android0
	n=0
	while [ "$n" -lt 5 ]; do
		sleep 10
		f=$(cat $g/functions 2>/dev/null)
		e=$(cat $g/enable 2>/dev/null)
		# Leave it alone when the read failed (empty value).
		[ -n "$f" ] && [ -n "$e" ] || continue
		[ "$f" = acm ] && [ "$e" = 1 ] && continue
		n=$((n + 1))
		echo "q20-acm-guard: gadget functions='$f' enable=$e, restoring acm ($n/5)" > /dev/kmsg
		echo 0 > $g/enable
		echo 0525 > $g/idVendor
		echo a4a7 > $g/idProduct
		echo 2 > $g/bDeviceClass
		echo 0 > $g/bDeviceSubClass
		echo 0 > $g/bDeviceProtocol
		echo tty > $g/f_acm/acm_transports
		echo acm > $g/functions
		echo 1 > $g/enable
	done
	echo "q20-acm-guard: gave up after 5 restores" > /dev/kmsg
	;;
wifi-mac)
	# The firmware takes the macaddr= of the NVRAM file as its own address (on the phone it came up
	# with the placeholder address, which means the chip's OTP holds no address).
	# Every time wlan0 is brought up, bcmdhd downloads the file named by
	# /sys/module/bcmdhd/parameters/nvram_path to the chip (dhd_linux.c: a value there is moved to
	# nv_path and cleared). So a copy with only the macaddr= line changed is kept in /data and its
	# path is written there. The placeholder address is not used anywhere. The address exists in
	# this one file only (it is not logged).
	#   /data on the card (ext4)   made once from /dev/urandom and kept.
	#   /data on tmpfs (ram)       /data is empty on every boot, so the address is derived from the
	#                              SHA-256 of the SD card's CID (same card, same address; the CID
	#                              itself is not kept).
	# The first byte gets the locally administered bit (0x02) set and the group bit (0x01) cleared.
	# Not done when: androidboot.q20.wifimac=fw; androidboot.wifimacaddr= is on the kernel command
	# line (the kernel writes that value to the chip); firmware or driver are absent. On failure
	# nvram_path is left alone: it names the checked file of firmware-import (the placeholder
	# address).
	src=/mnt/vendor/q20-firmware/nvram_net.txt
	dir=/data/vendor/wifi
	dst=$dir/q20-nvram_net.txt
	par=/sys/module/bcmdhd/parameters/nvram_path
	say() { echo "q20-wifi-mac: $*" > /dev/kmsg; }
	[ "$(getprop ro.boot.q20.wifimac)" = fw ] && { say "androidboot.q20.wifimac=fw, firmware address kept"; exit 0; }
	[ -n "$(getprop ro.boot.wifimacaddr)" ] && { say "androidboot.wifimacaddr is set, the kernel applies it"; exit 0; }
	[ -f "$src" ] || { say "no $src (no checked Wi-Fi calibration file: see firmware-import)"; exit 0; }
	[ -e "$par" ] || { say "no $par (kernel without bcmdhd)"; exit 0; }
	[ -d "$dir" ] || { say "no $dir"; exit 1; }
	[ "$(grep -c '^macaddr=' "$src")" = 1 ] || { say "$src has no single macaddr= line, left alone"; exit 1; }
	hex='[0-9a-f][0-9a-f]'
	pat="$hex:$hex:$hex:$hex:$hex:$hex"
	mac=
	how=kept
	if [ -f "$dst" ]; then
		mac=$(sed -n "s/^macaddr=\($pat\).*/\1/p" "$dst" | head -n 1)
	fi
	if [ -z "$mac" ]; then
		h=
		# With data=ram, or on a data=sd boot that fell back to tmpfs (data-check), /data does not
		# persist, so the address is derived from the card's CID.
		if { [ "$(getprop vendor.q20.data)" = ram ] || [ "$(getprop vendor.q20.data_state)" != sd ]; } &&
		   [ -r /sys/block/mmcblk0/device/cid ]; then
			h=$( (echo q20-wifi-mac-v1; cat /sys/block/mmcblk0/device/cid) | sha256sum | cut -c1-12)
			how=card
		fi
		case "$h" in
		[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) ;;
		*)
			h=$(od -An -v -N6 -tx1 /dev/urandom | tr -d ' \n')
			how=random
			;;
		esac
		[ "${#h}" = 12 ] || { say "could not make an address"; exit 1; }
		# 252 = 0xfc. Hex parsing is left to printf (shells differ in their support for 0x arithmetic).
		b0=$(printf '%d' "0x$(echo "$h" | cut -c1-2)")
		b0=$(( (b0 & 252) | 2 ))
		mac=$(printf '%02x:%s:%s:%s:%s:%s' "$b0" "$(echo "$h" | cut -c3-4)" "$(echo "$h" | cut -c5-6)" \
			"$(echo "$h" | cut -c7-8)" "$(echo "$h" | cut -c9-10)" "$(echo "$h" | cut -c11-12)")
	fi
	# The copy is made again from the checked NVRAM file on every boot (it follows a changed file
	# on the card). Only the address line differs.
	# A CR at the end of the line (the source file may have CRLF line ends) stays: only the hex
	# digits and ':' of the value are replaced.
	umask 077
	sed "s/^macaddr=[0-9A-Fa-f:]*/macaddr=$mac/" "$src" > "$dst.tmp" || { say "write failed"; rm -f "$dst.tmp"; exit 1; }
	if [ "$(grep -c "^macaddr=$mac" "$dst.tmp")" != 1 ] ||
	   [ "$(wc -l < "$dst.tmp")" != "$(wc -l < "$src")" ]; then
		say "the copy does not look right, left alone"
		rm -f "$dst.tmp"
		exit 1
	fi
	# The reader opens it with the credentials of the process that brings wlan0 up (HAL = user wifi;
	# dhd_open → firmware and NVRAM download).
	chown wifi:wifi "$dst.tmp"
	chmod 0440 "$dst.tmp"
	mv -f "$dst.tmp" "$dst" || { say "rename failed"; exit 1; }
	echo "$dst" > "$par" || { say "could not write $par"; exit 1; }
	say "nvram_path -> $dst (locally administered address, $how)"
	;;
firmware-import)
	# BB10's own Wi-Fi firmware, Wi-Fi calibration (NVRAM) file, Bluetooth patch file, and GPU microcode for chips of
	# patch level 5. No image carries them: they are BlackBerry's, Broadcom's and Qualcomm's and may not be passed on.
	# The installer copies them on the phone into the firmware area of the card, MiB 1 to 3, outside every partition
	# (installer/phone/firmware.sh describes the format). Fork, installation on the internal storage: the area is the
	# file firmware.img in BB10's /var, which q20-emmc-init maps read-only as dm-3, from its first byte; the eMMC fstab
	# (/data on dm-2) tells the two apart. Here each file named there is checked against $pins of the
	# vendor image, and only a file whose sha256 and size are a line there is put into $dst (a tmpfs that
	# init.classic.rc makes read-only after this step). A development image may carry the files itself
	# (Q20_FIRMWARE_IN_IMAGE): for a slot the card does not provide, that copy is taken after the same check. A file
	# that is absent or differs is not put there:
	#   Wi-Fi      the driver finds no firmware when wlan0 is brought up, and the Wi-Fi switch turns off again
	#   Bluetooth  libbt finds no patch file and runs the chip on its ROM firmware (hardware.c)
	#   GPU        no effect on a normal boot: the kernel has the microcode of the Classic's chip id (2.2.0.6) built
	#              in. With board_q20_gpu.chipid set to patch level 5, kgsl asks ueventd for a225p5_pm4.fw
	#              (firmware_directories in ueventd.classic.rc), gets none, and the open of /dev/kgsl-3d0 fails
	# bcmdhd's firmware_path and nvram_path are pointed into $dst whatever the result, so that the driver never
	# reads an unchecked file (the test kernel's defaults name /vendor/etc/wifi); "wifi-mac" later points
	# nvram_path at its per-phone copy of the checked file.
	# Runs once per boot and retries nothing. Result per slot: vendor.q20.firmware.<slot> = ok, absent or differs,
	# and one kernel log line.
	disk=/dev/block/mmcblk0
	skip=1
	where="on the card"
	if [ "$(awk '$2 == "/data" { print $1; exit }' /vendor/etc/fstab.classic 2>/dev/null)" = /dev/block/dm-2 ]; then
		disk=/dev/block/dm-3
		skip=0
		where="in the eMMC file (dm-3)"
	fi
	pins=/vendor/etc/q20-firmware.txt
	dst=/mnt/vendor/q20-firmware
	par=/sys/module/bcmdhd/parameters
	say() { echo "q20-firmware: $*" > /dev/kmsg; }
	[ -d "$dst" ] || { say "no $dst"; exit 1; }
	[ -f "$pins" ] || { say "no $pins"; exit 1; }
	area=$dst/.area
	part=$dst/.part
	rm -f "$area" "$part"
	umask 022
	# (The first line is compared by grep, not in a command substitution: a blank area is zero bytes.)
	if ! dd if="$disk" of="$area" bs=1048576 skip=$skip count=3 2>/dev/null ||
	   ! head -c 4096 "$area" 2>/dev/null | head -n 1 | grep -q -a -x -F "bb2droid-firmware-area 1"; then
		say "no firmware area $where"
		rm -f "$area"
	fi
	# <slot> <sha256> <size> is a line of $pins
	pinned() { grep -q -x -F "$1 $2 $3" "$pins"; }
	# the name(s) a slot's file has in $dst
	names() {
		case $1 in
		wifi-fw) echo bcmdhd_sta.bin bcmdhd_apsta.bin ;;
		wifi-cal) echo nvram_net.txt ;;
		bt-patch) echo BCM4334B0.hcd ;;
		gpu-pm4p5) echo a225p5_pm4.fw ;;
		esac
	}
	# a checked file -> all names of its slot; when one copy fails, none of them is left
	place() {
		for n in $(names "$1"); do
			cp "$2" "$dst/$n" && continue
			for n in $(names "$1"); do rm -f "$dst/$n"; done
			return 1
		done
	}
	for slot in wifi-fw wifi-cal bt-patch gpu-pm4p5; do
		state=absent
		line=
		# Offsets are multiples of 4096 inside the area, sizes at least 1 byte; no leading zeros (a shell would
		# read them as octal).
		[ -f "$area" ] &&
			line=$(head -c 4096 "$area" 2>/dev/null | grep -a -E "^$slot [1-9][0-9]{3,6} [1-9][0-9]{0,6} [0-9a-f]{64}\$" | head -n 1)
		if [ -n "$line" ]; then
			set -- $line
			state=differs
			if [ $(($2 % 4096)) = 0 ] && [ $(($2 + $3)) -le 3145728 ]; then
				tail -c +$(($2 + 1)) "$area" 2>/dev/null | head -c "$3" > "$part"
				sum=$(sha256sum "$part" | cut -d' ' -f1)
				if [ "$slot" = wifi-cal ]; then
					# The header is the record of the file BB10 chose at install time
					# (firmware.sh read it from BB10's /var/wlan link): compare the bytes with it.
					[ "$sum" = "$4" ] && place "$slot" "$part" && state=ok
				else
					pinned "$slot" "$sum" "$3" && place "$slot" "$part" && state=ok
				fi
			fi
		fi
		if [ "$state" != ok ]; then
			case $slot in
			wifi-fw) src=/vendor/etc/wifi/bcmdhd_sta.bin ;;
			wifi-cal) src=/vendor/etc/wifi/nvram_net.txt ;;
			bt-patch) src=/vendor/firmware/BCM4334B0.hcd ;;
			gpu-pm4p5) src=/vendor/firmware/a225p5_pm4.fw ;;
			esac
			if [ -f "$src" ]; then
				sum=$(sha256sum "$src" | cut -d' ' -f1)
				size=$(wc -c < "$src")
				if pinned "$slot" "$sum" $size && place "$slot" "$src"; then state=ok; else state=differs; fi
			fi
		fi
		rm -f "$part"
		setprop "vendor.q20.firmware.${slot%-*}_${slot#*-}" "$state"
		say "$slot $state"
	done
	rm -f "$area"
	for f in "$dst"/*; do [ -f "$f" ] && chmod 0444 "$f"; done
	[ -e "$par/firmware_path" ] && echo "$dst/bcmdhd_sta.bin" > "$par/firmware_path"
	[ -e "$par/nvram_path" ] && echo "$dst/nvram_net.txt" > "$par/nvram_path"
	exit 0
	;;
*)
	echo "usage: q20-boot.sh stayon|stayon-off|suw-skip|wdt-guard|data-prep|data-check|acm-guard|wifi-mac|firmware-import|gsf-id" >&2
	exit 64
	;;
esac
