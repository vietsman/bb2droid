# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
# shellcheck shell=sh
#
# Shared part of the phone-side measurement scripts. run.sh sends the settings, this file and one
# measurement script as a single script through tools/host-run/serial-cmd.sh, which runs it in the
# Android root shell (mksh and toybox; awk is not assumed).
#
# Output contract: every result line is "PERF <record> key=value ...". A value has no spaces and
# no "=" (sp below). run.sh keeps these lines and nothing else of what the phone prints.
# What is never printed: serial numbers, addresses, network or account names, the build user or
# host, the kernel's own version line, raw log lines. Process and package names are printed for
# the platform's own packages, native daemons and kernel threads only; any other app is "other"
# unless PERF_NAMES=all (see pkgname).
#
# PERF_ROOT (empty on the phone) is put in front of every /proc, /sys and /data path, so that the
# host test can run these scripts against a fake tree.

R=${PERF_ROOT:-}
PERF_NAMES=${PERF_NAMES:-stock}
# Scratch files and the battery sampler's output live here (removed by "battery.sh" with
# PERF_BATT_MODE=clean, never needed after a measurement).
PERF_DIR=$R/data/local/tmp/bb2droid-perf
PERF_TMP=$PERF_DIR/tmp
mkdir -p "$PERF_TMP" 2>/dev/null

emit() { echo "PERF $*"; }

# sleep, through PERF_SLEEP when set (the host test's stand-in; some host shells have a sleep
# built in).
nap() { ${PERF_SLEEP:-sleep} "$1"; }

# A value for key=value: characters outside a small set become "_", at most 80 of them.
sp() { printf '%s' "$1" | tr -c 'A-Za-z0-9._,:/+%-' '_' | cut -c1-80; }

# Uptime in seconds (CLOCK_BOOTTIME, two decimals). The kernel never suspends on this phone, so it
# matches the dmesg and "logcat -v monotonic" time bases.
up() { read -r u_now u_rest < "$R/proc/uptime"; echo "$u_now"; }

# Integer part of a decimal number.
int() { echo "${1%%.*}"; }

# First line of a file, empty when it cannot be read.
rd() { [ -r "$1" ] && head -n 1 "$1" 2>/dev/null; }

# Whether a process or package name is printed by name (status 0) or as "other" (1). Kept: the
# platform's own packages, and names without a dot (native daemons and kernel threads). The kernel
# keeps only the last 15 characters of a process name, so "droid.launcher3"
# (com.android.launcher3) must match as well.
named() {
	case $1 in
	android | android.* | com.android.* | org.lineageos.* | com.google.android.* | org.bb2droid.* | \
	*android* | *droid.* | *lineageos* | *.launcher3 | droid.launcher3) return 0 ;;
	*.*) [ "$PERF_NAMES" = all ]; return ;;
	esac
	return 0
}

# Name of a process or package, or "other" (see named).
pkgname() {
	if [ -z "$1" ]; then printf 'unknown'
	elif named "$1"; then sp "$1"
	else printf 'other'
	fi
}

# A component name (package/activity), or "other" when its package is not printed by name.
compname() {
	cn=$(pkgname "${1%%/*}")
	if [ "$cn" = other ]; then printf 'other'; else sp "$1"; fi
}

# Settings that change what the numbers mean. Printed once at the start of every measurement, so
# that two result folders can be compared knowing what differed.
perf_env() {
	emit env key=kind value="$(sp "$1")"
	emit env key=uptime_s value="$(up)"
	for p in ro.build.version.release ro.build.type ro.build.date.utc ro.vendor.q20.flavour \
		vendor.q20.gfx vendor.q20.data_state debug.q20.fb.fps ro.sf.lcd_density qemu.sf.lcd_density \
		ro.config.low_ram ro.config.avoid_gfx_accel dalvik.vm.heapgrowthlimit dalvik.vm.heapsize \
		dalvik.vm.dex2oat-threads dalvik.vm.boot-dex2oat-threads dalvik.vm.dex2oat-filter \
		pm.dexopt.install pm.dexopt.bg-dexopt pm.dexopt.boot-after-ota pm.dexopt.first-boot \
		ro.lmk.use_minfree_levels sys.lmk.minfree_levels ro.sys.fw.bg_apps_limit sys.boot_completed; do
		v=$(getprop "$p" 2>/dev/null)
		[ -n "$v" ] && emit env key="$p" value="$(sp "$v")"
	done
	# Only switches that matter for performance are taken from the command line; the line also
	# carries values that identify a phone.
	if [ -r "$R/proc/cmdline" ]; then
		for w in $(cat "$R/proc/cmdline"); do
			case $w in
			hlt | nohlt | nosmp) emit env key=cmdline."$w" value=1 ;;
			q20_smp=* | q20_gpu_mhz=* | q20_gpu_scale=* | q20_gpu_iommu=* | q20_display_iommu=* | q20_camera_iommu=* | q20_usb_host=* | q20_mmfab=* | q20_sd_dma=* | q20_wdt_max=* | q20_suspend=* | \
			q20_gpu=* | kgsl.perprocess=* | board_q20_display.flip=* | androidboot.q20.gfx=* | \
			androidboot.q20.fps=* | androidboot.q20.anim=* | androidboot.q20.data=* | \
			androidboot.q20.bootanim=* | androidboot.q20.suspend=* | androidboot.q20.zvnice=* | \
			androidboot.q20.fb_ms=* | androidboot.q20.stayon=*)
				emit env key=cmdline."${w%%=*}" value="$(sp "${w#*=}")" ;;
			esac
		done
	fi
	for s in window_animation_scale transition_animation_scale animator_duration_scale; do
		v=$(cmd settings get global "$s" 2>/dev/null </dev/null)
		emit env key=setting."$s" value="$(sp "${v:-unset}")"
	done
	q=$R/sys/block/mmcblk0
	v=$(rd "$q/queue/scheduler"); v=${v#*\[}; v=${v%%\]*}
	emit env key=io.scheduler value="$(sp "${v:-unknown}")"
	emit env key=io.read_ahead_kb value="$(sp "$(rd "$q/bdi/read_ahead_kb")")"
	emit env key=io.nr_requests value="$(sp "$(rd "$q/queue/nr_requests")")"
	if [ -r "$R/proc/mounts" ]; then
		while read -r m_dev m_dir m_fs m_opt m_rest; do
			[ "$m_dir" = /data ] && emit env key=mount.data value="$(sp "$m_fs,$m_opt")"
		done < "$R/proc/mounts"
	fi
	for k in swappiness page-cluster dirty_background_bytes dirty_bytes dirty_expire_centisecs \
		min_free_kbytes extra_free_kbytes vfs_cache_pressure; do
		v=$(rd "$R/proc/sys/vm/$k")
		[ -n "$v" ] && emit env key=vm."$k" value="$(sp "$v")"
	done
	z=$R/sys/block/zram0
	emit env key=zram.disksize value="$(sp "$(rd "$z/disksize")")"
	v=$(rd "$z/comp_algorithm"); case $v in *"["*) v=${v#*\[}; v=${v%%\]*} ;; esac
	emit env key=zram.algorithm value="$(sp "${v:-unknown}")"
	emit env key=lmk.minfree value="$(sp "$(rd "$R/sys/module/lowmemorykiller/parameters/minfree")")"
	n=0
	for d in "$R"/sys/devices/system/cpu/cpu[0-9]*; do
		[ -d "$d" ] || continue
		c=${d##*/cpu}
		on=$(rd "$d/online"); [ -n "$on" ] || on=1
		[ "$on" = 1 ] && n=$((n + 1))
		g=$(rd "$d/cpufreq/scaling_governor")
		emit env key=cpu"$c".governor value="$(sp "${g:-none}")"
	done
	emit env key=cpu.online value="$n"
	ws=$(cat "$R/sys/power/wake_lock" 2>/dev/null)
	case " $ws " in *" q20_android_no_suspend "*) v=1 ;; *) v=0 ;; esac
	emit env key=power.no_suspend_lock value="$v"
	b=$(batt_dir)
	if [ -n "$b" ]; then
		emit env key=battery.capacity value="$(sp "$(rd "$b/capacity")")"
		emit env key=battery.status value="$(sp "$(rd "$b/status")")"
	fi
	emit env key=usb.online value="$(sp "$(usb_online)")"
	v=$(dumpsys power 2>/dev/null </dev/null | grep -m 1 'mWakefulness=')
	emit env key=power.wakefulness value="$(sp "${v#*=}")"
}

# Battery power supply folder (the kernel names it "battery").
batt_dir() {
	for d in "$R/sys/class/power_supply/battery" "$R"/sys/class/power_supply/*; do
		[ -d "$d" ] || continue
		case $d in */battery) echo "$d"; return 0 ;; esac
		[ "$(rd "$d/type")" = Battery ] && { echo "$d"; return 0; }
	done
	return 1
}

# 1 when a USB or AC supply is online, 0 when none is, empty when no supply reports it.
usb_online() {
	uo=
	for d in "$R"/sys/class/power_supply/*; do
		[ -r "$d/online" ] || continue
		case $(rd "$d/type") in Battery) continue ;; esac
		v=$(rd "$d/online")
		[ "$v" = 1 ] && { echo 1; return 0; }
		uo=0
	done
	echo "$uo"
}

# CPU time and state: /proc/stat lines, cpufreq (when a driver is registered), time in each
# frequency, cpuidle states, load average.
cpu_snap() {
	cs_t=$(up)
	grep '^cpu' "$R/proc/stat" | while read -r cs_n cs_u cs_ni cs_s cs_i cs_w cs_q cs_sq cs_rest; do
		emit cpustat phase="$1" t="$cs_t" cpu="$cs_n" user="$cs_u" nice="$cs_ni" system="$cs_s" \
			idle="$cs_i" iowait="$cs_w" irq="$cs_q" softirq="$cs_sq"
	done
	for d in "$R"/sys/devices/system/cpu/cpu[0-9]*; do
		[ -d "$d" ] || continue
		c=${d##*/cpu}
		on=$(rd "$d/online"); [ -n "$on" ] || on=1
		f=$d/cpufreq
		if [ -d "$f" ]; then
			emit cpu phase="$1" cpu="$c" online="$on" governor="$(sp "$(rd "$f/scaling_governor")")" \
				cur_khz="$(sp "$(rd "$f/scaling_cur_freq")")" min_khz="$(sp "$(rd "$f/scaling_min_freq")")" \
				max_khz="$(sp "$(rd "$f/scaling_max_freq")")"
			if [ -r "$f/stats/time_in_state" ]; then
				while read -r fq tk; do
					emit freq phase="$1" cpu="$c" khz="$fq" ticks="$tk"
				done < "$f/stats/time_in_state"
			fi
		else
			emit cpu phase="$1" cpu="$c" online="$on" governor=none
		fi
		for s in "$d"/cpuidle/state[0-9]*; do
			[ -d "$s" ] || continue
			emit cpuidle phase="$1" cpu="$c" state="$(sp "$(rd "$s/name")")" usage="$(sp "$(rd "$s/usage")")" \
				time_us="$(sp "$(rd "$s/time")")"
		done
	done
	read -r l1 l5 l15 lr lrest < "$R/proc/loadavg"
	emit load phase="$1" t="$cs_t" avg1="$l1" avg5="$l5" avg15="$l15" running="$(sp "$lr")"
}

# Temperatures of the thermal zones (tsens_tz_sensor0..4 and the battery on this kernel).
thermal_snap() {
	for z in "$R"/sys/class/thermal/thermal_zone*; do
		[ -r "$z/temp" ] || continue
		emit thermal phase="$1" zone="$(sp "$(rd "$z/type")")" temp="$(sp "$(rd "$z/temp")")"
	done
}

# CPU ticks of every process, into the file $2 ("pid ticks name" per line).
procs_snap() {
	ps_file=$2
	: > "$ps_file"
	for p in "$R"/proc/[0-9]*; do
		IFS= read -r ps_line 2>/dev/null < "$p/stat" || continue
		ps_name=${ps_line#*\(}; ps_name=${ps_name%\)*}
		# The fields after "(name) ": state, ppid, ... utime is the 12th, stime the 13th.
		ps_rest=${ps_line##*\) }
		# shellcheck disable=SC2086
		set -- $ps_rest
		[ $# -ge 13 ] || continue
		echo "${p##*/} $((${12} + ${13})) $(pkgname "$ps_name")" >> "$ps_file"
	done
}

# The processes that used the most CPU between two procs_snap files: "PERF proc" records, at
# most $3 of them. Processes that started in between count from zero.
procs_top() {
	while read -r pt_pid pt_ticks pt_name; do
		eval "pt_s_$pt_pid=$pt_ticks"
	done < "$1"
	while read -r pt_pid pt_ticks pt_name; do
		eval "pt_b=\${pt_s_$pt_pid:-0}"
		pt_d=$((pt_ticks - pt_b))
		[ "$pt_d" -gt 0 ] && echo "$pt_d $pt_name"
	done < "$2" | sort -rn | head -n "$3" | while read -r pt_d pt_name; do
		emit proc name="$pt_name" ticks="$pt_d"
	done
}

# Launcher component of an app, or of the home screen for "home". Empty when not installed.
component() {
	if [ "$1" = home ]; then
		co=$(cmd package resolve-activity --brief -a android.intent.action.MAIN \
			-c android.intent.category.HOME 2>/dev/null </dev/null | tail -n 1)
		case $co in android/* | */*Resolver*) co= ;; esac
		if [ -z "$co" ]; then
			co=$(cmd shortcut get-default-launcher 2>/dev/null </dev/null | sed -n 's/.*ComponentInfo{\([^}]*\)}.*/\1/p' | head -n 1)
		fi
	else
		co=$(cmd package resolve-activity --brief -a android.intent.action.MAIN \
			-c android.intent.category.LAUNCHER "$1" 2>/dev/null </dev/null | tail -n 1)
	fi
	case $co in */*) echo "$co" ;; esac
}

# Start an activity and wait for it: sets L_STATUS, L_STATE, L_TOTAL, L_WAIT.
start_wait() {
	sw_out=$(am start -W -n "$1" 2>&1 </dev/null)
	L_STATUS=$(printf '%s\n' "$sw_out" | sed -n 's/^Status: *//p' | head -n 1)
	L_STATE=$(printf '%s\n' "$sw_out" | sed -n 's/^LaunchState: *//p' | head -n 1)
	L_TOTAL=$(printf '%s\n' "$sw_out" | sed -n 's/^TotalTime: *//p' | head -n 1)
	L_WAIT=$(printf '%s\n' "$sw_out" | sed -n 's/^WaitTime: *//p' | head -n 1)
	case $sw_out in *Error* | *error:*) L_STATUS=error ;; esac
	L_STATUS=$(sp "${L_STATUS:-none}"); L_STATE=$(sp "${L_STATE:-none}")
	L_TOTAL=$(sp "$L_TOTAL"); L_WAIT=$(sp "$L_WAIT")
}

# Screen on and the keyguard out of the way (no effect when a secure lock is set: say so).
screen_ready() {
	input keyevent KEYCODE_WAKEUP </dev/null 2>/dev/null
	wm dismiss-keyguard </dev/null >/dev/null 2>&1
	nap 1
	v=$(dumpsys window 2>/dev/null </dev/null | grep -m 1 -E 'mDreamingLockscreen=|isKeyguardShowing=')
	case $v in *=true*) emit note text=keyguard_still_showing ;; esac
}

home() { input keyevent KEYCODE_HOME </dev/null 2>/dev/null; }
