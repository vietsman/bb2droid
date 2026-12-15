<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# First deep-suspend test (Q20, test kernel only)

> Historical first round (2026-12-14): see
> [`suspend-test-plan.md`](suspend-test-plan.md) and
> [`suspend-bb10-firmware-research.md`](suspend-bb10-firmware-research.md) for the current
> state (200-series patches, working timer suspend, MPM/key-wake fix pending on-device test).

This is the controlled first test of the RPM-assisted power-collapse path. It changes no
Android image, no `/data`, no card and no eMMC: only a kernel and a boot bundle are sent to
BB10, and the test runs from the kernel's built-in initramfs, without Android.

Use the **eMMC phone** (**BLACKBERRY-976E**, the one that runs Android from the internal
storage) for the test.  `bb10wireless` (**BLACKBERRY-C1A2**) and `bb10webkit`
(**BLACKBERRY-9395**) stay on BB10 and are not test or install targets.  The first test is
kernel-only and runs without Android; it does not mount, format or write the eMMC or its
userdata.  It is expected to either resume after 15 s or reset through the TrustZone watchdog
in about ten minutes.

## What it does

- Kernel: `q20_android_test_defconfig`, 175 patches, `CONFIG_Q20_SUSPEND=y`. Patch 0147 uses
  BB10's live SAW2 values; patch 0148 puts VDD_MEM on the Classic's LDO25 (the reference
  board's LDO24 has no node in `libpmic_npa-classicna.so`), and patch 0149
  adds `q20_rpm_mem=24|25` to try the other resource, and patch 0150 adds
  `q20_rpm_levels=1..9` to stop at a shallower RPM sleep level.  Patches 0151-0156 make the
  levels available with CPU1 parked, skip the disabled L2 resource, vote PXO off in the
  sleep set, allocate the power-collapse saved state without the EBI pool, and buffer the
  VDD rails in the RPM sleep set. Patches 0157-0175 add the CPU0 idle test, the preserved
  PC counters and entry markers, the bare SCM form, the MPM pin-5 wake, the `q20_pc`,
  `q20_wake`, `q20_tzstub` and `q20_rpmctl` switches, and `q20_wdt=off`. See
  [`kernel/msm8960/README.md`](../kernel/msm8960/README.md), "Deep suspend".
- Boot configuration: [`devices/classic/boot/suspend.json`](../devices/classic/boot/suspend.json).
  It has `q20_suspend=deep q20_rpm_mem=25 q20_rpm_levels=6 q20_smp=off q20_tft=off
  q20_charge=off q20_idle=spin q20_modem=off q20_audio=off`, the other devices off
  and `q20init.suspend=15`.
- The bundle has **no Android ramdisk**. The test initramfs runs one `echo mem`, with the
  kernel's sleep-time override (`15` s) as the only wakeup source, logs everything to
  `/dev/kmsg`, then restarts into BB10 after `q20init.hold=20`. The AP watchdog bites at
  about 27 s and the PMIC TFT watchdog at about 53 s, so the initramfs caps the value at 20 s.
- Nothing takes a wakelock and the initramfs does not enable autosleep, so the system stays
  up after the resume.

## 1. Build and check (host only)

```sh
kernel/msm8960/build.sh q20_android_test_defconfig
python3 kernel/msm8960/check-image.py --android --test
python3 kernel/msm8960/check-android-config.py --test
tools/ci/kernel-series.sh
```

The kernel output is `kernel/msm8960/out/q20_android_test_defconfig/`. The series records
`series.tree` `dec009b1d1fc1d9c2d034533dc5976747e6ec0a5` (175 patches); the build record must say
`tree_state=patched-6fd84b25cd60c014` and
The build made at the end of this round is `zImage_sha256=6a8425d57a924b9fc681a7d92b056df1be312ad561bbd920050aebfb8f7abe9e`,
4,425,616 bytes; a rebuild with the same inputs must give the same bytes.  The test config asks for `q20_rpm_mem=25` and `q20_rpm_levels=6` (the first PXO-off/MPM level with VDD still on).  If the RAM console says the RPM refused the resource, change `q20_rpm_mem` to `24`; if the shallow level works and the full path is next, change `q20_rpm_levels` to `9`.  Both are bundle rebuilds, not kernel rebuilds.

## 2. Boot the test from BB10 over SSH

The host-side handoff scripts need a root SSH helper in `BB2DROID_SSH` (a program that runs
its first argument on BB10 and forwards standard input; see
[`tools/host-run/README.md`](../tools/host-run/README.md)).  The eMMC phone must be on **BB10**
for this step; after the test it restarts into BB10, and the boot chooser can start Android
again.  Use the eMMC phone's BB10 access, not `bb10wireless`:

```sh
export BB2DROID_SSH=/path/to/emmc-bb10-root-ssh-helper
unset BB2DROID_BUNDLE_RAMDISK
KOUT=kernel/msm8960/out/q20_android_test_defconfig \
  sh tools/host-run/handoff.sh 21 21 21 devices/classic/boot/suspend.json \
  /tmp/suspend-run 0x121402 /tmp/suspend-serial.log
```

Use suffix numbers (`21 21 21`) that were not used in this BB10 boot. The eighth argument
(a ramdisk) is deliberately omitted. `handoff.sh` makes the bundle, uploads it, waits for the
TrustZone watchdog to have just been petted, and starts it; the wait can take eight minutes.
It writes nothing outside `/var/rootdata/bb2droid`; the test initramfs has no eMMC or
userdata code at all.

The eMMC phone's boot chooser keeps its trusted copies in `/var/addons/bb2droid/data`.
`handoff.sh` looks in `/var/rootdata/bb2droid`, so before the first run copy
`handoff-loader`, `pmem-object`, `tzwdt-state` and `physmem-read` there and register the
copies with `/proc/boot/pathtrust` (or upload them with `bb10/loader/push.sh` and the other
tools' upload scripts).

The phone then runs the built-in initramfs with no Android: it waits 3 s, logs
`Q20-INIT: suspend: test in 3 s`, writes the sleep-time override, writes `mem`, and logs the
return and `/sys/power/suspend_stats`. A resume is followed by a restart into BB10 after 20 s;
a hang is ended by the TrustZone watchdog in about ten minutes, or by holding the power key.

## 3. Read the result from BB10

After BB10 is back and reachable (unlock it if SSH is not root yet):

```sh
sh tools/host-run/ramconsole.sh /tmp/suspend-ramconsole.txt 22
```

Look for:

```
q20: suspend: VDD_MEM on LDO25 (RPM 171/172)
q20: suspend: RPM sleep levels 4 of 9
Q20-INIT: suspend: before: ... override=15 ...
Q20-INIT: suspend: mem returned rc=0 after 15 s ...
Q20-INIT: suspend: stats: success: 1
Q20-INIT: suspend: pm: [cpu 0] suspend:
Q20-INIT: suspend: pm:   count:       1
```

`success: 1`, the `pm: suspend:` count of 1 and an uptime gap of about 15 s mean the AP went
through the RPM-assisted power collapse (`msm_pm_add_stat(MSM_PM_STAT_SUSPEND)` is reached
only when `msm_pm_power_collapse()` reports the collapse) and came back. A returned `mem`
with `success: 0`, a `failed-suspend` count instead of `suspend`, a `q20: suspend: ... failed`
line, or a reset without post-resume lines is the next thing to diagnose; the lines before
the reset name the deep-init step that failed.


## Result of the first tests (eMMC phone)

- With the next level available (`q20_rpm_levels=4`), `msm_pm_enter()` reached power collapse
  but returned `cannot find the lowest power limit`; the diagnostic build showed level 3
  available 0 because the disabled L2-cache resource vetoed it. Patch 0153 fixes that.
- With level 3 available, `PM: suspend entry` happened and the phone did not resume; the
  TrustZone watchdog reset it after about 600 s.
- Level 3/4 are PXO-on levels and do not arm the MPM wake. Patch 0154 votes PXO off in the
  sleep set; level 5 (the first PXO-off/MPM level) is now available.
- The next test showed the AP panicked in `msm_pm_collapse` because the Q20 has no EBI pool and
  `msm_pm_setup_saved_state()` left `msm_saved_state` NULL. Patch 0155 allocates one page and
  uses its linear mapping.
- With that fixed, the AP reaches the SPM write and the TrustZone call. The RPM sleep set
  contained only PXO and the timer; patch 0156 adds VDD_MEM/VDD_DIG at their active levels.
- The latest run (`no_console_suspend`) still does not return: the AP writes the SPM PC
  sequence, enters `scm_call_atomic1(SCM_CMD_TERMINATE_PC)`, and the AP watchdog resets after
  ~45 s. The power key also did not wake it. The remaining issue is the TrustZone/RPM
  power-collapse return path, not the RPM level selection.

The next test should keep the phone attended and press the power key briefly during the
15 s suspend. If that resumes, the RPM timer/MPM wake path is what needs fixing; if it does
not, the AP is not returning through TrustZone at all.  The eMMC phone and userdata are not
written by this test.

## Android on the eMMC phone (after the kernel-only test)

If the test is to run inside Android instead, no system image is rebuilt either: only the
eMMC boot bundle is replaced.  Assemble a `dev` release with the test kernel and
[`devices/classic/boot/suspend-emmc.json`](../devices/classic/boot/suspend-emmc.json) as
`--emmc-boot-config`, keeping the existing `system.img`, `vendor-emmc.img` and userdata.  The
bundle carries the eMMC ramdisk, so Android boots normally; the test kernel is the only change.

The config keeps the init-side `q20_android_no_suspend` wakelock (`androidboot.q20.suspend` is
not set), so Android does not suspend before the shell is ready.  On the USB root shell:

```sh
cat /sys/power/wake_lock
echo 15 > /sys/module/pm_8x60/parameters/sleep_time_override
echo q20_android_no_suspend > /sys/power/wake_unlock
echo mem > /sys/power/state
echo q20_android_no_suspend > /sys/power/wake_lock
```

The `echo mem` returns after the resume; the last line takes the wakelock again so Android
does not immediately suspend a second time.  If `/sys/power/wake_lock` holds other names, the
write blocks or the suspend is refused; release only `q20_android_no_suspend` and read
`/proc/msm_pm_stats` afterwards.  The Android image must already have the init property and
wakelock support (release6 does; a build from this tree does).

## Further 2026-12-14 tests: the TrustZone entry is the blocker

The kernel reaches `msm_pm_spm_power_collapse: notify_rpm 1` on idle and on system suspend. The
save counter in the preserved page increments, the D-cache/L2 flush runs when the level uses L2
power collapse, and the TrustZone call never returns: the warm-boot entry counter stays 0, there
is no post-collapse log line, and the AP watchdog is the only thing that ends the test.

Further evidence from this round:

- The TrustZone diagnostic page is physical `0x2A03D000` (magic `0x747a6461`), with per-CPU records at `0xa4 + 0x18*CPU` (entry/exit counters, PC entry/exit, warmboot address, saved first instruction). It is TZ-written and is not writable from Linux; BB10 leaves CPU0's record zero until it actually suspends CPU0.
- BB10's own system suspend mode for CPU0 is `spm_core0.handshake_with_rpm + rpm.handshake + vdd_dig_svs.svs_min_level + l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse`. After one BB10 suspend the TZ record showed CPU0 at `0x810a5414` with 643 successful PC entries, so CPU0 power collapse through TZ works on this device.
- Linux's CAF cpuidle driver registers Core0 states only (`msm_cstates`), so CPU1 can only power collapse through hotplug. The Q20 board refuses CPU1 offline; a test mode (`q20_smp=hotplug`, `q20init.cpu1down`) allowed it and CPU1 did run `msm_pm_power_collapse`/`notify_rpm 1`, but CPU0 still hung.
- The IMEM warmboot structure at physical `0x2a03fb00` holds the wakeup page tables and at `0x2a03fc20` a prepared boot-address request (id `0x401`, flags `0x02` for CPU1, address `0x810a5414`). The IMEM page is writable from Linux (verified), but sending that prepared command from `0x2a03fc20` is rejected (`scm_call_cmd_phys` returns -18). The normal DDR `scm_set_boot_addr()` is accepted (returns 0).
- A six-instruction marker stub registered as the warmboot address (and the same stub written to the IMEM request) never ran.

Every kernel-side candidate was tried: `scm_call_atomic1()` with the L2-flush argument and BB10's
bare `0x00402000` SMC; the SPM with and without the RPM handshake; RPM levels 4, 5, 6 and 9 (GDHS
and HSFS_OPEN/L2 power collapse, PXO on and off, all VDD corners); `RPM_CTL=6` (BB10's live value,
request and acknowledge both 6); MPM pin 5 armed with a short power-key press; and WDT0 disabled.
A six-instruction marker stub placed in the preserved page at `0xBFEFC800` and registered with
`scm_set_boot_addr()` also never runs (word `0x3f3` stays 0), so TrustZone never jumps to the
registered physical warm-boot address, independent of the kernel's `msm_pm_boot_entry`, saved
state or resume page table.

BB10's own power log (`/dev/pdbg/powerman/ulog/Sleep_Info_c1`) shows the working idle mode:
`spm_core1.handshake_with_rpm + rpm.handshake + rpm_batch.send_handshake + cpu_vdd1.power_collapse_rpmhs
+ swfi_core1.l2cache_power_collapse` (189 entries), with `pxo.shutdown` 0. Its CPU0 never collapses
at idle (`cpu_vdd0.*` 0), and MPM pin 5 is kept enabled. The QNX power manager builds
`pwrMgrUtils_wakeup_asm` at physical `0x810A5414`, L1 page tables at `0x81F03000`/`0x81F04000`,
a descriptor at `0x2807F040` and a trampoline at `0x810A564C`; its `scm_set_boot_addr()` argument
(code entry or descriptor/page-table address) is the next thing to establish. After that, test
CPU1 power collapse (`q20_smp=boot`) since that is the core BB10 actually collapses at idle. The IMEM warmboot structure (`0x2a03fb00`/`0x2a03fc20`), the QNX `createWarmbootPagetable()` setup and the exact SCM command this TZ accepts are the remaining unknowns.

## Recovery and limits

- A test that hangs resets through the TrustZone watchdog in about 600 s. Holding the power
  key for about 15 s is the manual way back to BB10.
- Do not extend the value past 20 s until the AP and PMIC watchdogs are handled by the
  suspend path. `q20_tft=off` clears the PMIC watchdog enable bit; the TrustZone watchdog
  cannot be turned off and is not petted during the suspend.
- CPU1 is still parked (`q20_smp=off`), charging is off (`q20_charge=off`) and the charger
  supervisor's wakelock is therefore absent. Those, and the power-key wakeup, are the next
  steps after this test.
- The Android variant of the same kernel can be put into a new eMMC boot bundle without
  rebuilding `system.img`, `vendor.img` or userdata; that is a separate step after this
  kernel-only test.  With Android the init-side `q20_android_no_suspend` wakelock must be
  released for the test and taken again after the resume; `androidboot.q20.suspend=allow`
  alone lets Android suspend as soon as it goes idle.
