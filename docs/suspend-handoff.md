<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Handoff: Q20 deep suspend (state at 2026-12-16)

Written so the next conversation can continue without redoing any of it.
Read this first, then `docs/suspend-test-plan.md` and
`docs/suspend-bb10-firmware-research.md` (the detailed research log).

## 1. Goal

Make deep suspend (RPM/SPM/MPM/TrustZone power collapse) work on the
BlackBerry Classic **eMMC** phone (`bb10root`, BLACKBERRY-976E) in
Android, matching BB10, including **Power-key wake**; then notify
`ntfy.sh/vought` only after confirming a real uptime gap and a normal wake.

## 2. Bottom line

- **Deep suspend/resume works with a timer wake.** Repeated many times;
  the AP sleeps the requested MPM wall time and CPU1 comes back online.
  The RPM's own log confirms the APSS Sleep Set entry and exit.
- **Power-key wake does not work.**  The MPM has never recorded the PMIC
  pin (pin 5) in a Linux capture: every capture's `msm_mpm_exit_sleep`
  pending word is 0 (read before the AP clear) and the RPM log has no
  `rpm_mpm_wakeup_ints` entry.  The clean press samples are G21 and the
  second ring capture; the four-cycle run is not four independent
  one-press samples (the host cues were ~32 s apart while the cycles
  were ~18 s).  The AP-side MPM request page and lifecycle match BB10's.
- **The remaining cause is outside the Linux AP request page**: the MPM
  input path or the RPM's own MPM configuration/handling.  The Classic's
  RPM firmware is now available: it was dumped from AP-visible SRAM
  `0x20000..0x41500` as `classic-rpm.bin` (136,448 B, sha256
  `fc4a3921…`) and has been partially analyzed in REA (MPM init
  `FUN_000377ac`, wake handler `FUN_00037adc`, internal banks
  `0x1093d8`/`0x1097d8`/`0x109dd8`).  What remains unobservable is the
  RPM's runtime configuration and the MPM hardware input routing, not
  the code.  (An earlier version of this handoff wrongly said the image
  could not be obtained.)
- **BB10's clean Power-key wakes were attributed to pin 1, not pin 5.**
  Twice a BB10 sleep whose only physical action was a Power-key press
  (screen untouched, no swipe gesture) was ended by
  `rpm_mpm_wakeup_ints (interrupts: "touchscreen pen irq (gpio 46)")`,
  i.e. pin 1, not `PM8921 user irq (gpio 104)` (pin 5).  The pin table
  still lists pin 5 as the PMIC IRQ, so how the Power key reaches pin 1
  (board/PMIC/touch-controller route, RPM attribution, or something
  else) is unresolved.  Matching only pin 5 programming cannot be
  assumed to reproduce BB10's observed Power-key wake.

## 3. Proven facts (with evidence)

- PMIC IRQ is GPIO 104; it latches low on a key press, and the TLMM
  direct-connect slot 2 (GPIO 104, apps, active low) asserts GIC IRQ 38.
- MPM pin 5 = PMIC IRQ (GPIO 104). Source: BB10's own MPM table in
  `libamss_asic_8960.so` (table at `0x68720` via pointer `0x5ef48`,
  scanned by `HAL_mpmint_IsGpioSupported`), and BB10's live pdbg table
  `/dev/pdbg/powerman/mpm/irqs` ("5 PM8921 user irq (gpio 104) 1 0 trig 0").
- Trigger encoding (`FUN_0003f768`): 0 = level-low, 1 = level-high,
  2 = falling, 3 = rising. The PMIC GPIO path uses 0 (level-low).
- BB10's MPM register layout equals the Linux driver's: enable `0x9d8`,
  detect `0x9e0`, polarity `0x9e8`, clear `0x9f0`, pending `0xdf8`, APCS
  notification at `+8 = 2`.
- Classic libraries are byte-identical to the copies in
  `/Users/alex/Parallels/research/ifs_root` (so that analysis applies to the Classic).
- BB10's RPM does wake APSS on MPM interrupts and names the pin in its
  log (`rpm_mpm_wakeup_ints (interrupts: "...")`).  Twice a clean
  BB10 Power-key wake (Power press only, screen untouched, no swipe
  gesture) named pin 1 (`touchscreen pen irq (gpio 46)`), not pin 5,
  although the AP-side BB10 `mpm/irqs` table does not list pin 1 as
  enabled.  The RPM's MPM wake sources are therefore not the AP request
  page alone, and the observed Power-key wake does not run through
  pin 5 in the RPM log.
- Linux APSS Sleep Set entry/exit confirmed in the RPM ring.
- In Linux, MPM pending is 0 at every exit, for every configuration
  tried (see section 4), including a real key press during sleep.  The
  read is before the AP's clear (`msm_mpm_exit_sleep`), so it is
  meaningful, but the independent and decisive evidence is the RPM
  log's missing `rpm_mpm_wakeup_ints` entry.

## 4. Ruled out (all tested on the phone)

- MPM detect/polarity: all four combinations for pin 5.
- BB10's exact MPM request words (both register words).
- The two MPM pins we could assert: pin 5 (GPIO 104) and pin 1
  (GPIO 46/touch attention), each pad driven low with the pin enabled as
  level-low.
- RPM sleep levels 4, 5, 6, 7 (PXO on and off).
- Android policy settings, `q20_suspend=deep` vs the dev config,
  `maskpm` (RPM wake IRQ 54 left as a wake source).
- AP-side MPM request-page differences: none remain (BB10's exact words
  were written and the RPM ack page mirrored them).  The RPM's internal
  MPM configuration is not AP-side and is not covered by this.

## 5. Open questions / uncertainties

1. How does a clean BB10 Power-key press reach MPM pin 1?  The two
   clean Power-key-only wakes were attributed to pin 1, not pin 5.
   Determine from BB10 firmware and the RPM log/pin table whether the
   Power key's signal is routed to GPIO 46 (board/PMIC/touch controller)
   or whether pin 1 attribution means something other than the physical
   input.  Also explain why Linux did not latch pin 1 when GPIO 46 was
   driven low with pin 1 enabled as level-low.
2. Why does the MPM not latch a pad/PMIC input in Linux even with BB10's
   exact words?  The RPM firmware is now dumped: check how its MPM
   init/wake code (`FUN_000377ac`, `FUN_00037adc`) configures the
   internal banks `0x1093d8`/`0x1097d8`/`0x109dd8`, whether it applies
   the AP request page to the MPM hardware, and whether its MPM handler
   clears pending before the AP reads it.
3. `mpm_warmup.slow_warmup` / `HAL_mpm_SetXOWarmup`: BB10 runs it next to
   `pxo.shutdown`; the implementation is absent from every library we
   have (only imported stubs). Not implemented in Linux.
4. Whether the RPM's `scheduled: "yes" (deadline:)` transition matters
   (BB10 has it; Linux shows both `no` and `yes`).
5. The MPM status column in BB10's `mpm/irqs` did not change while
   holding Volume Up with the system awake. Likely because the status
   only latches around sleep - inconclusive, not a negative.

## 6. Phones and access

| Name | Device | Role | Access |
|---|---|---|---|
| `bb10root` | BLACKBERRY-976E, eMMC Classic | **Android test target** | `sh /Users/alex/Parallels/.q20work/bbssh-usb.sh '<cmd>'` (USB network) |
| `bb10wireless` | BLACKBERRY-C1A2 | BB10 reference, read-only | `ssh bb10wireless` (Wi-Fi, 192.168.0.99; asleep when the screen is off) |
| `bb10webkit` | BLACKBERRY-9395 | untouched reference | `ssh bb10webkit` as configured on the host |

The USB helper is one line: `exec ssh -o ConnectTimeout=6 -o ServerAliveInterval=5 bb10root "$@"`.

## 7. Repo state

- Repo `/Users/alex/Parallels/bb2droid`, branch `suspend`.  The handoff
  was added in `a6d0925`; the corrections in this file are in the commit
  on top of it (see `git log --oneline -3`).
- Remote to push to: `fork` = `https://github.com/vietsman/bb2droid`. Never
  push to `origin` (meowingwhitey/bb2droid).
- 214 patches, `series.tree` = `71b6c5128a031d31b6a2a412fb94744a7785f7c7`.
- New patches of this round: `0213` (power-cycle a GPU BB10 left on before
  kgsl), `0214` (runtime RPM sleep-level cap
  `/sys/module/rpm_resources/parameters/q20_rpm_levels_now`).
- Built kernels (in `kernel/msm8960/out/`): test `q20_android_test_defconfig`
  `3e714a35fbe92175…` (4,428,496 B), release `q20_android_defconfig`
  `5e9c5a88549e79ee…` (3,398,512 B), minimal `q20_defconfig`
  `d25315fe247f7fc1…` (2,800,056 B). All pass `check-image.py` and
  `check-android-config.py`.
- Last installed boot bundle on the phone:
  `bundle=752c062fc20933dd0e40b7d5eece8f3da65f638bc54d7d394fdfed7950546001:5973508`
  (test kernel + `android-rpmtest22.json` + eMMC map filled), i.e.
  `q20_suspend=deep` is on the running command line. The phone's
  boot-chooser settings: `default=android auto=0 armed=1 storage=emmc`.
  Its failure counter changes with every attempt; check with
  `boot-chooser.sh status`.

## 8. Durable artifacts

Everything important is kept under `/Users/alex/Parallels/.q20work`
(`/private/tmp` is purged periodically - several dumps were lost that way).

| Path | What |
|---|---|
| `bbssh-usb.sh` | root SSH helper for bb10root |
| `rpm/classic-rpm.bin` | **The Classic's RPM firmware**, dumped from SRAM `0x20000..0x41500`, 136,448 B, sha256 `fc4a3921e471e6786672c6a7ba8496d3f7846cf2c19dddbba4292ef3b289cb2a`. Open in REA as raw ARM, entry `0x20000`. |
| `rpm/classic-rpm-dump.txt` | Raw `physmem-read` text it was built from |
| `rpm/rpm.mbn` | d2att (Samsung S3) MSM8960 RPM image, 136,716 B, sha256 `1b9232c59511417fb65d090305a8585723c988d8f6d3c081ec2a604443d0b951` |
| `rpm/{sbl1,sbl2,sbl3,aboot,tz}.mbn` | d2att boot images from the factory ROM |
| `rpmdecode.py` | RPM ring decoder (format IDs, MPM/master/set/resource name tables) |
| `ring-final.bin`, `ring4c-*-b64.txt`, `ring-decoded.txt` | Captured RPM rings and their base64 text |
| `ringdump/` | `ringdump.c` + built ARM binary (mmaps /dev/mem at 0x10c000) |
| `bundle-suspend/boot.bundle.filled` | The suspend test bundle |
| `emmc.map` | The phone's eMMC map (sha256 `edb1de5a7f9d2b44…`) |
| `sums.new` | The phone's `data/sums` with the bundle line |
| `src/` | Kernel files extracted from the patch series |

Big dumps that were in `/private/tmp` (regenerable, read-only from the phone):
boot0/boot1, dmi0, the unnamed 56 MiB region, radio0, the first 16 MiB of os0,
the 2.42 GiB autoloader chunk.

## 9. How to repeat the important procedures

### 9.1 Read the RPM log ring (from Android)
The ring is at physical `0x0010c000`, 0x1c00 bytes; read index at `+0x80`,
write index at `+0x84`, messages from `+0xa0`; each message is a length word,
then `{u32 sclk, u32 format id, u32 args[5]}` padded to 4 bytes, wrapping at
`0x1800`. From Android run `/data/local/tmp/ringdump /data/local/tmp/ring.bin`
(helper in `.q20work/ringdump/`; the binary lives on the phone's /data and
survives reboots, but not a data wipe), then fetch it as indexed base64
over the serial shell and decode.

### 9.2 Decode
`python3 .q20work/rpmdecode.py <ring dump text>` (accepts the physmem text or
indexed base64 block lines as used during the session).

### 9.3 Safe suspend test on Android
Run the phone-side script **detached** (`setsid sh … >/dev/null 2>&1 </dev/null &`):
`setprop ctl.stop system_suspend`, take a wakelock, write
`sleep_time_override`, `vbus=0`, read the MPM counter, release the wakelock,
`echo mem > /sys/power/state`, then on return `vbus=1`, `ringdump`,
`setprop ctl.start system_suspend`.

### 9.4 BB10 reference pulls
`ssh bb10wireless 'cat /dev/pdbg/powerman/rpm/ulog'` and the files under
`/dev/pdbg/powerman/{mpm,rpm,ulog}`. Read-only.

### 9.5 REA
Provider `ghidra`. Useful coordinates in `classic-rpm.bin`:
MPM version strings `0x2592c`/`0x25d98`; MPM register table `0x37e98`
(enable `0x1089d8`, ack `0x108dd8`, detect `0x1089e0`, polarity `0x1089e8`,
clear `0x1089f0`, pending `0x108df8`, internal banks `0x1093d8`/`0x1097d8`/
`0x109dd8`); MPM init `FUN_000377ac`; MPM wake handler `FUN_00037adc`
(wakes when `enable & pending`); pending read `FUN_00025ce8`.
In `libamss_asic_8960.so`: MPM table pointer `0x5ef48`; the RPM log
decoder `rpmlog_parse_message` (string xref at `0x4de7a`); format `0x1f`
= `rpm_mpm_wakeup_ints`.

## 10. Pitfalls (learned the hard way, do not repeat)

- **Never run a suspend inline in the serial shell.** `vbus=0` disconnects
  USB, the shell gets SIGHUP and dies before restoring `vbus=1`; the phone
  is then unreachable until reset. Always `setsid` + redirect.
- **Android autosuspend steals the one-shot `sleep_time_override`.** Hold a
  wakelock while arming it, and stop `system_suspend` for manual tests.
- **The Wi-Fi SDIO driver can panic during suspend** (`dhd_dpc` BUG in
  `sdio_claim_host`), resetting the phone. `ifconfig wlan0 down` first.
- **Driving a GPIO pad low**: restore `GPIO_IN_OUT` to its original value
  *before* restoring `GPIO_CFG`, or the pad stays an output at the wrong
  level (this caused an IRQ storm and a 10-minute hang).
- **`go` right after a reboot races the boot flow**; wait for the
  `boot_dialog=0` line in `state/boot.log`.
- **A broken file entry can give EPERM on exec** even when pathtrust says
  trusted; replacing the file fixed it.
- **`/private/tmp` is purged.** Keep anything worth keeping in `.q20work`.
- **Docker Desktop may be stopped**; the kernel source lives in the
  `bb2droid-kernel-src` volume and is unreadable without it. The patches
  are readable on the host; `kernel/msm8960/series_files.py` extracts
  series-created files.
- **A single key press is one sample; always prefer several cycles,
  and align each press cue with the actual sleep cycle.**  A detached
  phone script can run faster than fixed host cues: the four-cycle run
  had ~32 s cue spacing against ~18 s cycles.  Use one cycle per cue or
  a phone-side marker; otherwise the run is not several one-press
  samples.

## 11. Suggested next steps

1. **Explain the BB10 pin 1 Power-key wake attribution** (the key open
   question).  The clean BB10 Power-key-only sleeps already showed
   `rpm_mpm_wakeup_ints` naming pin 1 (`touchscreen pen irq (gpio 46)`),
   not pin 5.  From BB10 firmware and the RPM pin-name/wake code, work
   out how a Power press reaches pin 1 and compare with the pin table
   (pin 5 = PM8921 user irq, GPIO 104).  Since Linux did not latch pin 1
   when GPIO 46 was driven low, use `classic-rpm.bin` to see what arms
   pin 1 in the RPM and why the Linux request does not.
2. **Analyze the dumped RPM firmware statically** (`classic-rpm.bin`):
   MPM init `FUN_000377ac` and wake handler `FUN_00037adc`, what writes
   the internal banks `0x1093d8`/`0x1097d8`/`0x109dd8`, whether the RPM
   applies the AP request page to the MPM hardware, and whether the MPM
   handler clears pending before the AP reads it.  Look for any pin
   configuration outside the AP request page.
3. Compare the Classic's RPM firmware with the d2att one (`rpm.mbn`) for
   board-specific MPM differences.  If a debug path exposes them, read
   the RPM's internal MPM banks on BB10 and Android and compare; their
   AP visibility is not established (the AP scan of
   `0x00100000-0x0010bfff` saw only the message RAM at `0x00108000`).
4. Otherwise: implement the shallow screen-off idle (GIC stays powered,
   Power key IRQ works) as the usable fallback, or keep the default
   `q20_suspend=never`.

## 12. Quick start for the next conversation

1. Read this file, then sections "G23 results", "BB10's live RPM and MPM
   state" and "First RPM-side record of a Linux suspend" in the two docs.
2. Check the phone: `nc -w1 169.254.0.1 22` or the serial port
   `/dev/cu.usbmodemQ20LINEAGE1`; if Android is running, the serial shell is
   the way in.
3. Do not reboot or overwrite the installed bundle without saying so.
4. The default kernel policy is `q20_suspend=never`; deep suspend only with
   a test bundle (`android-rpmtest22.json`).

## 13. WCNSS port state (2026-12-17)

Decision: bring the connectivity subsystem under Android power
management.  G24 showed the RPM never enters VDD-min in Android even at
RPM level 9, and WCNSS is the only master with a core up that has a real
stack behind it.

Source-tree facts (volume `bb2droid-kernel-src`):
- `drivers/net/wireless/wcnss/{wcnss_wlan.c,wcnss_riva.c,wcnss_prealloc.c}`,
  `arch/arm/mach-msm/pil-pronto.c` and `arch/arm/mach-msm/wcnss-ssr-8960.c`
  exist in the tree.
- `q20_android_defconfig` has `CONFIG_WCNSS_CORE`, `MSM_PIL_PRONTO`,
  `MSM_PIL_RIVA` and `PRIMA_WLAN` unset; `BCMDHD=y` is the Wi-Fi driver
  (Broadcom; firmware `/mnt/vendor/q20-firmware/bcmdhd_sta.bin`).
- `board-q20.c` has no WCNSS platform data (only a comment).
- The reference `board-8960.c` sets up WCNSS: MMIO 0x03000000 +
  0x280000, IRQs `RIVA_APPS_WLAN_RX_DATA_AVAIL` and
  `RIVA_APPS_WLAN_DATA_XFER_DONE`, GPIOs 84-88 (5-wire), `has_48mhz_xo`,
  and regulator supplies iris_vddxo/vddpa/vddrfa/vddio/vdddig and
  riva_vddmx/vddcx/vddpx.  `pil-pronto` takes its firmware name from
  the device tree (`qcom,firmware-name`).
- No WCNSS firmware (mdt/segments/NV) is present on the phone:
  `/system/etc/firmware` and `/firmware/image` have none.

Open: the Q20's WCNSS wiring (regulators, reset, GPIOs), the firmware
images, and proof that WCNSS is what holds the crystal vote.  SPSS is
deliberately left alone first: it is an always-on processor with zero
shutdowns and its role is still unidentified.
