<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Performance measurements

Developer tool, unsupported. Scripts that measure, on a running phone, what a user notices:
boot time, app launch, scrolling, memory pressure, CPU use and battery drain; and a
computer-side tool that turns the results into small CSV files and compares two sets of
results. The purpose is to change one setting at a time and see what it did.

The phone-side scripts run in the Android root shell of the development configuration through
`tools/host-run/serial-cmd.sh`. No adb is needed.

## What you need

- A phone booted with the development boot parameters (`devices/classic/boot/development.json`:
  `androidboot.q20.usb=acm`, a dev-flavour image), so that the USB root shell exists. That
  shell is an open root shell for anyone with the cable; see `tools/host-run/README.md`.
- The serial watcher running on the computer (`tools/host-run/watch.sh`).
- Python 3 on the computer (standard library only).

## Measurements

    tools/perf/run.sh <label> <measurement> [PERF_<NAME>=<value> ...]

`<label>` names a result folder, `tools/perf/out/<label>/` (git-ignored; `BB2DROID_PERF_OUT`
names another parent folder). Use one label per configuration, for example `base` and
`zram-768`. Repeat a measurement as often as you like in the same folder: every run adds a file
`<measurement>-<n>.txt`, and the summary pools or takes the median.

| Measurement | What it records | Main settings (defaults) |
|---|---|---|
| `boot` | Seconds from the start of the kernel to: end of kernel start-up, init's stages, `zygote`, `boot_progress_*`, boot animation end, `sys.boot_completed`, the launcher shown; init's slow commands and its `exec` steps (`data-prep`, `data-check`, `wifi-mac`); long steps of zygote and `system_server`. Run it within a few minutes of a boot: the logs are rings. | `PERF_MIN_MS` (200) |
| `launch` | `am start -W` TotalTime and WaitTime, cold (process stopped first) and warm (process in the background); `home` is the launcher | `PERF_APPS` (Settings, home, Calculator, Contacts, Clock), `PERF_RUNS` (5), `PERF_MODES` (`cold warm`), `PERF_DROP_CACHES` (0), `PERF_SETTLE` (4 s) |
| `memory` | `/proc/meminfo`, zram, swap, `vmstat` counters, the kernel low memory killer's thresholds, `dumpsys meminfo -c` totals; then a scripted app-switch sequence: an app that comes back COLD in a later round was killed; kills by the kernel, lmkd and ActivityManager during the sequence | `PERF_MEM_MODE` (`switch`, or `snapshot`), `PERF_APPS` (stock apps), `PERF_ROUNDS` (3), `PERF_SETTLE` (3 s), `PERF_DUMPSYS` (1) |
| `cpu` | Busy and idle time per core over a window, time per frequency and idle state when the kernel has such drivers, the busiest processes, load and temperatures | `PERF_WINDOW` (60 s), `PERF_TOP` (10), `PERF_SCREEN` (`keep`, or `off`), `PERF_Q20CLK` (off; `cpu` reads the Krait clock rates and core voltages through `/proc/q20_clk`, which programs a debug clock mux and puts it back) |
| `ui` | Scrolling an app: the display driver's histogram of gaps between frames (`flip_hist`: frames 18 ms or more late, longest gap) and the app's `gfxinfo` | `PERF_UI_APP` (Settings), `PERF_UI_SWIPES` (10), `PERF_UI_PAUSE` (1 s) |
| `battery` | Capacity, voltage, current (now and averaged), remaining charge, temperature, USB state; CPU and busiest processes over the window | `PERF_BATT_MODE` (`now`, `start`, `collect`, `clean`), `PERF_BATT_SECONDS` (600), `PERF_BATT_INTERVAL` (10 s), `PERF_BATT_WAIT` (180 s), `PERF_BATT_SCREEN` (`off`) |
| `wakeups` | What wakes the CPUs: interrupts and IPIs per CPU, the scheduler's wake-ups across CPUs, timer interrupts and idle entries, armed hrtimers, context switches and run time of every thread; optionally a 2 s trace of who wakes whom. See [Wake-ups](#wake-ups) | `PERF_WAKEUPS_S` (10 s), `PERF_WAKEUPS_TRACE` (0) |

Every measurement records the settings that change what the numbers mean (graphics path,
frame rate, animation scales, I/O scheduler, read-ahead, `/data` mount options, swappiness, zram
size and algorithm, low memory killer thresholds, CPU governor, the suspend block, selected
kernel command-line switches), so that a comparison also shows what differed. They come first,
except in `wakeups`, which records them after its window so that their commands do not fall into
it.

### Battery drain needs the cable out

The root shell runs over USB, and USB charges the phone. So the drain runs detached:

1. `tools/perf/run.sh <label> battery PERF_BATT_MODE=start` leaves a sampler on the phone and
   returns. Unplug the cable within `PERF_BATT_WAIT` seconds. The sampler waits for USB to go
   offline, turns the screen off, samples for `PERF_BATT_SECONDS`, turns the screen on again.
2. Plug the cable in when the time is over and wait for the shell to come back.
3. `tools/perf/run.sh <label> battery PERF_BATT_MODE=collect`.

The drain is reported three ways: the gauge's averaged current, its instantaneous current, and
the change of the remaining charge over the elapsed time; a sample taken with USB online is
counted in `battery.usb_online_samples`.

### Wake-ups

Blank the screen first (power key; the script does not change it), then

    tools/perf/run.sh <label> wakeups [PERF_WAKEUPS_S=10] [PERF_WAKEUPS_TRACE=1]

The phone takes two snapshots `PERF_WAKEUPS_S` seconds apart of `/proc/interrupts`,
`/proc/schedstat`, `/proc/timer_list`, `/proc/stat` and the `status` and `schedstat` of every
thread (`/proc/<pid>/task/<tid>/`), and prints the counters as read; a file it cannot read gives a
`note` line, and threads that start or end in the window are counted as such. `perf.py`
computes the rates. The USB root shell needs the cable, so the window has USB connected: the USB
controller's interrupts and the serial shell's own threads belong to the measurement, and the
script's own shell is marked "(this measurement)" in the summary.

What it writes: nothing, except with `PERF_WAKEUPS_TRACE=1`. Then, after the window, it traces
`sched/sched_wakeup` (and `irq/irq_handler_entry`) for 2 s in the tracing folder
(`/sys/kernel/debug/tracing`, or `/sys/kernel/tracing`): it clears the trace buffer, enables the
two events and, when it is off, `tracing_on`; afterwards it disables the events, puts
`tracing_on` back and clears the buffer, also when it is stopped by a signal. It leaves a tracing
folder that is in use (an event enabled, a tracer other than `nop`) alone, and it mounts nothing:
without a tracing folder the result says `trace status=skipped reason=no_tracing_folder`. The
trace is reduced on the phone to counts per waker, wakee and CPU. Scratch files go to
`/data/local/tmp/bb2droid-perf/tmp` and are removed at the end.

`run.sh` prints the ranked summary after the measurement; for a saved result

    python3 tools/perf/perf.py wakeups tools/perf/out/<label>/wakeups-1.txt [--top 15]

(a folder prints every `wakeups` result in it). How to read it:

- **interrupts**: every line of `/proc/interrupts` with a count in the window, by rate, per CPU.
  `IPI2 Rescheduling_interrupts` on a CPU is the other CPU waking a task there; the timer line
  (`gp_timer`) is the CPU's own timer interrupt.
- **per CPU**: `busy%` from `/proc/stat`; `resched` = rescheduling IPIs received per second;
  `ttwu/s` = wake-ups this CPU made; `cross/s` = `ttwu - ttwu_local`, the wake-ups it sent to the
  other CPU (each one a rescheduling IPI there); `sched/s` = calls to the scheduler; `hrtimer` =
  timer interrupts (`nr_events`); `idle_in` = idle entries; `nohz` = tick stops; `idle%` = time
  idle by `/proc/timer_list`.
- **threads**: context switches per second of each thread, top 15. A voluntary switch (`vol/s`)
  is the thread going to sleep: something woke it again, so a high `vol/s` is a thread woken that
  often. `invol/s` is preemption, `cpu%` its run time. `(new)` started in the window.
- **armed hrtimers**: the timers pending in the end snapshot by callback, per CPU
  (`hrtimer_wakeup` = a task sleeping with a timeout).
- **trace** (with `PERF_WAKEUPS_TRACE=1`): wakers and wakees by wake-ups per second, and the share
  that went to the other CPU (`cross%`). The waker is the task running when the wake-up was made;
  `idle` means an interrupt on an idle CPU did it. Then the interrupts seen in the trace.

`perf.py summarize` also gives `wakeups.*` metrics (rates per CPU, context switches, forks,
threads switching, started, ended, the trace's rate and cross-CPU share) for `compare`.

## Results

`perf.py summarize <folder>` (run by `run.sh` after every measurement) writes:

| File | Contents |
|---|---|
| `metrics.csv` | `metric,value,n`: one number per metric, the median over the runs (`launch.*`: over all launches) |
| `env.csv` | the recorded settings |
| `boot.csv`, `launch.csv`, `memory.csv`, `kills.csv`, `cpu.csv`, `cpufreq.csv`, `cpuidle.csv`, `processes.csv`, `battery.csv`, `ui.csv` | the rows behind the metrics |
| `wakeups-irq.csv`, `wakeups-cpu.csv`, `wakeups-hrtimer.csv`, `wakeups-threads.csv`, `wakeups-trace.csv` | the `wakeups` measurement: interrupts per line and CPU (and those seen in the trace), the per-CPU rates, armed hrtimers, threads that switched, the trace's waker and wakee pairs |

    python3 tools/perf/perf.py compare tools/perf/out/base tools/perf/out/zram-768 [--csv diff.csv]

prints every metric of both folders, the difference, and the settings that differ.

### The switch from BB10

The time from "Start Android" on BB10 to the Android launcher has two parts. The BB10 part is
in the boot chooser's own log (`/var/addons/bb2droid/state/boot.log`; `boot-chooser.sh log 400`
prints its end). Copy it to the computer and run

    python3 tools/perf/perf.py chooser boot.log --out tools/perf/out/<label>

which writes `chooser-steps.csv` (every step of every Android attempt in the log, seconds from
the attempt's start) and `chooser-metrics.csv` (median over the attempts that reached the
handoff or the end of a rehearsal): settle pause, chooser dialog, self-tests, loader check,
TrustZone watchdog pet wait, dry runs, the steps just before the handoff, and the total. With a
plausible BB10 boot time in the log it also gives BB10 start to handoff. The Android part is the
`boot` measurement. The two are not on one clock; the payload's own time between them is short
and not measured.

The extractor writes step names and durations only, never lines of the log (which hold
checksums, addresses and nonces).

## What is not printed

The phone-side scripts print `PERF <record> key=value ...` lines and `run.sh` keeps nothing
else. They never print a raw log line, the kernel version line (it names the build user and
host), serial numbers, addresses, network or account names, and only a few named kernel
command-line switches. Process and package names are printed for the platform's own packages,
native daemons and kernel threads; any other app appears as `other` (`PERF_NAMES=all` turns this
off for a private run). The threads of such an app are `other` too, except the common runtime
threads every app has (`Binder:...`, `RenderThread`, `HeapTaskDaemon` and the like). A thread
seen only in the trace is named by its command name under the rule for process names. Kernel
addresses (in `/proc/timer_list`) are never printed. `tools/host-run/serial-cmd.sh` filters the
output as well. Read a result folder before you publish it.

## Host test

    python3 -I tools/perf/hosttest/test_perf.py

Checks the parsers with synthetic input, then runs every measurement exactly as `run.sh --print`
composes it under the host's `sh`, `ksh`, `dash` and `mksh` (those installed) against a fake
`/proc` and `/sys` with stand-ins for `getprop`, `logcat`, `dmesg`, `am`, `cmd`, `dumpsys` and
`input`, and checks that planted identifiers do not come out. For `wakeups` the fake `/proc`
holds two snapshots in the format of the phone's Linux 3.4 kernel and a fake tracing folder with
a trace excerpt; the test checks the ranking, that the tracing folder is back as it was (also
after a signal during the trace) and that no scratch file is left. It contacts no phone. The phone's
shell is mksh with toybox, so a host run is a good but not a complete check.

## Limits

- `am start -W` measures until the first frame of the activity, not until the content has
  loaded.
- The CPU idle loop of this kernel spins unless `hlt` is on the kernel command line; the kernel
  still counts that time as idle. Battery drain and temperature show the difference, the
  `cpu` measurement does not.
- Thermal zone values are converted by size (millidegrees, decidegrees, degrees).
- No measurement of touch-to-screen latency: that needs a camera.
