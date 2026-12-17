<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Q20 deep-suspend test plan (current round)

This is the conservative test plan for the remaining Q20 deep-suspend work.
Each Android boot is a **group**.  A group contains every non-conflicting
measurement or experiment that boot can support, but only **one** CPU0
TrustZone collapse, because a failed collapse costs a full reset.

## Current status (2026-12-15, host work complete up to the next phone test)

- **Timer suspend works on the phone** with CPU1 hotplug through TrustZone and CPU1's
  warm release: G4/G5 reached the requested wall time (measured with the 32.768 kHz
  MPM counter at 0x00200024), using `q20_smp=hotplug q20_rpm_levels=7 q20_rpm_mem=24
  q20_wake=mpm q20_tzpc=bare q20_l2first=on q20_fabsleep=on q20_rpminv=on q20_railfix=on
  q20_cpupm=on q20_pc=suspend q20_cpu1rpm=10 q20_waitcpu1=2000
  board_q20_suspend.bb10set=1` (and `q20_tft=off q20_wdt=off q20_charge=off`).
- **Power-key wake did not work in G20/G21**: a pre-latched low GPIO 104 woke a
  10 s suspend only at the timer, and a fresh Power press during a 20 s suspend
  also left the timer to wake the AP; MPM pending stayed 0.  G18/G21 confirmed
  the PMIC line does latch low on a key press.
- **Root cause from BB10 firmware**: BB10 arms MPM pin 5 during PMIC/GPIO setup
  (`mpmint_config_gpio_wakeup(104,0,0)`), never writes CLEAR while arming, never
  clears the ENABLE mask after wake, and never writes MPM/APCS in the suspend
  handshake.  Linux wrote CLEAR=0xffffffff while arming, sent the MPM request only
  after the RPM sleep set, and cleared ENABLE after every wake.  Patch 0208 makes
  Linux follow BB10's lifecycle (send MPM before the RPM sleep set, keep ENABLE
  set, clear pending only on resume, arm once in Q20 late init).
- **Host gaps fixed after patch 0208** (patches 0209-0212):
  `CONFIG_Q20_SUSPEND` now actually builds in `q20_android_defconfig` as well as
  the test config (its Kconfig dependency still required the test initramfs, so
  the release kernel silently dropped the code); Q20 late init runs at
  `late_initcall_sync` after the input driver synchronously clears all latched
  PMIC interrupts and arms the power-key IRQ, arms MPM once and clears pending
  without touching ENABLE; the power-key PMIC latch status (0x1C1 block 6 bit 3)
  is read before clearing so a press released during resume still reports
  `KEY_POWER` once; the tested deep settings became kernel defaults, making the
  clean 860-byte eMMC boot config fit; the minimal `q20_defconfig` build was
  fixed (unused label without CONFIG_Q20_SUSPEND).
- **Android side verified on the host**: the installed `dev` release6 image has
  `androidboot.q20.suspend=allow` support (no `q20_android_no_suspend` wakelock),
  the AOSP `SystemSuspend` service with autosuspend coupled to display off, the
  lights HAL and `/sys/class/leds/lcd-backlight` permissions, and the power-key
  `sleep` key layout.  `android-rpmtest22.json` now adds `q20_bl=on` so the
  screen-off cue is real.
- **Host build/check state**: patches 0209-0212 are in the series; test
  `q20_android_test_defconfig` zImage sha256 `324738aab2462cf7...` (4,429,256 B),
  release `q20_android_defconfig` zImage sha256 `38076aa67f31236e...`
  (3,400,576 B), minimal `q20_defconfig` zImage sha256 `d25315fe247f7fc1...`
  (2,800,056 B); `check-image.py` passes for all three profiles (`--android
  --test`, `--android`, minimal), `check-android-config.py` passes both Android
  profiles, `make-atags.py selftest` and the loader bundle test pass (17/17).
- **Remaining runtime work (needs the phone)**: G23 key wake and normal Android
  screen-off autosuspend, multiple cycles, CPU1 online after each; then long
  suspend/watchdog behavior (PMIC TFT off; TZ watchdog ~600 s), USB MPM pin 25
  when `vbus=0`, releasing a candidate bundle, pushing to `fork/suspend`, and the
  `ntfy.sh/vought` notification only after a confirmed uptime gap and normal wake.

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
| **G7-G17** | done | MPM pin 5 arming, PMIC latch/permission, Android screen-off and wake iterations | one CPU0 collapse per attempt | Timer wakes at requested MPM wall time with `bb10set=1`; key press/PMIC line latch observed; no key wake yet. |
| **G18** | done | GPIO 104 latch and PMIC PWRKEY press | short input test | GPIO 104 latches low on a fresh Power press, then returns high after the PMIC status read; permission byte 0x1A6 was already 0xff. |
| **G20** | done | Pre-latch GPIO 104 low, then 10 s suspend | one CPU0 collapse | Slept 10.85 s by MPM counter, pending 0; GPIO 104 stayed low until the script restored it; no early wake from the latched line. |
| **G21** | done | Fresh Power press during 20 s suspend (rpmtest19), GPIO 104 pre-latched low | one CPU0 collapse | 20.2 s MPM delta, pending 0; the fresh press did not wake the AP, timer did. |
| **G22** | done | Patch 0207 baseline with `mpm.q20_mask=32 q20_clear=-1 mpmfirst=0`, 5 s timer | one CPU0 collapse | Completed after ~5.3 s MPM delta, pending 0; baseline for patch 0208. |
| **G23** | done (key wake failed) | Patch 0208-0214 + `android-rpmtest22.json` (`q20_bl=on`) | one CPU0 collapse, then repeated cycles | Patch 0213 fixed a separate GPU handoff hang. Suspend/resume works at RPM levels 4-7 (MPM wall time = requested timer) with CPU1 back online. A Power press during sleep never woke the AP, with all four detect/polarity combinations, BB10's exact MPM words, and the pad of GPIO 104 driven low with every MPM pin enabled as level-low. MPM pending stayed 0 and the RPM ack page accepted every request. See "G23 results". |
| **B0** | done (live BB10 capture) | BB10 reference suspend | captured by unplug/replug and power press | Live sleep set, PXO/MPM mode, RPM shutdown/33 ms timer, TZ record |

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

## G23 design (next on-device test)

Use the test kernel built from patches 0001-0212 and
`devices/classic/boot/android-rpmtest22.json` (eMMC ramdisk + filled map);
`/private/tmp/android-bundle-rpmtest22/boot.bundle.filled` is built on the host
when the phone is available again.  Keep the screen on until Android settles,
then check:

1. `/sys/class/leds/lcd-backlight/brightness` exists and the log has the `q20: bl:`
   line; `vendor.q20.suspend=allow` (no `q20_android_no_suspend` in
   `/sys/power/wake_lock`); `/proc/q20_smp` has CPU1 online.
2. `q20: suspend: MPM wake request armed and pending cleared before the RPM sleep
   handshake` appears, and `q20: diag before-sc` shows the MPM enable words with
   pin 5; `mpm.debug_mask=7` logs the pending words at exit.
3. First cycle: arm the 30 s fallback with
   `echo 30 > /sys/module/pm_8x60/parameters/sleep_time_override`, turn the screen
   off with a short Power press (backlight goes off, Android enters `mem`), wait
   for the suspend logs, then press Power once briefly.  The AP must wake before
   30 s, with MPM pending bit 5 set at exit and a `pmic8xxx_pwrkey` KEY_POWER
   event (the latch bit 3 read at 0x1C1 also catches a press released before the
   poll).  CPU1 must return online.
4. Repeat two normal Android screen-off cycles without a sleep-time override
   (keep each shorter than the ~600 s TZ watchdog deadline): Power turns the
   screen off -> kernel enters suspend -> fresh Power press wakes it and turns
   the screen on -> `dumpsys power` shows Awake, CPU1 online, MPM pending bit 5.
5. If key wake fails, read the `before-sc`/`after-sc` MPM enable/detect/polarity/
   pending words and the PMIC block 6 status/IT latch from the RAM console before
   changing anything; do not guess the next mask.

## G23 results (2026-12-15)

Run on the eMMC phone with the test kernel from patches 0001-0214 and
`android-rpmtest22.json`.  Android booted and ran with `sys.boot_completed=1`,
CPU1 online, the backlight registered and no wakelocks held.

- **A GPU handoff hang, not suspend.**  The first boot reset itself with
  `adreno_idle: spun too long waiting for RB to idle`, a fault-tolerance
  snapshot stuck in `snapshot_capture_mem_list` and a watchdog panic.  The
  GPU had been handed over powered on (GFS_CTL 0x31f, RBBM_STATUS
  0x80050110 with GUI_ACTIVE) and the bring-up only pulsed the core reset.
  Patch 0213 collapses such a domain and powers it up again.  The next boot
  found the GPU off and was normal; the active-GPU case has not been seen
  again yet.
- **Suspend and resume work.**  Repeated manual suspends slept the
  requested MPM wall time and returned with CPU1 online: 5.13 s for a 5 s
  timer, 15.2-15.9 s for 15 s, 31 s for 30 s.  Patch 0214 caps the RPM
  level at run time; levels 7, 6, 5 and 4 (PXO off/off/on/on) all slept the
  full timer.
- **A Power press during the sleep never woke the AP.**  MPM pending was 0
  at every exit, with: all four detect/polarity combinations for pin 5;
  BB10's exact captured MPM words (enable/detect/polarity, both register
  words); and the GPIO 104 pad driven low from the AP with every MPM pin
  enabled as level-low.  The RPM acknowledge page accepted each request.
  The PMIC latch does report the press after the timer wake, and the TLMM
  direct-connect slot 2 (GPIO 104, apps, active low) asserts its GIC IRQ 38,
  so the press reaches the AP's GPIO logic.  The MPM block registers at
  0x00200000 match BB10's capture.
- **Not the explanation:** PXO off during sleep, the RPM sleep level, the
  MPM detect/polarity words, the MPM enable mask, and Android's autosuspend.
  The remaining difference is inside the RPM's MPM/wake handling or the
  board's MPM input mapping, neither of which the AP-side request page
  reaches.  The Classic's RPM firmware has since been dumped from
  AP-visible SRAM `0x20000..0x41500` as `classic-rpm.bin` and is
  analyzable; see `docs/suspend-handoff.md` and
  `docs/suspend-bb10-firmware-research.md`.

## B0 procedure (physical input) — historical

The B0 information was obtained from the live BB10 suspend capture recorded in
`docs/suspend-bb10-firmware-research.md` (unplug/replug and Power wake); the
steps below remain the procedure for repeating it.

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

### G23 follow-up: the MPM does not wake APSS for pin 1 either (2026-12-15)

The MPM pin of the PMIC IRQ was driven low through the TLMM pad (GPIO 104
for pin 5, GPIO 46 for pin 1) with the pin enabled as level-low, a 5 s
timer, and the RPM level capped at 7:

| pin | pad | MPM pending at exit | sleep |
|---|---|---|---|
| 5 | GPIO 104 low | 0 | 5.13 s (timer) |
| 1 | GPIO 46 low | 0 | 6.07 s (timer) |

Both slept the full timer, so the MPM does not wake APSS for either pin,
not just for the PMIC IRQ. The register writes were accepted (the RPM
acknowledge page mirrored enable, detect and polarity for both).

A later hang was not the suspend: the test restored GPIO 46 as an output
with value 0 instead of its original output-high configuration, and the
held-low touch attention line caused an interrupt storm that starved the
shell until the TrustZone watchdog reset the phone.  The reset restores
the pad.  A pad test must restore GPIO_IN_OUT before GPIO_CFG, or drive
the pin back to its original level.

This points at the RPM-side MPM wake enable rather than only a pin
mapping: a clean BB10 Power-key wake was attributed to pin 1, and Linux
did not latch pin 1 either (GPIO 46 driven low was rejected like pin 5),
while BB10's RPM log names MPM interrupts as APSS wake sources and Linux
never sees one.  The RPM firmware dump now allows the pin 1 arming and
RPM-side MPM handling to be checked statically.

## G24: RPM level 9 still does not enter VDD min (2026-12-17)

The runtime RPM level cap (`q20_rpm_levels_now`, patch 0214) was raised
from the bundle's 7 to 9 - the full RPM sleep path, never tested before -
and one guarded 10 s timer suspend was run with `vbus=0` and the RPM ring
dumped on resume (the recipe from `ring4-body.sh`).

* MPM counter 0x00200024: 0x23bce8b9 -> 0x23c1fdad = 0x514F4 ticks =
  10.16 s of real sleep.
* RPM ring: APSS Sleep Set entry at 0x23bcf179, exit at 0x23c1f0d9
  (9.995 s later), transition deadline 0x23c1f139, exit 2.9 ms before
  it.  No `rpm_vdd_min_enter`, no `rpm_xo_shutdown_enter` and no
  `rpm_mpm_wakeup_ints` record anywhere in the ring.
* The level was restored to 0 afterwards; the suspend counted as a
  success (`suspend_stats: success 1`).

Conclusion: the RPM sleep level is not the gate for VDD-min entry.

Related measurement: polling the RPM ulog every 0.5 s keeps the RPM from
entering any sleep state at all - over about six minutes with the poller
running, `xo shutdown` and `vdd min` counts did not move (10015 /
482 s, 6124 / 6476 s) while `uptime` grew exactly with wall time, and
158 dumps held no Sleep Set entry and no MPM wake line.  A wake test
cannot be captured by polling; the capture must be event-driven.

## G25: BB10's S3/LDO24 rail votes in the sleep set: still no VDD min (2026-12-17)

Patch 0215 adds the PM8921 S3 pair (0x0088339c/0x04800401) and LDO24
pair (0x008b71b0/0x00000401) captured from BB10's sleep-set request page
to the q20_bb10_set sleep extra (previously only S1, the ARB arrays and
the four fabric clocks).  Test kernel zImage b88325f1..., boot bundle
89213fc0...:5974124 installed on the eMMC phone.

One 10 s timer suspend at q20_rpm_levels_now=9: MPM counter
0x011b3abc -> 0x012053c3 (0x51907 ticks = 10.20 s of real sleep).  The
RPM ring contains no format-0x1e (vdd min) record: the only two 0x1e
words in it are resource ids inside format-0x09 driver-dispatch records
(verified by reading their records), and 0x1d/0x1f do not occur at all.
The halt path logged 43 records.

So BB10's rail votes in the sleep set are not the gate either.  The
patch is kept in the series (no harm, closer to BB10's request).
