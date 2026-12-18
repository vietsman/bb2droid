# Q20 deep suspend - findings

From the initial problem to 2026-12-17. Factual findings only.

> **Test caveat.** Every on-device result below comes from an uncontrolled
> development phone (a BlackBerry Classic running the bb2droid Android port,
> handed over from BB10), with no controlled environment, no repeatable
> stimulus and no instrumented reference. They are marked
> **[uncontrolled, no guarantee]** and must not be treated as proven
> properties of the hardware.

## 0. The initial problem

Deep suspend on Android: the AP can suspend and resume on a timer, but a
Power-key press during the sleep does not wake it. Default kernel policy is
`q20_suspend=never`; deep suspend requires a test boot bundle with
`q20_suspend=deep`.

## 1. The systems involved

- **Q20 "bb10root"**: dual-boot Classic. BB10 boots first;
  the boot chooser hands the CPU to a Linux 3.4 kernel running Android from
  eMMC. The handoff is **warm**: the RPM and other subsystems are not reset.
- **BB10 reference phones** (bb10webkit / bb10wireless): untouched BB10
  systems used read-only for comparison.
- Consequence used throughout: RPM state in Android is continuous with
  BB10's state at handover.

## 2. AP-side (Android kernel) findings

- RPM message RAM at `0x00108000` (AP view): status page `+0x000`, control
  page `+0x400`, request page `+0x600`, ack page `+0xa00`. Request context
  word at control `+3`, selector masks at control `+11` (4 words for 8960).
- Resource values are written at request page `+ target_enum(id)*4`, where
  `target_enum` is a per-platform remap (`rpm.c`), not the AP enum id.
- MPM request words: enable `0x9d8/0x9dc`, detect `0x9e0/0x9e4`, polarity
  `0x9e8/0x9ec`, status `0xdf8`. During a suspend the enable word read
  `0x02000020` (MPM pin 5 = Power/PMIC, pin 25 = USB PHY).
- The AP's sleep set is assembled from `msm_rpmrs_buffered` bits and sent with
  `msm_rpm_set(MSM_RPM_CTX_SET_SLEEP, ...)`; PXO is voted off by
  `msm_rpmrs_pxo_low_power()` (`MSM_RPMRS_PXO_OFF = 0`).
- The APSS master enters Sleep Set and the RPM ring records it
  (`rpm_master_set_transition ... entering: Sleep Set`), then exits on the
  timer deadline.

## 3. RPM firmware findings

Target: `classic-rpm.bin` (RPM code dumped from AP-visible SRAM
`0x00020000-0x00041500`, 136,448 bytes, sha256 `fc4a3921...`). Loaded in REA
as raw ARMv7-LE at base `0x20000`; the sleep/MPM code is Thumb (`TMode=1`).

- **Sleep modes** are 0x3c-byte objects with a name string at +4 and a
  four-function vtable at +0x18:
  - `xo_shutdown` (0x3a0f4): query 0x37d64 (=2), calc 0x37d12, enter 0x37b7c, exit 0x37cb4
  - `vdd_min` (0x3a130): query 0x377a6 (=3), calc 0x37754, enter 0x37568, exit 0x376dc
  - `rpm_halt` (0x3a16c): query 0x35ae2 (=1), calc 0x35a96, enter 0x35988, exit 0x35a7c
- **Selector** `FUN_00036760` (called from the idle loop `0x3661c` at
  `0x3670e`): for each group, if `(group->mask & available) != 0`, for each
  mode: if `(mode->required & ~available) == 0`, call the cost function,
  apply the time-budget test, call the score function and keep the best.
  `vdd_min` is eligible only when `available & 4 != 0` (group mask 4).
- **Mode dispatch** `0x36716`/`0x36732` in `0x3661c`: enters `[mode+0x20]`,
  exits `[mode+0x24]`.
- **Uber constraint** `0x36a44` publishes a mode mask:
  `mask = 1 | (r2&3==0 ? 2 : 0) | (r2&0xf==0 ? 4 : 0)` with `r2` from the node/registry
  object; `0x32034 -> 0x32076 -> 0x36294` updates `[0x3fc20+0x18]`.
- **MPM wake log** (format `0x1f`) is emitted only at `0x3552a` inside
  `FUN_00035510`, which is called only from the `vdd_min` exit (`0x3771a`)
  and `xo_shutdown` exit (`0x37cd8`).
- **MPM bank table** `0x37e98`: six descriptors of 0x2c bytes (8 register
  addresses, word count, IRQ number, Thumb ack handler). The APSS page is
  `0x1089d8 + k*0xa00`; the RPM-side window is `+0x400`.
- **Sleep service** `FUN_00036924` registers `/sleep/uber` and four power
  nodes: `/xo/cxo`, `/xo/pxo`, `/vreg/vddcx`, `/vreg/vddmx` (table at
  `0x38df4`, clamped outputs at `0x38ddc/0x38de0/0x38e34/0x38e38`).
- Runtime globals (BB10 SRAM): `[0x3fc38]` mode mask = 1 on a fresh boot,
  3 after hours of use; `[0x40560]` uber constraint 1 static / 3 runtime;
  `[0x38dec]/[0x38df0]` = 7/6 runtime (6/6 static), the pair
  `FUN_00036074` compares to choose halt WFI vs the selector.

## 4. MPM hardware findings

- The MPM hardware block is at `0x00200000` (AP view). BB10's own pdbg
  formatter (`FUN_0004d0c4` in `libamss_asic_8960.so`) reads: enable at
  byte array `0x48`, polarity at `0x50`, status at `0x64` (the "trig" column
  is a hardcoded string, not a register).
- On Android during a suspend: enable `0x200048 = 0x02000020` (mirrors the
  AP request page), polarity/detect carry BB10-era values
  (`0xfffefddf/0xfffebbed`, `0x9ffffd5f/0x01bfbfef`).
- The AP cannot arm the MPM: writes to `0x2009d8/0x9e0/0x9e8/0x9f0` do not
  stick (read back 0), while `0x200008` does accept a write. Only the RPM
  programs the MPM when it sleeps.
- Driving the GPIO 104 pad low (verified: IN_OUT read 0 while driven;
  restored afterwards) changed no MPM hardware word, including status
  `0x64` (pin 5 bit stayed clear).

## 5. BB10 reference findings

- AP power modes per standby cycle (`Sleep_Statistics`, unplugged):
  `pxo.shutdown` 355, `mpm_warmup.slow_warmup` 355, `vdd_dig.min_level_0` 204,
  `mpm_rampup.slow_rampup` 204, `afab.afab_min_level` 374,
  `l2_cache.no_retention` 424, `rpm.handshake` 424,
  `rpm_batch.send_handshake` 424, `spm_core0.handshake_with_rpm` 424,
  `cpu_vdd0.power_collapse_rpmhs` 424,
  `swfi_core0.l2cache_power_collapse` 424, `cpu_vdd1.power_collapse_rpmhs` 366,
  `spm_core1.handshake_with_rpm` 366.
- RPM counters in the same window: `vdd min` 204 entries, matching
  `vdd_dig.min_level_0` exactly; `xo shutdown` also accumulates over time.
- `Sleep_Requests` shows `pxo.shutdown` enabled/disabled once per sleep
  cycle - a reference-counted LPR mode, not a static value.
- Charging prevents deep sleep: with `ChargerInfo::CHARGING` a 25 s window
  added no `vdd min`/`xo shutdown`; unplugged the same window added 204/150.
- Master stats (bb10webkit): `wcnss` 1 active core with 0 shutdowns,
  `spss` 1 active core - while the RPM still deep-sleeps.
- BB10 AP-side sleep client (in `powermgr_asic_8960.so`): `rpmsleep_begin`
  clears a 3-word bitmap and a 0x348-byte buffer, modes contribute via
  `rpmsleep_put_sleep(res, size, value)`, and `rpmsleep_end` copies the
  buffer to RPM request `+0x600`, sets the selector words via
  `RPM_SetRequestParameters`, rings the doorbell (`+0x284 = 0x80000`) and
  waits for the ack.
- BB10 `mpm/irqs` enabled pins: 0,5,7-15,32,53,54 (pin 1 not enabled),
  pin 5 = `PM8921 user irq (gpio 104)`, level, active low.

## 6. Test results

All **[uncontrolled, no guarantee]**.

| test | result |
|---|---|
| Timer suspend, RPM levels 4-7 | AP slept the requested MPM time, CPU1 back online, APSS Sleep Set in the RPM ring |
| RPM level 9 (runtime cap) | 10.16 s real sleep; ring has no `vdd_min`/`xo_shutdown`/MPM wake record |
| MPM pin 5, all detect/polarity combinations | AP woke on the timer; MPM pending 0 |
| BB10's exact MPM request words | same: timer wake, pending 0 |
| GPIO 104 pad driven low, pin 5 enabled | same: timer wake, pending 0 |
| GPIO 46 pad driven low, pin 1 enabled | 6.07 s timer sleep, pending 0 |
| S3/LDO24 rail votes in the sleep set (patch 0215) | 10.20 s real sleep; no `0x1e` format record in the ring |
| Writing RPM mode mask (3, then 7) | RPM/USB console stopped responding right after the write; phone needed a reset. Cause not established |
| 0.5 s ulog polling during idle | RPM `vdd min`/`xo shutdown` counters did not move over ~6 min; uptime grew with wall time |

Other observations:
- The two `0x1e` words found in the last ring were resource ids inside format-`0x09` dispatch records, not `vdd_min` messages (verified by reading the records).
- The ring dump at `0x10c000` retains only about the last 1-1.5 s of RPM history; post-wake traffic overwrites the sleep transition before a host SSH read.

## 7. Corrections made during the investigation

- The two "clean Power-key" BB10 wakes attributed to MPM pin 1 are not in the surviving logs; the pin-1 wakes that can be re-read are short idle sleeps (~42 ms with ~32 ms planned windows). The pin-1 attribution is unverified.
- An earlier statement that the phone "rebooted" after an RPM write was wrong: uptime showed the same boot; the USB console had dropped and returned after a cable replug.
- An earlier statement that the MPM hardware was "unarmed" was wrong: it was read at the request-page offset `0x9d8`; the hardware enable is at `0x48` and mirrors the request.
- An earlier reading of the bank table as four MPM banks was wrong; it holds six descriptors.
- The MPM name table was re-verified: index 0 `timetick`, 1 `touchscreen pen irq (gpio 46)`, 2 `spare`, 3 `rpm grouped interrupt`, 4 `PM8921 secure irq`, 5 `PM8921 user irq (gpio 104)`.

## 8. Unknowns

1. The RPM-internal mode-selection predicate - the `available` mask value at decision time (3 while awake in both systems; must include bit 2 for `vdd_min`; changes only while the AP sleeps).
2. The dynamic writer of the uber constraint `[0x40548+0x18]` (runtime 3 vs static source `0xffffffff`).
3. The per-mode LPR->RPM mapping in full (the ordered package protocol).
4. The MPM input identity - which physical line feeds the Power pin.
5. The PMIC IRQ behavior while the AP is suspended.

## 9. Where things are

- Firmware and dumps: `/Users/alex/Parallels/.q20work/rpm/` (`classic-rpm.bin`,
  `rpm-full-bb10.bin` = full RPM RAM 0x20000-0x80000, `rpm.mbn` d2att
  reference), `/Users/alex/classic-rpm/` (firmware + reconstruction notes).
- Repo docs: `bb2droid/docs/suspend-bb10-firmware-research.md`,
  `suspend-test-plan.md`, `suspend-handoff.md`, `status.md`;
  branch `suspend`, pushed to `fork/suspend`.
- Candidate list: `POWER-RANGERS.md` in this folder.
