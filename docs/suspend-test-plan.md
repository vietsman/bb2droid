<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Q20 deep-suspend test plan (current round)

This is the conservative test plan for the remaining Q20 deep-suspend work.
Each Android boot is a **group**.  A group contains every non-conflicting
measurement or experiment that boot can support, but only **one** CPU0
TrustZone collapse, because a failed collapse costs a full reset.

## What test 10 established

Test 10 (`android-rpmtest10.json`) changed the bare `SCM_CMD_TERMINATE_PC`
form to pass BB10's `r2 = 1` (the value QNX has at that instruction), kept the
CPU1 RPM sleep set, and waited for CPU1's RPM active bit.

Results from the same Android boot:

- CPU1's APSS active bit cleared after 1 ms; CPU1's hotplug collapse still
  completed.  Its later online attempt fails at the park page, but CPU0 and
  Android keep running.
- CPU0 entered the TrustZone collapse and **returned**:
  `CPU0: msm_pm_spm_power_collapse: msm_pm_collapse returned, collapsed 1`,
  followed by `q20: diag after-sc` and
  `q20: rpm master after-sc: apss 1/0x5 ...`.
- The RPM APSS `num_shutdowns` word incremented on every attempt
  (1, 2, 3, ...), so CPU0's core shutdown and the master transition are now
  reaching the RPM.
- Repeated suspends from the same Android boot return, but far too early.
  Requested 2/5/10/20 s gave uptime deltas of about 0.10/0.07/0.18/0.53 s.
  `/proc/interrupts` shows one `pm_drv` (IRQ 54) per attempt in that sweep.
- `/proc/msm_pm_stats` reports the requested period (2.0036, 5.0039,
  10.0055, 20.0055 s), not the uptime delta.  `msm_pm_timer_exit_suspend()`
  adds `period` when the sleep-clock delta comes back negative, so those
  numbers are not the real sleep duration.
- A 505 s target (`uptime + 5`) was still asleep at the time of writing; that
  attempt is the pending discriminator for a relative 32 kHz timer versus a
  faster timer clock.

The remaining blocker is therefore **not** TrustZone entry and **not** the
CPU1 collapse.  It is the RPM timer/wake source.

## Groups

| Group | Status | Purpose | One risky step | What is measured in the same boot |
|---|---|---|---|---|
| **G0** | done | Verify the `r2 = 1` bare SMC and CPU1 RPM shutdown | CPU0 collapse | CPU1 active-bit wait, RPM master words, SAW/TZ state, repeat suspends |
| **G1** | done | Exact live BB10 sleep set vs the older set | one CPU0 collapse per attempt | Both returned early: `bb10set=1` 0.69 s, `bb10set=0` 0.52 s, IRQ 54 each time.  Rails/fabric/S1 alone are not the cause. |
| **G2** | done | Is IRQ 54 the spurious wake? | masked attempt and GIC mask | No: IRQ 54 stayed pending/upstream, wake still early. |
| **G3** | done | QNX RPM sleep-set handshake (`0x284`/`0x204`) | one CPU0 collapse per attempt | `rpmsleepbit=1` still early, `0x204` stayed 0. |
| **G4** | done | PXO-off + MPM RPM level (`q20_rpm_levels=7`, no `q20_exact`) | one CPU0 collapse per attempt | First 10 s request resumed through CPU0 TZ; CPU1 warm boot failed until patch 0204.  `/proc/uptime` is not a reliable suspend timer. |
| **G5** | done | CPU1 TrustZone warm-boot release (patch 0204) | one CPU0 collapse per attempt, CPU1 resume after each | CPU1 online after all resumes; MPM wall time ~10 s for every `bb10set=1`, ~4.8 s for `bb10set=0`. |
| **G6** | done | Power-key wake with 30 s fallback timer | one CPU0 collapse | No `q20_wake=mpm` on that boot: no key wake, timer woke after 30.178 s. |
| **G7** | in flight | `q20_wake=mpm` + `bb10set=1` at boot + Android autosuspend | Android screen-off suspend, power-key wake, 30 s fallback | normal screen-off suspend, MPM key wake, CPU1 resume |
| **B0** | approved, pending phone on BB10 | BB10 reference suspend | user presses power key once, waits 15 s, presses again | before/after RPM ulog, master stats, TZ page, SAW0/SAW1, Sleep_Statistics |

G2 and G3 are conditional; they should not become separate boots unless
G1's data requires them.  If B0 shows BB10's timer words and master
transition, it can replace both.

## G1 design: exact BB10 sleep set and a control in one boot

The B0 capture showed that the live BB10 sleep set is much richer than the
Linux request.  Patch 0201 adds the live values as the runtime-writable
`q20_bb10set` parameter.  One Android boot can then test, in order:

1. `bb10set=1` with the live S1, SMPS3/LDO24, Apps/System/Daytona/EBI1
   fabric clocks and Apps/System arbitration words; 10 s request.
2. `bb10set=0` with the older rails/fabric set; 10 s request (control).

The first attempt is the real test.  If it sleeps for the requested time and
wakes, suspend works.  If it returns early, the control attempt shows whether
the exact set changed anything, and the dmesg contains both cycles.  Only if
the exact set still wakes early do we need a second boot to separate rails
from fabric words, or to mask/clear IRQ 54.

The timer unit is not part of G1: the live BB10 timer word is 1480 ticks at
32.768 kHz for its 33 ms suspend, so the Linux 32 kHz conversion is correct.
The 547 s request that hung until the watchdog also rules out a 1 MHz or
absolute-target unit problem.

## G1 result

The exact live BB10 set did not remove the early wake:

```
bb10set=1  10 s request  delta 0.69 s  IRQ54 1
bb10set=0  10 s request  delta 0.52 s  IRQ54 2
```

Both attempts logged `msm_pm_collapse returned, collapsed 1`, `after-sc`,
and `rpm master after-sc: apss 902/0x5 ...`, so CPU0 and the RPM master
shutdown still work.  The only clear difference after the SMC is the RPM
wakeup IRQ (IRQ 54) pending.  The next discriminator is therefore the IRQ,
not another rail/fabric variant.

## G2 result

- `maskpm=1` changed only the wake attribute; the RPM IRQ is requested with
  `IRQF_NO_SUSPEND`, so IRQ 54 stayed enabled and still counted.  10 s
  returned in 3.96 s vs 0.20 s control.
- Masking IRQ 54 directly at the GIC distributor
  (`GICD_ICENABLER1`, bit 22) also did not stop the wake: 0.37 s, with
  IRQ 54 pending after the SMC.  The wake is therefore upstream of the GIC.
- Letting the `vbus=0` USB/charger event settle for 10 s before suspend
  did not help either: 0.09 s, IRQ 54 again.

The remaining QNX-specific difference is in `rpmsleep_end()`: QNX writes
`0x80000` to RPM page offset `0x284`, sends the IPC, polls bit 12 at page
offset `0x204`, and writes `0x80000` again after the acknowledgement.
The standard Linux RPM driver only writes the values/selector/context
registers.  Patch 0203 adds that handshake as the runtime
`rpmsleepbit` parameter.

## G3 result

`rpmsleepbit=1` also returned early: 0.27 s vs 0.13 s control.  The
`0x204` poll timed out at 10 ms with value 0 both for CPU1's and CPU0's
requests, and a later 31 s override returned in 0.35 s.  The breadcrumb
counters at `0xbfefc3f0` showed CPU0 save/entry both incremented (three
TrustZone warmboot entries), so the collapse itself is real.

The remaining untested BB10 difference is the RPM sleep level: every test
since `r2=1` still used `q20_rpm_levels=5` (PXO on) and `q20_exact=on`
(PXO omitted).  BB10's live full mode is PXO shutdown + MPM warmup.

## G4 design: PXO-off RPM level

One Android boot with `q20_rpm_levels=7` and no `q20_exact`:

1. `bb10set=1`, 10 s.  The level is index 6: PXO off, HSFS_OPEN (L2 power
   collapse), VDD active; `msm_rpmrs_use_mpm()` is true, so the MPM wake set
   is armed.
2. If early, repeat at 20 s, then the old `bb10set=0` control.

A request that lasts its full time is the answer.  If it still returns in
under a second, the early RPM wake is not explained by the PXO/MPM level
either.

## G4 result

The first 10 s request with `bb10set=1` returned normally through the
CPU0 TrustZone warm-boot (IRQ 54 count 1).  The old `msm_pm_stats` and
`/proc/uptime` deltas are not a reliable measure of suspend duration on
this kernel (uptime either omits the suspend time or undercounts it), so
subsequent tests measure elapsed wall time with the MPM sleep counter at
physical `0x00200024` (32.768 kHz, verified over 10 s awake:
336,949 ticks in 10.26 s).  The G4 attempt did prove that the PXO-off/MPM
RPM level reaches the timer-wake path.

On resume, CPU1 could not be brought back online:

```
q20: smp: the park page does not say that CPU1 is parked
... state 0x4b500002 ... (RELEASED)
CPU1: failed to boot: -19
q20: smp: CPU1 was let out of the pen and did not come online: LOST
```

CPU1 had been hotplug-collapsed through TrustZone during the suspend, with
`msm_secondary_startup` as its warm-boot vector, but `boot_secondary()` only
knew the loader park-stub protocol.  Patch 0204 detects a CPU1 that was
released from the park stub before and takes the stock MSM warm-boot path:
write `pen_release`, send SGI 1 to CPU1, and wait for
`platform_secondary_init` to clear `pen_release`.  The park page is not
touched again.

## G5 result: CPU1 warm boot and real wall-clock sleep

With patch 0204, CPU1 came back online after every one of the seven
resumes in this boot (`/proc/q20_smp` showed `online 1 lost 0`, and the log
showed `CPU1 answered its warm release`).  The script initially used
`/proc/uptime` deltas and misclassified several full sleeps as "early".

Measuring the MPM counter around each suspend gave the actual wall time:

| Attempt | Sleep set | Requested | MPM wall time across `echo mem` | CPU1 after resume |
|---|---|---:|---:|---|
| G5 first | `bb10set=1` | 10 s | ~10 s (host USB down 13 s incl. `vbus` overhead) | online |
| G5C A | `bb10set=1` | 10 s | 10.28 s (collapse ~10.2 s after entry) | online |
| G5C B | `bb10set=1` | 10 s | 11.69 s (1.51 s entry, ~10.1 s collapse) | online |
| G5C C | `bb10set=0` | 10 s | 5.16 s (~4.8 s collapse; IRQ54 count unchanged) | online |
| G5C D | `bb10set=1` | 10 s | 10.42 s (~10.1 s collapse) | online |

All `bb10set=1` attempts slept the full requested 10 s and resumed normally;
the `bb10set=0` control woke after about 4.8 s without an IRQ54 timer
event, so the exact live BB10 sleep set remains required.  Timer scaling is
correct: RPM timer ticks are in the 32.768 kHz MPM/sclk unit.

## G6 result and G7 design: power-key wake and Android autosuspend

A 30 s test with `bb10set=1` but without `q20_wake=mpm` woke on the timer
after 30.178 s (MPM counter).  The requested power-key press did not wake
it.  The boot also stayed on the old config where `q20_wake=mpm` was not
on the command line, so MPM pin 5 (GPIO 104 / PM8922 IRQ) was never armed.
The display also did not blank during manual `echo mem`, so a black-screen
press cue was not reliable for that test.

G7 (`devices/classic/boot/android-rpmtest16.json`) adds:

* `q20_wake=mpm` to arm MPM pin 5 for the power-key PMIC IRQ wake;
* `board_q20_suspend.bb10set=1` so the exact BB10 sleep set is used from
  boot;
* `androidboot.q20.suspend=allow` so Android's normal screen-off suspend
  service can enter `mem` rather than holding `q20_android_no_suspend`.

The boot uses the same G4/G5 kernel (patches 0200-0204) with debug-only
flags trimmed to fit the command line.  After Android settles, the test
turns the screen off through Android, waits for the kernel and CPU1 to
collapse, then presses Power briefly to verify the MPM pin wake.  A 30 s
timer is armed as a fallback in case the power-key wake path still needs
work.

## B0 procedure (physical input)

Only after the phone is back on BB10:

1. I take before-dumps (RPM ulog, master stats, TZ page, SAW registers,
   `Sleep_Statistics`).
2. The phone screen is on and unlocked.  Press the **power button once**.
   The screen turns off and BB10 suspends.
3. Wait **15 seconds**.
4. Press the **power button once** again.  The screen wakes.
5. I take the same dumps after the wake and compare the timer word, the
   APSS core shutdown, and the TZ record.

## Safety

- No group changes userdata, `system.img`, `vendor.img`, or BB10.
- G1/G2/G3 only replace the eMMC boot bundle (kernel + Android ramdisk).
- Every Android group ends with the RAM console and RPM log pulled from
  preserved memory before the next group starts.
