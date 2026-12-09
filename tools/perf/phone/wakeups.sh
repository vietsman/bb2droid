# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
# shellcheck shell=sh
#
# What wakes the CPUs: two snapshots PERF_WAKEUPS_S seconds apart of
#   /proc/interrupts      every line, per CPU: device interrupts and the IPIs ("Rescheduling
#                         interrupts": a CPU was asked by the other one to run a task it woke)
#   /proc/schedstat       per CPU: wake-ups done (ttwu), those on the same CPU (ttwu_local; the
#                         difference went to another CPU), schedules, switches to idle, run and wait
#                         time, time slices; per scheduling domain the wake-ups of a task elsewhere
#   /proc/timer_list      per CPU: hrtimer interrupts (nr_events), idle entries, tick stops, time
#                         with the tick stopped, retries and hangs; the armed hrtimers by callback;
#                         the clock event device of each CPU
#   /proc/stat            busy time per CPU, context switches, forks, interrupts, softirqs by kind
#   /proc/<pid>/task/<tid>/status and schedstat   voluntary and involuntary context switches and
#                         run time of every thread; threads that start or end in the window are
#                         counted as such
# The phone prints the counters as read; perf.py computes the rates and ranks them
# ("perf.py wakeups <result file>", which run.sh runs after the measurement).
# Read-only, with one exception when PERF_WAKEUPS_TRACE=1: after the window, a 2 s ftrace of
# sched/sched_wakeup (and irq/irq_handler_entry when the kernel has it) in the tracing folder of
# debugfs (/sys/kernel/debug/tracing) or tracefs (/sys/kernel/tracing). It clears the trace buffer,
# enables the two events (and tracing_on when it is off), and afterwards disables them, puts
# tracing_on back and clears the buffer, also when the script is stopped by a signal. A tracing
# folder in use (an event enabled, a tracer other than nop) is left alone. Nothing is mounted.
# Blank the screen first (power key): the script does not change it. The settings (perf_env) are
# recorded after the window, so that the commands they run do not fall into it.
# Names: processes as pkgname shows them; a thread of a process shown as "other" is "other" too,
# unless its name is a common runtime one (wk_common below).
# Settings:
#   PERF_WAKEUPS_S      window in seconds (default 10)
#   PERF_WAKEUPS_TRACE  1 = the 2 s trace above (default 0)
# Scratch files: wk.* in /data/local/tmp/bb2droid-perf/tmp, removed at the end.

PERF_WAKEUPS_S=${PERF_WAKEUPS_S:-10}
PERF_WAKEUPS_TRACE=${PERF_WAKEUPS_TRACE:-0}
WK=$PERF_TMP/wk
WK_TIMER_KEYS=' nr_events nr_retries nr_hangs max_hang_time idle_calls idle_sleeps idle_sleeptime iowait_sleeptime tick_stopped nohz_mode hres_active '
WK_TR=
WK_EV_W=
WK_EV_I=
WK_ON_WAS=
WK_CLEAR=
WK_TRACE=

# The tracing folder as it was found: the events off and tracing_on back (stop), then the buffer
# cleared (restore). Each change is undone once; calling these again does nothing.
wk_trace_stop() {
	if [ -n "$WK_EV_W" ]; then echo 0 > "$WK_TR/events/sched/sched_wakeup/enable"; WK_EV_W=; fi
	if [ -n "$WK_EV_I" ]; then echo 0 > "$WK_TR/events/irq/irq_handler_entry/enable"; WK_EV_I=; fi
	if [ -n "$WK_ON_WAS" ]; then echo "$WK_ON_WAS" > "$WK_TR/tracing_on"; WK_ON_WAS=; fi
}
wk_trace_restore() {
	wk_trace_stop
	if [ -n "$WK_CLEAR" ]; then : > "$WK_TR/trace"; WK_CLEAR=; fi
}
wk_cleanup() {
	wk_trace_restore 2>/dev/null
	set +f
	rm -f "$WK".*
}
trap wk_cleanup EXIT
trap 'wk_cleanup; exit 1' HUP INT TERM

# WK_V: $1 when it has only the characters sp keeps and at most 80 of them, else sp "$1" (a fork;
# kernel and thread names rarely need it).
wk_val() {
	case $1 in
	*[!A-Za-z0-9._,:/+%-]*) WK_V=$(sp "$1") ;;
	*) if [ ${#1} -le 80 ]; then WK_V=$1; else WK_V=$(sp "$1"); fi ;;
	esac
}

# Thread names every app process has (the runtime's and the framework's own): printed even in a
# process shown as "other". Matched after sp's replacement of spaces and "#".
wk_common() {
	case $1 in
	Binder:* | HwBinder:* | binder:* | RenderThread | hwuiTask* | HeapTaskDaemon | FinalizerDaemon | \
	FinalizerWatchd | ReferenceQueueD | Signal_Catcher | Jit_thread_pool | Profile_Saver | \
	ADB-JDWP_Connec | perfetto_hprof_ | queued-work-loo | AsyncTask__* | Thread-[0-9]* | \
	pool-[0-9]*-thread-* | GLThread_* | Chrome_* | ThreadPoolForeg | ThreadPoolServi | CrAsyncTask_* | \
	GPU_completion) return 0 ;;
	esac
	return 1
}

# Copies of the counters into $WK.<file>.$1 (start or end), the fast ones first and then every
# thread's status and schedstat lines in one grep; the uptime before and after.
wk_capture() {
	wc_t0=$(up)
	for wc_f in interrupts schedstat stat timer_list; do
		cat "$R/proc/$wc_f" > "$WK.$wc_f.$1" 2>/dev/null
	done
	grep -H -E '^(Name|voluntary_ctxt_switches|nonvoluntary_ctxt_switches):|^[0-9]+ [0-9]+ [0-9]+$' \
		"$R"/proc/[0-9]*/task/[0-9]*/status "$R"/proc/[0-9]*/task/[0-9]*/schedstat > "$WK.thr.$1" 2>/dev/null
	eval "WK_T0_$1=\$wc_t0"
	emit snap phase="$1" t0="$wc_t0" t1="$(up)"
}

# What could not be read.
wk_check() {
	for wk_f in interrupts schedstat stat timer_list; do
		if [ ! -e "$R/proc/$wk_f" ]; then
			emit note text=missing file="/proc/$wk_f"
		elif [ ! -s "$WK.$wk_f.start" ]; then
			emit note text=unreadable file="/proc/$wk_f"
		fi
	done
	if [ ! -s "$WK.thr.start" ]; then
		emit note text=missing file=/proc/PID/task/TID/status
	elif ! grep -q '/schedstat:' "$WK.thr.start"; then
		emit note text=missing file=/proc/PID/task/TID/schedstat
	fi
}

# /proc/interrupts: the CPUs of the header ("irqcpus"), then per line its label, its counts (one
# per online CPU in the header's order; the IPI lines have one per present CPU), for a numbered
# interrupt the controller, and the handler names joined with "_".
wk_irq() {
	wi_p=$1
	[ -s "$WK.interrupts.$wi_p" ] || return 0
	wi_first=1
	while IFS= read -r wi_l; do
		# shellcheck disable=SC2086
		set -- $wi_l
		[ $# -gt 0 ] || continue
		if [ "$wi_first" = 1 ]; then
			wi_first=0
			wi_c=
			for wi_w; do
				case $wi_w in CPU[0-9]*) wi_c="${wi_c:+$wi_c,}${wi_w#CPU}" ;; esac
			done
			emit irqcpus phase="$wi_p" cpus="$wi_c"
			continue
		fi
		wi_id=${1%:}
		shift
		wi_n=
		while [ $# -gt 0 ]; do
			case $1 in *[!0-9]*) break ;; esac
			wi_n="${wi_n:+$wi_n,}$1"
			shift
		done
		[ -n "$wi_n" ] || continue
		wi_chip=
		case $wi_id in
		*[!0-9]*) ;;
		*) if [ $# -gt 0 ]; then wk_val "$1"; wi_chip=$WK_V; shift; fi ;;
		esac
		wi_name=
		for wi_w; do wi_name="${wi_name:+${wi_name}_}$wi_w"; done
		wk_val "$wi_id"
		wi_id=$WK_V
		wk_val "$wi_name"
		emit irq phase="$wi_p" id="$wi_id" counts="$wi_n" ${wi_chip:+chip=$wi_chip} name="$WK_V"
	done < "$WK.interrupts.$wi_p"
}

# /proc/schedstat: its version, the counters of each CPU in the file's order ("sched"), and the
# last three counters of each scheduling domain: wake-ups of a task on another CPU of the domain,
# and wake-ups that moved a task (affine, balance).
wk_sched() {
	ws_p=$1
	[ -s "$WK.schedstat.$ws_p" ] || return 0
	ws_cpu=
	while read -r ws_k ws_rest; do
		# shellcheck disable=SC2086
		set -- $ws_rest
		case $ws_k in
		version) emit schedver phase="$ws_p" version="$1" ;;
		cpu[0-9]*)
			ws_cpu=${ws_k#cpu}
			ws_v=$1
			shift
			for ws_w; do ws_v="$ws_v,$ws_w"; done
			emit sched phase="$ws_p" cpu="$ws_cpu" values="$ws_v"
			;;
		domain[0-9]*)
			[ $# -ge 4 ] || continue
			ws_s=$1
			shift $(($# - 3))
			emit schedom phase="$ws_p" cpu="$ws_cpu" domain="${ws_k#domain}" span="$ws_s" wake_remote="$1" \
				move_affine="$2" move_balance="$3"
			;;
		esac
	done < "$WK.schedstat.$ws_p"
}

# /proc/stat: busy time per CPU as cpu.sh records it ("cpustat"), and the totals of context
# switches, forks, interrupts and softirqs (the total, then one count per kind).
wk_stat() {
	wt_p=$1
	[ -s "$WK.stat.$wt_p" ] || return 0
	eval "wt_t=\$WK_T0_$wt_p"
	wt_o=
	while read -r wt_k wt_rest; do
		# shellcheck disable=SC2086
		set -- $wt_rest
		case $wt_k in
		cpu*)
			emit cpustat phase="$wt_p" t="$wt_t" cpu="$wt_k" user="$1" nice="$2" system="$3" idle="$4" \
				iowait="$5" irq="$6" softirq="$7"
			;;
		ctxt | processes | procs_running | procs_blocked | intr) wt_o="$wt_o $wt_k=$1" ;;
		softirq)
			wt_v=$1
			shift
			for wt_w; do wt_v="$wt_v,$wt_w"; done
			wt_o="$wt_o softirq=$wt_v"
			;;
		esac
	done < "$WK.stat.$wt_p"
	# shellcheck disable=SC2086
	emit procstat phase="$wt_p" $wt_o
}

# /proc/timer_list: one "timer" record per CPU with the counters in WK_TIMER_KEYS, the armed
# hrtimers counted by CPU and callback ("hrtimer"), and from the start snapshot the clock event
# device of each CPU and the broadcast device ("clockevt"). Addresses are never printed.
wk_timer_flush() {
	if [ -n "$wm_cpu" ] && [ -n "$wm_o" ]; then
		# shellcheck disable=SC2086
		emit timer phase="$wm_p" cpu="$wm_cpu" $wm_o
	fi
	wm_o=
}
wk_timer() {
	wm_p=$1
	[ -s "$WK.timer_list.$wm_p" ] || return 0
	wm_cpu=
	wm_o=
	wm_dev=
	: > "$WK.hrt.$wm_p"
	while IFS= read -r wm_l; do
		case $wm_l in
		"cpu: "*)
			wk_timer_flush
			wm_cpu=${wm_l#cpu: }
			case $wm_cpu in "" | *[!0-9]*) wm_cpu= ;; esac
			;;
		"  ."*)
			[ -n "$wm_cpu" ] || continue
			wm_k=${wm_l#  .}
			wm_k=${wm_k%%:*}
			wm_k=${wm_k%% *}
			wm_v=${wm_l#*: }
			wm_v=${wm_v%% *}
			case $WK_TIMER_KEYS in
			*" $wm_k "*) case $wm_v in "" | *[!0-9]*) ;; *) wm_o="$wm_o $wm_k=$wm_v" ;; esac ;;
			esac
			;;
		" #"[0-9]*)
			# " #0: <address>, callback, S:01[, start site, comm/pid]"
			wm_cb=${wm_l#*, }
			wm_cb=${wm_cb%%,*}
			case $wm_cb in "" | *[!A-Za-z0-9._]*) wm_cb=unknown ;; esac
			echo "${wm_cpu:-unknown} $wm_cb" >> "$WK.hrt.$wm_p"
			;;
		"jiffies: "* | "Tick Device: "*)
			wk_timer_flush
			wm_cpu=
			;;
		"Per CPU device: "*) wm_dev=${wm_l#Per CPU device: } ;;
		"Broadcast device"*) wm_dev=broadcast ;;
		"Clock Event Device: "*)
			if [ "$wm_p" = start ]; then
				wm_d=${wm_l#Clock Event Device: }
				case $wm_d in "" | *[!A-Za-z0-9._-]*) wm_d=none ;; esac
				case $wm_dev in broadcast | [0-9] | [0-9][0-9]) emit clockevt cpu="$wm_dev" device="$wm_d" ;; esac
			fi
			wm_dev=
			;;
		esac
	done < "$WK.timer_list.$wm_p"
	wk_timer_flush
	sort "$WK.hrt.$wm_p" | uniq -c | while read -r wm_n wm_c wm_cb; do
		emit hrtimer phase="$wm_p" cpu="$wm_c" callback="$wm_cb" n="$wm_n"
	done
}

# The thread lines of snapshot $2 (start or end) into shell variables wk_<$1><kind>_<tid>, $1 being
# a or b: n name, p process id, v voluntary and i involuntary switches, r run time in ns (text:
# the phone's shell computes in 32 bits). $WK.list.$2 gets "pid tid" per thread. The names are
# reduced to sp's characters in one pass first.
wk_thr_load() {
	wl_x=$1
	: > "$WK.list.$2"
	[ -s "$WK.thr.$2" ] || return 0
	sed 's#[^A-Za-z0-9._,:/+%-]#_#g' "$WK.thr.$2" > "$WK.thr.$2.c"
	while IFS= read -r wl_l; do
		wl_r=${wl_l#*/proc/}
		wl_pid=${wl_r%%/*}
		wl_r=${wl_r#*/task/}
		wl_tid=${wl_r%%/*}
		wl_r=${wl_r#*/}
		case $wl_pid in "" | *[!0-9]*) continue ;; esac
		case $wl_tid in "" | *[!0-9]*) continue ;; esac
		wl_v=${wl_r##*:}
		wl_v=${wl_v#_}
		case $wl_r in
		status:Name:*)
			wl_v=${wl_r#status:Name:}
			wl_v=${wl_v#_}
			eval "wk_${wl_x}n_$wl_tid=\$wl_v; wk_${wl_x}p_$wl_tid=$wl_pid"
			echo "$wl_pid $wl_tid"
			continue
			;;
		status:voluntary_ctxt_switches:*) wl_k=v ;;
		status:nonvoluntary_ctxt_switches:*) wl_k=i ;;
		schedstat:*)
			wl_v=${wl_r#schedstat:}
			wl_v=${wl_v%%_*}
			wl_k=r
			;;
		*) continue ;;
		esac
		case $wl_v in "" | *[!0-9]*) continue ;; esac
		eval "wk_${wl_x}${wl_k}_$wl_tid=\$wl_v"
	done < "$WK.thr.$2.c" > "$WK.list.$2"
}

# WK_P, WK_T: process and thread name of thread $2 of process $1, from the end snapshot, else the
# start one. The process as pkgname shows it (named in lib.sh); the thread by its name, except in
# a process shown as "other" or unknown: there "other", unless it is not the main thread (whose
# name is the process name) and its name is a common runtime one.
wk_names() {
	eval "wn_p=\${wk_bn_$1:-\${wk_an_$1:-}}; wn_t=\${wk_bn_$2:-\${wk_an_$2:-}}"
	if [ -z "$wn_p" ]; then
		WK_P=unknown
	elif named "$wn_p"; then
		WK_P=$wn_p
	else
		WK_P=other
	fi
	if [ -z "$wn_t" ]; then
		WK_T=unknown
	elif [ "$PERF_NAMES" = all ] || { [ "$WK_P" != other ] && [ "$WK_P" != unknown ]; }; then
		WK_T=$wn_t
	elif [ "$1" != "$2" ] && wk_common "$wn_t"; then
		WK_T=$wn_t
	else
		WK_T=other
	fi
}

# The same for a thread id of the trace: from the snapshots when it is there, else by the command
# name the trace recorded, under pkgname's rule (process unknown). 0 is the idle task: the wake-up
# came from an interrupt on an idle CPU.
wk_tid_names() {
	if [ "$1" = 0 ]; then
		WK_P=idle
		WK_T=idle
		return 0
	fi
	eval "wn_pid=\${wk_bp_$1:-\${wk_ap_$1:-}}"
	if [ -n "$wn_pid" ]; then
		wk_names "$wn_pid" "$1"
		return 0
	fi
	eval "wn_t=\${wk_tc_$1:-}"
	WK_P=unknown
	if [ -z "$wn_t" ]; then
		WK_T=unknown
	elif named "$wn_t"; then
		WK_T=$wn_t
	else
		WK_T=other
	fi
}

# Context switches of every thread in the window: a "thread" record for each thread that switched
# (the change of its voluntary switches: it slept and was woken; of its involuntary ones: it was
# preempted; its run time in ns as read at both ends; new=1 when it started in the window and
# counts from zero), then a "threads" record: threads at both ends, started, ended, switching.
wk_threads() {
	wk_thr_load a start
	wk_thr_load b end
	wh_n=0
	wh_new=0
	wh_sw=0
	while read -r wh_pid wh_tid; do
		wh_n=$((wh_n + 1))
		eval "wh_v1=\${wk_bv_$wh_tid:-0}; wh_i1=\${wk_bi_$wh_tid:-0}; wh_r1=\${wk_br_$wh_tid:-}; wh_pa=\${wk_ap_$wh_tid:-}"
		wh_isnew=1
		if [ "$wh_pa" = "$wh_pid" ]; then
			eval "wh_v0=\${wk_av_$wh_tid:-0}; wh_i0=\${wk_ai_$wh_tid:-0}; wh_r0=\${wk_ar_$wh_tid:-}"
			wh_dv=$((wh_v1 - wh_v0))
			wh_di=$((wh_i1 - wh_i0))
			# a thread id used again by a new thread counts as new
			[ "$wh_dv" -ge 0 ] && [ "$wh_di" -ge 0 ] && wh_isnew=0
		fi
		if [ "$wh_isnew" = 1 ]; then
			wh_new=$((wh_new + 1))
			wh_dv=$wh_v1
			wh_di=$wh_i1
			wh_r0=
		fi
		[ $((wh_dv + wh_di)) -gt 0 ] || continue
		wh_sw=$((wh_sw + 1))
		wk_names "$wh_pid" "$wh_tid"
		emit thread pid="$wh_pid" tid="$wh_tid" proc="$WK_P" name="$WK_T" vol="$wh_dv" nvol="$wh_di" \
			run0="$wh_r0" run1="$wh_r1" new="$wh_isnew"
	done < "$WK.list.end"
	wh_a=0
	wh_gone=0
	while read -r wh_pid wh_tid; do
		wh_a=$((wh_a + 1))
		eval "wh_pb=\${wk_bp_$wh_tid:-}"
		[ "$wh_pb" = "$wh_pid" ] || wh_gone=$((wh_gone + 1))
	done < "$WK.list.start"
	emit threads before="$wh_a" after="$wh_n" new="$wh_new" gone="$wh_gone" switching="$wh_sw"
}

# The optional trace. Its lines are reduced at once to counts: $WK.pairs "n waker cpu wakee
# target_cpu", $WK.tirq "n cpu irq name", and $WK.tnames the command names of the thread ids
# ("tid name"); then the tracing folder is put back. WK_TRACE: the fields of the "trace" record.
wk_trace_run() {
	if [ "$PERF_WAKEUPS_TRACE" != 1 ]; then
		WK_TRACE='status=skipped reason=off'
		return 0
	fi
	for wr_d in "$R/sys/kernel/debug/tracing" "$R/sys/kernel/tracing"; do
		if [ -e "$wr_d/trace" ] && [ -e "$wr_d/events/sched/sched_wakeup/enable" ]; then
			WK_TR=$wr_d
			break
		fi
	done
	if [ -z "$WK_TR" ]; then
		WK_TRACE='status=skipped reason=no_tracing_folder'
		return 0
	fi
	case $WK_TR in */debug/tracing) wr_where=debugfs ;; *) wr_where=tracefs ;; esac
	wr_ev=$(cat "$WK_TR/set_event" 2>/dev/null)
	wr_cur=$(rd "$WK_TR/current_tracer")
	if [ -n "$wr_ev" ] || { [ -n "$wr_cur" ] && [ "$wr_cur" != nop ]; }; then
		WK_TRACE="status=skipped reason=tracing_in_use where=$wr_where"
		WK_TR=
		return 0
	fi
	wr_on=$(rd "$WK_TR/tracing_on")
	WK_CLEAR=1
	WK_EV_W=1
	if ! { : > "$WK_TR/trace" && echo 1 > "$WK_TR/events/sched/sched_wakeup/enable"; } 2>/dev/null; then
		wk_trace_restore 2>/dev/null
		WK_TRACE="status=failed reason=not_writable where=$wr_where"
		return 0
	fi
	wr_irq=0
	if [ -e "$WK_TR/events/irq/irq_handler_entry/enable" ]; then
		WK_EV_I=1
		{ echo 1 > "$WK_TR/events/irq/irq_handler_entry/enable"; } 2>/dev/null && wr_irq=1
	fi
	if [ -n "$wr_on" ] && [ "$wr_on" != 1 ]; then
		WK_ON_WAS=$wr_on
		echo 1 > "$WK_TR/tracing_on"
	fi
	nap 2
	wk_trace_stop
	wr_over=0
	for wr_s in "$WK_TR"/per_cpu/cpu[0-9]*/stats; do
		[ -r "$wr_s" ] || continue
		while read -r wr_k wr_v wr_rest; do
			[ "$wr_k" = overrun: ] || continue
			case $wr_v in "" | *[!0-9]*) ;; *) wr_over=$((wr_over + wr_v)) ;; esac
		done < "$wr_s"
	done
	# "<comm>-<pid> [cpu] flags time: sched_wakeup: comm=<comm> pid=<pid> prio=.. success=.. target_cpu=.."
	sed -n 's/^ *[^[]*-\([0-9][0-9]*\) *\[\([0-9][0-9]*\)].* sched_wakeup: .* pid=\([0-9][0-9]*\) prio=.* target_cpu=\([0-9][0-9]*\).*/\1 \2 \3 \4/p' \
		"$WK_TR/trace" | sort | uniq -c | sort -rn > "$WK.pairs"
	sed -n 's/^ *[^[]*-[0-9][0-9]* *\[\([0-9][0-9]*\)].* irq_handler_entry: irq=\([0-9][0-9]*\) name=\([^ ]*\).*/\1 \2 \3/p' \
		"$WK_TR/trace" | sort | uniq -c | sort -rn > "$WK.tirq"
	{
		sed -n 's/^ *\([^[]*[^[ ]\)-\([0-9][0-9]*\) *\[\([0-9][0-9]*\)].*/\2 \1/p' "$WK_TR/trace"
		sed -n 's/.* sched_wakeup: comm=\(.*\) pid=\([0-9][0-9]*\) prio=.*/\2 \1/p' "$WK_TR/trace"
	} | sed 's#[^A-Za-z0-9._,:/+%-]#_#g; s#^\([0-9]*\)_#\1 #' | sort -u > "$WK.tnames"
	wk_trace_restore
	WK_TRACE="status=ok where=$wr_where seconds=2 irq_event=$wr_irq overrun=$wr_over"
}

# The trace's counts as records: "wake" per waker, its CPU, wakee and target CPU (the 300 most
# frequent; the "trace" record says how many pairs there were and how many wake-ups the others
# had), "traceirq" per CPU and interrupt.
wk_trace_report() {
	wq_k=0
	wq_rest=0
	if [ -s "$WK.tnames" ]; then
		while read -r wq_p wq_c; do
			case $wq_p in "" | *[!0-9]*) continue ;; esac
			eval "wk_tc_$wq_p=\$wq_c"
		done < "$WK.tnames"
	fi
	if [ -s "$WK.pairs" ]; then
		while read -r wq_n wq_w wq_wc wq_e wq_ec; do
			wq_k=$((wq_k + 1))
			if [ "$wq_k" -gt 300 ]; then
				wq_rest=$((wq_rest + wq_n))
				continue
			fi
			wk_tid_names "$wq_w"
			wq_wt=$WK_T
			wq_wp=$WK_P
			wk_tid_names "$wq_e"
			emit wake n="$wq_n" cpu="$wq_wc" waker_tid="$wq_w" waker="$wq_wt" waker_proc="$wq_wp" \
				target_cpu="$wq_ec" wakee_tid="$wq_e" wakee="$WK_T" wakee_proc="$WK_P"
		done < "$WK.pairs"
	fi
	if [ -s "$WK.tirq" ]; then
		while read -r wq_n wq_c wq_i wq_name; do
			wk_val "$wq_name"
			emit traceirq n="$wq_n" cpu="$wq_c" irq="$wq_i" name="$WK_V"
		done < "$WK.tirq"
	fi
	case $WK_TRACE in
	status=ok*)
		# shellcheck disable=SC2086
		emit trace $WK_TRACE pairs="$wq_k" rest="$wq_rest"
		;;
	*)
		# shellcheck disable=SC2086
		emit trace $WK_TRACE
		;;
	esac
}

emit self pid="$$"
wk_capture start
nap "$PERF_WAKEUPS_S"
wk_capture end
wk_trace_run
wk_check
set -f
for wk_p in start end; do
	wk_irq "$wk_p"
	wk_sched "$wk_p"
	wk_stat "$wk_p"
	wk_timer "$wk_p"
done
wk_threads
wk_trace_report
set +f
perf_env wakeups
emit env key=wakeups.window_s value="$(sp "$PERF_WAKEUPS_S")"
emit env key=wakeups.trace value="$(sp "$PERF_WAKEUPS_TRACE")"
