<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Host-side study of BB10's CPU0 system suspend

This note records what the BB10 firmware says CPU0 does when it suspends, and
what the Android kernel has to change to match.  It is host-only research:
nothing here was tested on a phone after it was written.

Sources: `powermgr_asic_8960.so` (the QNP power manager), `rpmsleep_asic_8x30.so`,
`rpm_qcore_asic_8x30.so`, `libamss_asic_8960.so`, the live RPM/PMIC values read
earlier, and the captured BB10 CPU0 mode (commit `7df01d5`).

## The mode BB10 uses for CPU0

The captured mode string is:

```
spm_core0.handshake_with_rpm
+ rpm.handshake
+ vdd_dig_svs.svs_min_level
+ l2_cache.no_retention
+ afab.afab_min_level
+ rpm_batch.send_handshake
+ cpu_vdd0.power_collapse_rpmhs
+ swfi_core0.l2cache_power_collapse
```

This is the string at `powermgr_asic_8960.so` file offset `0x376f5`.  The
nearby strings with `pxo.shutdown + mpm_warmup.slow_warmup` are other CPU0
modes; the captured mode does **not** contain them.  So BB10's CPU0 suspend
keeps PXO on, puts L2 into its no-retention (power-collapse) mode and enters
TrustZone with the bare SMC call.

## What each LPR does

The mode functions are in `powermgr_asic_8960.so`:

| LPR mode | Code | Effect |
|---|---|---|
| `spm_core0.handshake_with_rpm` | `0x198bc` / `0x198dc` | Stores `timetick_get_safe() + requested` into `sleep_cores_timed_trigger[2]`; it does not program SPM hardware. |
| `rpm.handshake` | `0x197f4` | `rpmsleep_begin()`, `rpmsleep_put_sleep(1, 12, invalidate)`, then `rpmsleep_SetTimedTrigger(0, delta)`; it does not send the set yet. |
| `vdd_dig_svs.svs_min_level` | `0x199e6` | `rpmsleep_put_sleep(0x3d, 8, {0x008e7ef0, 0x00000401})` and `rpmsleep_put_sleep(0x20, 8, {0x008e7ef0, 0x04800401})`. |
| `l2_cache.no_retention` | `0x19656` | `spm_set_low_power_mode(L2, mode 9)`, then enables L2 SPM. |
| `afab.afab_min_level` | `0x19550` | `rpmsleep_put_sleep(8, 4, 0)` and `rpmsleep_put_sleep(0x10, 4, 0)` (Apps Fabric Clock, EBI1 Clock). |
| `rpm_batch.send_handshake` | `0x197b8` | `rpmsleep_put_sleep(9, 4, 0)` (System Fabric Clock), then `rpmsleep_end()` sends the whole sleep set as one request. |
| `cpu_vdd0.power_collapse_rpmhs` | `0x195ec` | SPM core0 mode 3, update PMIC data from the live STS byte, enable SPM. |
| `swfi_core0.l2cache_power_collapse` | `0x152a8` | Save registers, flush the D-cache by set/way, release the spin lock, `r0 = 0x00402000`, `smc #0`, then restore. |

The `invalidate` payload is the three words

```
0xfffefcff 0xffffffff 0xffffffff
```

which invalidate every selector except Apps Fabric Clock (8), System Fabric
Clock (9) and EBI1 Clock (16).

## What the RPM words mean

QNX's `RPM_GetResourceOffset()` IDs are the RPM selector numbers (the same
numbering as Linux's `MSM_RPM_8960_SEL_*`).  The `rpmsleep_put_sleep()` calls
above therefore become:

* selector 0x3d = PM8921 LDO24: `0x008e7ef0 / 0x00000401` = 950 mV in the
  two-word PMIC format BB10 uses;
* selector 0x20 = PM8921 SMPS3 (VDD_DIG): `0x008e7ef0 / 0x04800401` = 950 mV;
* selector 8 = Apps Fabric Clock = 0;
* selector 0x10 = EBI1 Clock = 0;
* selector 9 = System Fabric Clock = 0;
* selector 6 (PXO) is not voted in this mode;
* selector 1 invalidation, as above;
* selector 2 timer: `{ 0, delta }`.

The timer unit is the MPM/Sleep clock, not microseconds.  Reading
`0x00200024` on the phone gives about 32.78 kHz, so Linux's
`327686` ticks for 10 s and `655372` ticks for 20 s are the right units.

The Classic's live RPM active page has PM8921 LDO25 (the PAM/memory rail) at
1.25 V.  BB10's suspend mode does **not** vote LDO25; the Linux port's
`q20_rpm_levels=5/6/8` tests all voted LDO25 down to 1.05/0.75 V, which BB10
does not do.  The LDO24 vote above is what BB10 puts in the RPM sleep set.

## Why the earlier combined request failed

The combined invalidation + votes request in patch 0187 failed with `-ENOSPC`,
but BB10 sends exactly one combined request.  The difference is `RPM_CTL`:
BB10 does not put `RPM_CTL` (selector 3) in its sleep batch, and the
invalidation mask invalidates selector 3 because bits 0..7 are set.  Sending
`INVALIDATE` and an `RPM_CTL` value in the same request makes the RPM reject
the request.  Patch 0189 removed the `RPM_CTL` vote; the invalidation, the
fabric votes and the buffered timer/PXO/rail votes are still sent as three
different requests, which is not what BB10 does.

## The exact Linux shape to test next

A single RPM sleep request, in one `msm_rpm_set_noirq(MSM_RPM_CTX_SET_SLEEP)`:

1. `INVALIDATE_0..2` = `fffefcff/ffffffff/ffffffff`;
2. `APPS_FABRIC_CLK = 0`, `EBI1_CLK = 0`, `SYSTEM_FABRIC_CLK = 0`;
3. the buffered timer words (internal IDs 24 and 26);
4. PXO (level 5 keeps it on; BB10 does not vote it, so this is equivalent);
5. LDO24 `0x008e7ef0/0x00000401`, SMPS3 `0x008e7ef0/0x04800401`.

Use `q20_rpm_levels=5` (`ON, HSFS_OPEN, ACTIVE, RET_HIGH`): PXO on, L2
power collapse, VDD_MEM/VDD_DIG targets 750 mV but the buffered 950 mV values
win because `msm_rpmrs_aggregate_*()` only raises a rail, never lowers it.
Use `q20_rpm_mem=24` so the buffered memory vote is LDO24 and LDO25 is left
alone.  Force the LDO24 first word to 950 mV in
`q20_rpm_fix_rail_vote()`.

The QNX order is L2 SPM first, then the combined RPM send, then the core SPM
and the bare SMC.  The current `q20_spmfirst=on` does L2 before the RPM send
but also programs CPU0's SPM before the send; that extra write is harmless
because no WFI occurs between it and the final SPM write, and it can stay for
the next test.  The important new part is that the RPM send is not split.

`q20_tzpc=bare` sends QNX's `r0 = 0x00402000` with no class or argument.  With
`q20_rpm_levels=5` and `q20_spmfirst=on` (the L2-flush flag is set), the
D-cache flush in `msm_pm_collapse` is the same flush QNX does.

## What the earlier TZ record says

The TZ diagnostic page labels five counters per CPU: `Warmboot jump address`,
`Warmboot entry counter`, `Warmboot exit counter`, `Power Collapse entry` and
`Power Collapse exit` (`libamss_asic_8960.so`, strings at `0x4bedb..0x4bf51`).
The earlier CPU0 record was

```
wb_entry 2, wb_exit 2, pc_entry 2, pc_exit 0, wbaddr 0x90025a84
```

The AP returned in tens of milliseconds with the RPM timer set to 10 s.  A
power-collapse exit count of 0 with two warmboot entries is what a TrustZone
power-collapse abort (or a return that did not take the PC exit path) looks
like, not a 10 s wake.  If the next test is still an abort it must show
`pc_exit 0` again; a real collapse and wake should increment `pc_exit`.  The
next test should therefore capture, before the SMC and after the return:

* GIC distributor pending/enabled words for SPI 32..63 (IRQs 51, 53 and 54 are
  `rpm_drv`, `rpm_err` and `pm_drv`);
* the RPM request/control/ack words for the sleep context;
* MPM pending (already logged by `msm_mpm_exit_sleep`);
* the TZ CPU0 record after the return.

Clearing any stale GIC pending bit for IRQ 51/53/54 just before the SMC is a
candidate fix for an immediate wake; it does not stop the RPM from asserting
IRQ 54 later when the timer expires.

## Remaining host-only uncertainty

* Whether the Classic really uses the captured `0x376f5` mode (the commit
  `7df01d5` says it captured CPU0's own suspend mode; the mode table also
  contains PXO-shutdown variants).
* Whether the RPM accepts an LDO24 sleep vote on the Classic when LDO24 has no
  NPA node in `libpmic_npa-classicna.so`; the RPM page does have the LDO24
  words, and BB10's generic LPR writes them.
* Whether the immediate return is a TZ abort, a stale RPM IRQ, or an IRQ that
  MPM did not map (the pending bits in the next test separate these).

## Live BB10 pulls (no suspend test)

With BB10 booted on the eMMC phone, read-only register pulls gave:

* **GICD** (`0x02000000`): `ISENABLER0 = 0x00040001`,
  `ISENABLER1 = 0x00590ff0` (so GIC IDs 51, 52 and 54 are enabled),
  pending word 1 = `0x00008000` (none of those three pending).
  `ICFGR3` (`0x02000c0c`) = `0xfffffffd`: ID 51, 52 and 54 have the
  edge/rising bit set, the same as Linux's `IRQF_TRIGGER_RISING` for
  `rpm_drv`, `mpm_drv` and `pm_drv`.
* **SAW0** (`0x02089000`): `PMIC_DLY = 0x02000204`,
  `PMIC_DATA_0 = 0x006000a4`, `PMIC_DATA_1 = 0x24`, `VCTL = 0`,
  `STS` (`+0x14`) read `0x90`, then `0x8c` two seconds later.
* **SAW1** (`0x02099000`): `PMIC_DATA_0 = 0x0060008c`,
  `PMIC_DATA_1 = 0x0c`, `STS = 0x8c`.  QNX's
  `spm_update_active_voltage_level()` (`powermgr_asic_8960.so`
  `0x1db58`) reads SAW `STS` and writes it into `PMIC_DATA_0/1`.  That
  explains SAW1's 0x8c/0x0c: CPU1 already collapsed once, while CPU0's
  SAW0 still has the boot values 0xa4/0x24.  `STS` changes with the live
  voltage, so Linux must refresh SAW0's PMIC words before CPU0 collapse
  instead of keeping the boot-time constants.
* **L2 SPM** (`0x02012000`): all zero, matching the port's L2 data.

Patch 0193 does that refresh (`q20_spm_update_pmic_data()`) and adds
`q20_l2first=on`, which programs only the L2 SPM before the RPM send and
leaves the CPU0 SPM for after the send and PMIC update.  This is the
captured BB10 order.  Patch 0194 moves the refresh into
`msm_pm_spm_power_collapse()` after `acpuclk_power_collapse()`, because
that clock change can itself change the active voltage and STS byte.

## Remaining host-side tables checked

The last host-only checks were the Classic's DAL configuration, the QGIC
wrapper and the RPM resource table:

* `dalconfig-classicna.so` is a QNX DAL property binary.  Its interrupt
  properties are for the TLMM GPIO interrupt controller and UARTs, not for
  RPM/MPM wake routing: the GPIO block has
  `NUMBER_OF_DIRECT_CONNECT_INTERRUPTS = 9`,
  `GPIOINT_PHYSICAL_ADDRESS = 0x00800000`, `SUMMARY_INTR_ID = 0x30` (GIC
  ID 48), `INTERRUPT_PLATFORM = 1` and a direct-connect map; each UART's
  `WakeOnRx` is 0.  There is no RPM/MPM interrupt table or sleep vote in the
  DAL config.  Its power-manager properties are `sleep_num_cores = 2`,
  `sleep_target_index = 0` and `vddcx_corner_vote = 0`; `XO_SHUTDOWN_RSRC`
  is a separate resource and is not part of the captured CPU0 mode (which
  does not contain `pxo.shutdown`).
* `qgic_asic_AF.so` is only the GIC HAL (`Set/Get/IsPending`,
  `IsEnabled`, `SetTrigger`) over the APCS QGIC registers.  It adds no
  sleep or wake configuration; the live GICD values already match Linux's
  trigger/enable setup for the three RPM lines.
* `rpm_qcore_asic_8x30.so` names the same resources the captured QNX mode
  votes: `ldo24`, `smps3`, `/xo/pxo`, the Apps/System fabric clocks and
  `vddcx`.  It has no LDO25 or RPM_CTL vote in that path.

So the only host-side unknowns left are runtime outcomes (whether the RPM
accepts the LDO24 vote on this board and whether the observed early return
is a TZ abort or a wake IRQ), which the 0192–0194 diagnostics answer on the
phone.



## CPU1 evidence and per-core SAW refresh

The RPM firmware log-format table kept in `libamss_asic_8960.so` includes
`rpm_bringup_req`, `rpm_shutdown_req`, `rpm_bringup_ack`,
`rpm_shutdown_ack`, `rpm_master_transition_bypass (master: %s) (Cores Awake:
%d) (Wakeup Time: %d)` and the RPM sleep/power-collapse messages.  The
format strings are not the RPM implementation itself, but they show that
the RPM tracks per-core bring-up/shutdown state and the awake-core count
when deciding a master transition; a CPU1 left in the loader WFE stub has
never sent its core-shutdown sequence.  This agrees with the live BB10
statistics (CPU1 idle collapse count 279, CPU0 mode count 0) and makes
CPU1 collapse the first remaining difference between Linux and BB10.

For a two-CPU Linux test, patch 0197 makes `q20_spm_update_pmic_data()`
select SAW0 for CPU0 and SAW1 for CPU1, matching QNX's per-core
`cpu_vddX.power_collapse_rpmhs`.  The earlier code always updated SAW0,
which was harmless only while CPU1 stayed parked.  The 197-patch test
kernel has zImage sha256
`4c336e8bb1567ae32280eca08f9b86449e32586ed65e8be2a850652494c722de`;
`devices/classic/boot/android-rpmtest7.json` adds `q20_smp=hotplug` and
`q20_exact=on` (and drops `q20_bl=on` to stay within the 1004-byte
command line, length 995).  With `q20_smp=hotplug` CPU1 is a possible CPU
and can be taken offline during suspend through the Linux hotplug path,
which runs `msm_pm_power_collapse(false)` with `msm_spm_pc_rpm` on CPU1
before CPU0 enters its suspend collapse.  It builds to
`/tmp/android-bundle-rpmtest7/boot.bundle.filled` (sha256
`cdcc0df629abc3ee3769439183e86fc4252255547fb00274756279d64844d090`).

The `q20_smp=hotplug` path starts CPU1 at boot through the loader release
stub, lets `disable_nonboot_cpus()` take CPU1 down, and CPU1's
`platform_cpu_die()` reaches `msm_pm_cpu_enter_lowpower(1)` ->
`msm_pm_power_collapse(false)` with the same `q20_spm_pc_rpm` sequence
bytes now confirmed in SAW1 (live BB10 SAW1 sequence memory is identical
to SAW0's).  CPU1's TZ warmboot address is registered because
`num_possible_cpus() == 2`; its offline vector is
`msm_secondary_startup` and its SPM PMIC data is refreshed from SAW1 by
patch 0197.  A limitation to keep in mind: if CPU1 wakes through
TrustZone after an offline collapse, `msm_secondary_startup` enters the
hotplug pen loop until released; CPU0's resume result is still the first
thing to read from the next RAM console.

## QNX disassembly recheck after the 0194 RAM console

Re-reading the QNX symbols with the symbol table fully parsed (the earlier
dump stopped at the imported symbols) confirms the low-level pieces:

* `HAL_spm_UpdateActiveVoltageLevel` reads SAW2 offset `0x14` low byte through
  `HAL_spm_GetVctl`, then `HAL_spm_ConfigPMICData0/1` rewrite offsets `0x28`
  and `0x2c` using the old word's `0xff00ff00` bits, `0x00600000`, the PMIC
  voltage-code byte and `(sts & 0x3f)`.  That is exactly patch 0193/0194.
  Linux's `saw0 sts 000000a4` is the live PMIC_STS byte at the time of the
  test (the active voltage code), not a misread register.
* `rpmsleep_SetTimedTrigger(0, delta)` calls `rpmsleep_put_sleep(2, 8,
  {0, delta})`.  Resource 2 is the RPM timed-trigger resource (hardware words
  `TRIGGER_TIMED_TO` and `TRIGGER_TIMED_SCLK_COUNT`, Linux logical IDs 24 and
  26); the absolute variant only sets bit 31 in word 0 and is not used by the
  captured CPU0 mode.  So the timer words are right.
* The mode functions put only the captured resources in the sleep buffer:
  `rpm.handshake` queues selector 1 invalidation (12 bytes) and resource 2
  timer; `vdd_dig_svs` queues selectors `0x3d` LDO24 and `0x20` SMPS3;
  `afab` queues selectors 8 and `0x10`; `rpm_batch.send_handshake` queues
  selector 9 and calls `rpmsleep_end`.  No RPM_CTL or LDO25 word exists in
  that path.
* QNX's `swfi_core0` flushes the D-cache by set/way and calls the bare
  `smc #0` with `r0 = 0x00402000`.  Unlike Linux's
  `msm_pm_l2x0_power_collapse()`, it does not call `l2cc_suspend()` to disable
  the PL310 before the SMC; that is one host-side difference to examine.


## Warmboot address, PXO and exact-sequence switch

Further host checks on the released QNX symbols close the remaining
questions from the 0194 RAM console:

* **Warmboot address:** `pwrMgrUtils_init()` calls
  `createWarmbootPagetable()`, then for each core (r6 = 0/1) builds an
  `SCM_BOOT_ADDR` command with `set_cpu_start_addr(flags, warmbootAddrPhys)`:
  flags `0x04` for CPU0 and `0x02` for CPU1.  `warmbootAddrPhys` is filled by
  `mem_offset64()` from the virtual address of `pwrMgrUtils_wakeup_asm`
  (`0x15414` in the library, physical `0x810a5414`), so QNX registers the
  **physical code entry**, not the IMEM descriptor.  `set_cpu_start_addr`
  fills a 24-byte SCM command with id `0x401` (service 1, command 1), flags
  and address, and `pwrMgrUtils_smc_exec_asm` issues `smc #0` with r0=1, r1=sp,
  r2=the command pointer.  The page tables and descriptor in IMEM at
  `0x2a03fb00`/`0x2a03fb80` are only for QNX's wakeup code after TrustZone
  jumps to `0x810a5414`.  Linux's `msm_pm_tz_boot_init()` registers
  `virt_to_phys(msm_pm_boot_entry)` with `scm_set_boot_addr()` per CPU, which
  is the same model; with `q20_smp=off` CPU0 gets `0x04`.  Linux's own
  `msm_pm_boot_entry` restores its page table from `msm_pm_pc_pgd` and
  `msm_pm_boot_vector`, so no IMEM table is needed.
* **RPM selector table:** the `ResourceOffsetTable` in the 8960 power manager
  has selector `0x20` (SMPS3) at byte offset `0x1e4` (hardware word 121) and
  selector `0x3d` (LDO24) at `0x2cc` (hardware word 179), identical to the
  Linux `rpm-8960.h` hardware IDs and target map.  The standalone
  `rpmsleep_asic_8x30.so` table is for a different target layout; BB10's
  Classic loads the table in `powermgr_asic_8960.so`.
* **PXO:** BB10's invalidation mask (`fffefcff`) clears selector 6 and none
  of the CPU0-mode LPRs puts a PXO word in the sleep request.  Linux's
  level-5 quiet path instead adds PXO=1 (`reg 35`).  Since selector 6 is in
  the invalidation mask, an absent vote leaves PXO in its active state;
  this is a request difference even if the likely voltage effect is small.
* **PL310/L2 flush:** `CONFIG_CACHE_L2X0` is not set in the Q20
  configuration, so the `l2cc_suspend()`/`l2cc_resume()` branch is compiled
  out and those calls are inert in the tested kernel; the L2CC-disabling
  difference is therefore moot for this build.  What the tested kernel does
  is the `v7_flush_dcache_all()` loop in `msm_pm_collapse()`, driven by
  CLIDR/CCSIDR and covering all reported cache levels.  QNX's
  `pwrMgrUtils_cache_flush_and_SWFI_asm` performs its CP15 `c7,c14,2`
  clean-invalidate loop with the Krait L2 geometry (8 ways x 1024 sets)
  when the second core enters, so both sides clean/invalidate the L2
  before the SMC and leave the L2 controller programming unchanged.  The
  `q20_exact` L2CC condition is harmless but has no effect under the
  current defconfig.

Patch 0195 adds one switch, `q20_exact=on`, which removes both remaining
request/PL310 differences for a test: it skips
`l2cc_suspend()`/`l2cc_resume()` and omits the PXO word from the RPM sleep
request.  Patch 0196 makes `q20_exact=on` also write the SPM sequence start
address before setting SPM_CTL enable, matching QNX's
`spm_set_low_power_mode()` then `spm_enable()` order for both CPU and L2.
The test kernel with 196 patches has zImage sha256
`53f53c29be73dba621835c3770d2a355ab7f96d8a0cdb6844f734e81cfd591b1`; the
configuration `devices/classic/boot/android-rpmtest6.json` adds
`q20_exact=on` (cmdline length 1001) and builds to
`/tmp/android-bundle-rpmtest6/boot.bundle.filled` (sha256
`9b442204c8389b827d30d645fc2620ee10c41200cf551276b49b3a4e44e34862`).

## Remaining host-side hypotheses after 0194

The 0194 run stopped returning and was reset by WDT0, so the next questions
are still testable on the host:

* **CPU1 state (host check done):** `pwrMgrUtils_sleep()` calls
  `sleep_perform_lpm()` per core; `sleep_perform_lpm()` indexes the per-core
  state with `Core_GetCurrCoreID()` and selects that core's own LPR list.
  QNX has no cross-core wait inside the CPU0 suspend LPR sequence itself.
  The Classic is configured with `sleep_num_cores = 2`, and BB10's CPU1 idle
  LPR (`cpu_vdd1.power_collapse_rpmhs`) has already put CPU1 into SPM/RPM
  power collapse while CPU0 is online (SAW1's PMIC data was updated).  In
  our test CPU1 is instead parked in the loader's WFE stub (`q20_smp=off`)
  and has never run its SPM sequence or notified RPM.  The RPM firmware
  was not available on the host when this was written (it was later
  dumped; see "The Classic's RPM firmware image" below), so whether RPM
  will grant/arm CPU0's sleep while CPU1 is in that stub could not be
  proved host-side; it remains the first runtime difference to
  eliminate.  A live pull of BB10
  `/dev/pdbg/powerman/ulog/Sleep_Statistics` shows CPU1's idle mode has 279
  entries while CPU0's suspend-mode counters are 0 on a fresh BB10 boot,
  confirming CPU1 normally lives collapsed; the RPM firmware was not
  present on the host then, so the host could not settle whether the
  parked-WFE state is accepted.  (The later dump makes this check
  possible.)
* **MPM (host check done):** QNX calls `mpmint_init()` once from
  `sleep_init()` at boot, and the captured CPU0 mode contains no `mpm_*`
  LPR (`mpm_lpr_init` is an empty `bx lr`).  Linux level 5 has
  `msm_rpmrs_use_mpm()` false and likewise does not rewrite the MPM wakeset
  at suspend.  The RPM APCC interrupts are in `bypassed_apps_irqs` in
  `devices-8960.c`, so the RPM timer wake does not use an MPM pin.  The
  broader live BB10 MPM GPIO mask does not look like the missing timer path.
* **PL310 (host check done):** QNX's `l2_cache.no_retention` only programs
  the L2 SPM (`spm_set_low_power_mode(9, 2)`, `spm_enable(2, 1)`) and
  `swfi_core0` only flushes the D-cache and takes the bare SMC.  Linux
  additionally calls `l2cc_suspend()`, which runs `__l2x0_flush_all()`,
  writes zero to `L2X0_CTRL`, and `l2cc_resume()` restores it.  This is a
  real code difference from BB10; an exact-order test can skip
  `l2cc_suspend()` on the Q20 suspend path.

## The last on-device result before this note

The last l6 test before these patches had `q20_rpm_levels=6` and a 20 s
override.  The RPM timer words were

```
reg 24: 0x00000000
reg 26: 0x000a000c       (20 s at the measured 32.78 kHz)
```

and the uptime gap was 0.18 s (`408.73` to `408.91`), with MPM pending 0.
The same kernel with a 10 s override returned in about 0.4 s.  The wake time
does not follow the RPM timer, so that result is an immediate wake or a
TrustZone abort, not a timer wake.

After patch 0194 and the prepared bundle below were installed, the 10 s
diagnostic test was run at 21:47.  The shell command detached, USB dropped
one second later and the phone did not re-enumerate on Android; it later
returned to BB10, consistent with the WDT0 bite.  The RAM console pulled
afterward shows:

* `PM: suspend entry`, `msm_pm_enter: power collapse`, the 10 s RPM timer
  (`reg 26: 0x50006` = 327686 ticks) and the combined sleep request;
* before the SMC: `gic pend 02020000/00008240 en 00000000/00780000`,
  `mpm req 02000000 status 00000000`, `saw0 sts 000000a4 pmic 006000a4
  00000024`;
* `CPU0: msm_pm_power_collapse: idle 0`, `pre power down`,
  `notify_rpm 1`, then the final `q20: diag update` line.

There is no `q20: diag after-sc` line and no return from the SMC, so this
run did **not** abort immediately like the earlier 0.18 s l6 return; the AP
entered collapse and was not woken by the RPM timer before WDT0 reset it.
The pending GIC bank has only IRQ 38/41/47 bits (not the enabled RPM IRQs
51, 52, 53, 54), so it does not by itself explain an immediate wake.

## Prepared diagnostic test

The exact single request is in patch 0191
(`ARM: msm: Q20: send BB10's sleep set as one RPM request`).  Patch 0192
(`ARM: msm: Q20: log the GIC, RPM and MPM state around the suspend SMC`)
adds the `q20_diag=on` read-only logging.  Patch 0193
(`ARM: msm: Q20: refresh SAW0 PMIC data from STS and allow L2-only-first
order`) adds the PMIC refresh and `q20_l2first`.  The test configuration is
`devices/classic/boot/android-rpmtest5.json`:

```
q20_rpm_levels=5 q20_rpm_mem=24 q20_l2first=on q20_tzpc=bare
q20_fabsleep=on q20_rpminv=on q20_railfix=on q20_diag=on q20_tzdiag=on
```

It builds to `/tmp/android-bundle-rpmtest5/boot.bundle.filled` (sha256
`c9ea4780f46c4b2ec7401178627fc7e35deaa84c8cf547b58765ddb830b93f43` before the
0194 rebuild; the 0194 bundle was rebuilt and installed for the 21:47 run).
The single test should set `sleep_time_override` to 10 s and then 20 s; if either returns
in about the requested time, the timer path works.  If it returns immediately,
the `q20: diag before-sc` line names the pending GIC/RPM/MPM bits and the
SAW0 `STS`/PMIC words.  If it hangs, the WDT0 bite returns to BB10 and the
RAM console still has the same `before-sc` line.  The TZ CPU0 record can then
be read from Android after a return, or from BB10 if the test reset.

The next phone test should combine the exact single RPM request, LDO24 950 mV,
`q20_rpm_levels=5`, `q20_tzpc=bare`, and the diagnostic reads above.  That is
one boot to answer both "does the exact BB10 sleep set work" and "what woke
the AP when it did not".

## Live BB10 suspend and the exact sleep set (2026-12-15)

The power-key test with the charger connected did not enter CPU0 power
collapse: RPM `apss num_shutdowns` stayed 0 and the RPM log had only CPU1
idle shutdown/bringup.  A real reference suspend was obtained by unplugging
the USB cable, waiting 20 s, and plugging it back in (the phone did not wake
from the replug; a power-key press woke it).  The preserved logs then showed:

* RPM `apss num_shutdowns 18` and `xo shutdown` enter count 1, 33 ms.
* `Sleep_Info_c0` contains the real CPU0 solve.  The long-suspend mode chosen
  was
  `spm_core0.handshake_with_rpm + rpm.handshake + pxo.shutdown +
  mpm_warmup.slow_warmup + vdd_dig_svs.svs_min_level +
  l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake +
  cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse`.
  This is the full mode, not the shorter CPU0 string used for the first
  Linux match: it includes `pxo.shutdown` and `mpm_warmup.slow_warmup`.

The RPM request page at `0x108600` retained the sleep set QNX actually sent:

```
Inval 0xfffefcff/ffffffff/ffffffff
timer word 17 = 0x000005c8          (1480 ticks; the 33 ms suspend)
word 27 Apps Fabric Clock    = 0x00006978
word 28 System Fabric Clock  = 0x0001eb86
word 30 Daytona Fabric Clock = 0x0000fa00
word 34 EBI1 Clock           = 0 (not present)
Apps Fabric Arbitration      = 0x001e001e, 0x1f000000, 0x00001f00
                               at indices 0, 4, 8
System Fabric Arbitration    = 0x001e001e, 0x1f000000, 0x00001f00
                               at indices 0, 6, 14
S1  0x0092b128 / 0x069323e8
S3  0x0088339c / 0x04800401
LDO24 0x008b71b0 / 0x00000401
```

The timer word is in 32.768 kHz ticks and the live value corresponds to the
short 33 ms suspend, so the RPM timer unit is not a 1 MHz or absolute-target
mystery.  The 547 s request that hung until the watchdog is consistent with a
normal future timer, not an immediate one.

The Linux request differed in more than the timer: it did not vote S1/S2,
sent Apps/System/EBI1 fabric clocks as 0 instead of QNX's live values, did
not send the fabric arbitration words, and forced SMPS3/LDO24 to 950 mV
instead of the live 0x88339c/0x8b71b0 values.  Patch 0201 adds the live BB10
set as the runtime `q20_bb10set` module parameter.  The next Android boot
compares the exact set with the older set in the same boot; this is the
remaining test for the early-wake problem.


## BB10 PMIC interrupt permission and the MPM USB wake source (2026-12-15)

Disassembling the BB10 PMIC libraries (`pmic_89xx.so`, `libpmic_lib.so`,
`libpmic_drv.so`) with REA explains why Linux's polled power-key driver saw
the key press in the PMIC real-time status but the PMIC interrupt line never
asserted:

* `PmicObjects::Application::PWRKEYAPP::PWRKEYAPP` gets its configuration
  from `AppsSettingsRegisters::PWRKEYAPPSpecificConfig` (`pmic_89xx.so`,
  file offset / address `0x7f2f0`): press IRQ 51 (block 6 bit 3), release
  IRQ 50 (block 6 bit 2), trigger type 2, domain 2, delay 200.
* `Interrupts_PMIC4::ConfigIRQ` (`0x5ec02`) selects the block in **0x1AC**
  (`CHG_BLOCK_SELECT` in the Linux charger driver), sets the IRQ's bit in
  **0x1A6** (`IRQ_BIT_PERM_USR`) for the Apps domain (`domain != 0`),
  selects the block in **0x1C0** (`IRQ_BLOCK_SEL`) and then writes
  **0x1C2** (`IRQ_CONFIG`).  The Apps register table in
  `INTERRUPTRegConfig` starts with `0x1BB` (root), `0x1C0` (block select),
  `0x1C2` (config), `0x1BC..0x1BF` (master status), `0x1C1` (IT status),
  `0x1C3` (RT status) and `0x1A6` (permission).
* Linux `drivers/power/pm8921-charger.c` names the same pair
  (`CHG_BLOCK_SELECT 0x1AC`, `IRQ_BIT_PERM_USR 0x1A6`) and writes a bit to
  `0x1A6` after selecting its block.  Patch 0206 writes the power-key
  permission bit and logs the old/new byte; on the phone the permission
  byte was already `0xff`, so patch 0206 is a harmless diagnostic, not the
  wake fix.  The PMIC line does latch low on a key press (confirmed in G18
  and G21).

Also, `msm_mpm_irqs_m2a[25] = USB1_HS_IRQ` in `devices-8960.c`.  The
`q20_wake=mpm` request word observed at suspend (`0x02000020`) contains
MPM pin 25 as well as pin 5 because `msm_otg_suspend()` calls
`enable_irq_wake(motg->irq)` when `vbus=0` lets `msm_otg` suspend.  With
the USB cable attached for the serial console, USB PHY events on pin 25
can therefore end a deep suspend early; that is independent of the PMIC
power-key pin 5.

## BB10 MPM wake lifecycle and the fix in patch 0208 (2026-12-15)

REA analysis of the BB10 power manager (`libamss_asic_8960.so`,
`powermgr_asic_8960.so`, `gpio_drv_asic_AF.so`, `libpmic_drv.so` and
`libhwio-msm8960.so`, with the extra rootfs libraries extracted read-only
from `bb10wireless`) shows that the remaining difference is when MPM is
armed and whether its enable mask is cleared:

* **Arming happens at PMIC/GPIO setup.**  `libpmic_drv.so`
  `configUsrIrqGpio()` loads `gpio_drv_asic_AF.so` and calls the GPIO
  service for GPIO 104 (`0x68`): `gpiolib_set_config(handle, 0x68, ...)`
  and then `gpiolib_set_interrupt_cfg(handle, 0x68, 2, 0)`.  Trigger type 2
  is level-low.  The GPIO driver (`gpio_drv_asic_AF.so`) loads
  `libamss_asic_8960.so` and calls `gpioint_set_cfg`; its
  `gpioint_set_cfg` (`0x4c6e0`) invokes `gpioint_mapMPMWakeup` (`0x4c6ac`,
  pointer stored at `0x5e5d0`).  For trigger type 2 that maps to
  `(detect=0, polarity=0)` and calls `mpmint_config_gpio_wakeup(104, 0, 0)`,
  which calls `HAL_mpmint_SetTrigger(5, 0)` and `HAL_mpmint_Enable(5)`.
  Each writes the RPM MPM request page and sends the APCS notification
  (`APCS_GCC+8 = 2`).  This is the same pin mapping and trigger that the
  earlier live BB10 page showed.
* **Init.** `libamss_asic_8960.so`'s full `mpmint_init` calls
  `HAL_mpmint_Init`, which sets all trigger bits, runs `All_Disable`,
  `All_Clear`, and attaches a no-op stub to IRQ 52.  The `pmic_service`
  path calls this `mpmint_init` before configuring GPIO 104, and then the
  GPIO setup above re-enables pin 5.
* **No disable or pre-suspend clear.**  BB10's suspend path is
  `qnpPowerMgr_sleep` -> `pwrMgrUtils_sleep` -> `sleep_perform_lpm` ->
  LPRs including `rpm.handshake` and `rpm_batch.send_handshake`.  None of
  these call an MPM function, write the MPM request page, or send an APCS
  MPM notification.  `HAL_mpmint_Disable` is only used when a GPIO
  interrupt is disabled, not at suspend or resume.  BB10 does not write
  `CLEAR` before suspend.
* **No enable clear after wake.**  `HAL_mpmint_All_Clear` (used at init
  and, if called, by `mpmint_trigger_interrupts`) writes only the clear
  register and sends an APCS notification; it never clears the enable mask.
  `mpmint_trigger_interrupts` and `mpmint_update_wakeup_interrupts` have
  no callers in the shipped base/proc_boot binaries (they are exported but
  unused on this path), so normal suspend/resume leaves the enable bits set
  exactly as they were when PMIC/GPIO setup armed them.
* **Notification order.**  The MPM request page and APCS notification are
  made long before the RPM sleep handshake, during PMIC/GPIO setup, and
  remain in force across subsequent suspends.  There is no MPM notification
  after `rpm.handshake` or `rpm_batch.send_handshake`.

Linux did the opposite: `msm_mpm_set()` wrote ENABLE, DETECT, POLARITY and
`CLEAR=0xffffffff` only after `msm_rpmrs_flush_buffer()` had sent and been
acknowledged for the RPM sleep set; `msm_mpm_clear()` after every wake wrote
`ENABLE=0` and notified RPM again.  Thus RPM saw the MPM pin disabled at the
sleep handshake, and the last-moment re-enable after the sleep set was too
late; the timer wake still worked because the timer is part of the RPM sleep
vote itself.  This explains why the PMIC line could stay low through a
suspend (G19/G20) or be pressed during suspend (G21) while MPM pending was
always 0.

Patch 0207 added the runtime MPM experiment switches and full MPM request
diagnostics used to test this.  Patch 0208 implements the BB10 lifecycle:

* do not write `CLEAR` while arming (default `q20_clear` skips it);
* `msm_mpm_clear()` clears pending bits but leaves `ENABLE` set after wake;
* send the MPM request before `msm_rpmrs_flush_buffer()` in both suspend
  paths (`q20_mpmfirst` defaults to on);
* arm the MPM wake request once from `q20_suspend_levels_init()` while RPM
  is awake.

`libpmic_drv.so: pmic_interrupt_thread()` (`0x128c4`) calls
`gpiolib_get_interrupt_cfg()` and then `InterruptAttachEvent(irq, ...)`
(which enables/unmasks the GIC direct-connect IRQ) after
`configUsrIrqGpio()` has already armed MPM pin 5.  Thus BB10's MPM arming
does not wait for the GIC IRQ to be attached; Linux does not need to
request GPIO 104's direct-connect IRQ just to arm MPM.

Patch 0208 has been built and passed the static checks:

* `q20_android_test_defconfig` zImage (at patch 0208):
  `88676d0b8e7822a858f94ccad9692529898626698ea25aba3487ab5e7efd45ad`
* `check-image.py --android --test`: 0 FAIL, 0 WARN
* `check-android-config.py --test`: 0 required/forbidden failures

It has not been run on the phone yet; this note records the firmware
analysis, the code change, and the host-side build/check results.

## Host gaps closed before the next phone test (patches 0209-0212)

The follow-up host audit found several issues that would have invalidated the
next test even with patch 0208 in place:

* **Release kernel did not contain the deep path.**  Patch 0182 added
  `CONFIG_Q20_SUSPEND=y` to `q20_android_defconfig`, but Kconfig still had
  `depends on INITRAMFS_SOURCE="/src/q20-initramfs-test/initramfs.list"`, so
  oldconfig silently dropped it; the release kernel built neither
  `board-q20-suspend.c` nor the deep branches in `pm-8x60.c`/`mpm.c`.  Patch
  0209 allows either Android initramfs (keeping it hidden from `q20_defconfig`).
  `check-image.py --android` now reviews the deep code for both Android
  profiles, and `check-android-config.py` checks `CONFIG_Q20_SUSPEND=y`.
* **PMIC/MPM initial ordering and stale pending.**  `q20_suspend_levels_init`
  ran as a plain `late_initcall`, while the input driver's PMIC latch clear ran
  asynchronously in its first poll.  Patch 0209 makes
  `q20_kbd_pmic_irq_init()` run synchronously in `q20_kbd_init()`, moves the Q20
  level/MPM init to `late_initcall_sync` (after all late initcalls), and calls
  the newly exported `msm_mpm_clear()` once after arming.  That clear writes
  pending status only and sends the APCS notification, leaving the ENABLE mask
  set.  This matches BB10's `HAL_mpmint_All_Clear` before/around GPIO setup and
  removes any stale pending bit before the first suspend.
* **Power-key release during resume.**  The polled keyboard driver read only
  the real-time status 0x1C3; a short press that wakes the AP and is released
  before the first post-resume poll would leave RT bit 3 = 0 and drop the
  `KEY_POWER` event, so Android would not wake the display.  Patch 0209 reads
  block 6's latched interrupt status (0x1C1) before clearing it and ORs bit 3
  into the reported status, producing one down then up event even for a short
  wake press.
* **Defaults and cold-boot cmdline length.**  The working G4/G5 settings were
  all command-line words, too long for the 1024-byte ARM `COMMAND_LINE_SIZE`
  together with the Android drivers.  Patch 0210 makes the proven settings the
  deep-path defaults (`rpm_mem=24`, `rpm_levels=7`, `pc=suspend`, `wake=mpm`,
  `cpupm=on`, `tzpc=bare`, `l2first`, `fabsleep`, `rpminv`, `railfix`,
  `bb10set=1`, `cpu1rpm=10`, `waitcpu1=2000`), keeps every switch as an
  override, and gates the CPU1 RPM/wait defaults on `q20_suspend_deep` so they
  cannot affect a non-deep boot.  The clean eMMC candidate
  `android-suspend-final-emmc.json` is 860 bytes; `android-rpmtest22.json`
  adds `q20_bl=on`.
* **Minimal build regression.**  With `CONFIG_Q20_SUSPEND` off,
  `rpm_resources.c` had an unused `flush_buffer_free` label (a `-Werror`
  failure); patch 0212 frees the request directly on the error path and removes
  the label.
* **Host checks/configs.**  `make-atags.py` now validates `q20_suspend`
  against `Q20_SUSPEND` for `deep`/`survey`, knows `q20_cpu1rpm`,
  `q20_waitcpu1`, `q20mpmfirst`, `q20_modem_allow` and the
  `board_q20_suspend.`/`mpm.`/`pm_8x60.`/`rpm_resources.`/`spm_v2.` parameter
  prefixes; the loader bundle test was updated for those prefixes.  The
  installed dev release6 image was checked on the host: its vendor
  `init.classic.rc` honours `androidboot.q20.suspend=allow` and
  `androidboot.q20.pwrkey=sleep`, registers `/sys/class/leds/lcd-backlight`
  permissions, and the system image has `SystemSuspend` (autosuspend is coupled
  to display off because `config_powerDecoupleAutoSuspendModeFromDisplay=false`)
  and the lights HAL.  `q20_bl=on` is therefore in `android-rpmtest22.json` so
  the normal screen-off path actually blanks the backlight.

Final host build/check state at patch 0211/0212 (all checks pass):

| Defconfig | zImage sha256 | Size |
|---|---|---:|
| `q20_android_test_defconfig` | `324738aab2462cf7eaadbcd7855f0dad89aafed8b85068969d158d0ac61dfe7f` | 4,429,256 |
| `q20_android_defconfig` | `38076aa67f31236ed520c36989c611d4d7b091488506d2577e3a05f24c212fe3` | 3,400,576 |
| `q20_defconfig` | `d25315fe247f7fc16c41e418ffbda625cb95310a7550a9cd92542d8edcbf41b6` | 2,800,056 |

`check-image.py` gives 0 FAIL / 0 WARN for the test, release and minimal
profiles; `check-android-config.py` gives 0 required/forbidden failures for
both Android profiles; `kernel-series.sh` confirms 212 patches and tree
`89808ac847d067b87133af8a9b707c3a6b834c1a`; `make-atags.py selftest` passes
267 items and the loader bundle test passes 17/17.

### Watchdog/suspend evidence checked on the host

A REA scan of `powermgr_asic_8960.so` finds no TFT-watchdog or TrustZone
secure-watchdog calls in the suspend path; it only imports
`storeWatchDogTimerRegs`/`restoreWatchDogTimerRegs` used by
`pwrMgrUtils_AppsShutdown` (the AP watchdog save/restore).  Thus the host still
cannot prove how the TFT watchdog (53 s) and TZ secure watchdog (~600 s) are
paused across a true BB10 deep sleep; Linux tests keep `q20_tft=off` and stay
below 600 s until the phone test can confirm long-suspend behavior.

## G23 on the phone: MPM pin 5 does not wake the AP (2026-12-15)

Repeated suspend/resume cycles with the test kernel of patches 0001-0214
confirm that the deep sleep itself works: the MPM counter at 0x00200024
gives the requested wall time for a timer (5.13 s for 5 s, 15.2-15.9 s
for 15 s, 31 s for 30 s) and CPU1 is back online after every resume.  The
same boot swept the RPM level with the new runtime cap (`q20_rpm_levels_now`,
patch 0214): levels 7, 6, 5 and 4 (PXO off/off/on/on) all slept the full
timer.  A power key press during the sleep never ended it early.

What was tried for the key wake (a 15 s fallback timer in every cycle, the
press made after a cue while the AP was asleep):

* all four MPM detect/polarity combinations for pin 5
  (level low, falling, rising, level high), enable mask pin 5 only;
* BB10's exact captured MPM request words (enable 0x600102a0/0x00416492,
  detect 0x9ffffd5f/0x01bfbfef, polarity 0xfffefddf/0xfffebbed), written
  by the kernel and left in place with `q20_skip=1`;
* the GPIO 104 pad driven low from the AP (TLMM output) with every MPM
  pin enabled as level-low, at RPM level 7; and the same with BB10's
  words.

Every cycle woke on the timer; `msm_mpm_exit_sleep: pending.0` was 0 each
time, and the RPM acknowledge page mirrored each request (for example
enable 0x02000020, detect 0).  So the AP's MPM requests reach the RPM, but
the MPM never records the PMIC IRQ input, not even as a static level.

Things that are not the cause:

* the press: the PMIC latch reports it after the wake (`key 116 down/up`),
  and GPIO 104 reads low while the keypad poll is off;
* the AP-side GPIO path: with the pad driven low, the TLMM
  direct-connect slot 2 (GPIO 104, apps, active low - BB10's own setting)
  asserts GIC IRQ 38;
- the MPM block registers: 0x00200000-0x0020003c read the same under
  BB10 and Android (only the free-running counter differs);
* PXO and the RPM sleep level (above), and Android's autosuspend (manual
  `mem` was used as well).

The remaining difference is outside the AP's request page: the RPM
firmware's MPM/wake handling or the board's MPM input mapping.  BB10's
long-suspend mode also has `mpm_warmup.slow_warmup`, which Linux does not
implement.  Verifying either needs the RPM firmware itself (later dumped
to `.q20work/rpm/classic-rpm.bin`; see "The Classic's RPM firmware image"
below) or a BB10-side experiment that identifies the real MPM input of
the PMIC IRQ.

## REA study of the MPM HAL (2026-12-15, Classic's own libraries)

The three libraries were copied read-only from the rooted Classic
`BLACKBERRY-C1A2` (`/proc/boot/libamss_asic_8960.so`,
`powermgr_asic_8960.so`, `gpio_drv_asic_AF.so`).  Their SHA-256 equals the
copies in `research/ifs_root`, so the earlier study used the Classic's
build:

| file | sha256 |
|---|---|
| `libamss_asic_8960.so` | `4fc9a015419e8211...` |
| `powermgr_asic_8960.so` | `6ad5c78f3a269e77...` |
| `gpio_drv_asic_AF.so` | `2440db4005f6832b...` |

Findings (Ghidra through REA, provider `ghidra`):

* **GPIO 104 is MPM pin 5.**  `gpioint_mapMPMWakeup` passes the GPIO number
  to `mpmint_config_gpio_wakeup`, which calls `HAL_mpmint_IsGpioSupported`.
  That function scans a 64-entry table reached through the pointer at
  `0x5ef48` (the table is at `0x68720`); entry offset +4 is the GPIO number
  and the entry index is the MPM pin.  Entry 5 is `68 2a` = GPIO 104.  The
  table is the same one documented in the CAF `msm_mpm_irqs_m2a` table of
  `devices-8960.c` (pin 5 = `MSM_GPIO_TO_INT(104)`).
* **Trigger encoding.**  `FUN_0003f768(detect, polarity)` returns 0 for
  level-low, 1 for level-high, 2 for falling edge, 3 for rising edge.
  `gpioint_mapMPMWakeup` with the PMIC's trigger type 2 gives (0,0) =
  level-low.  `HAL_mpmint_SetTrigger` writes the value into the table entry
  and `HAL_mpmint_Enable` sets the enable bit.
* **Register layout is Linux's.**  `HAL_mpmint_InitializeRegisterLayout(base)`
  sets enable `base+0x9d8`, detect `base+0x9e0`, polarity `base+0x9e8`,
  clear `base+0x9f0` and pending `base+0xdf8`; `vmpm_send_interrupt` writes
  2 to APCS GCC + 8.  `HAL_mpmint_Mask_Enable/Disable/Clear` are only indexed
  writes to those same enable/clear words.  So the Linux driver
  (`mpm.c`) programs exactly the registers and values BB10 does.
* **MPM hardware registers match.**  0x00200000-0x0020003c (the MPM block:
  `MSM8960_RPM_MPM_PHYS = 0x00200000`, the counter at +0x24) read the same
  under BB10 and Android, except the free-running counter.
* **QNX's RPM handshake.**  `rpmsleep_end` copies the 0x308-byte sleep set
  to RPM + 0x600, writes 0x80000 to RPM + 0x284, sends the message
  interrupt, polls RPM + 0x204 bit 12, then writes 0x284 again.  This is
  the `rpmsleepbit` sequence of patch 0203.  When it was enabled on the
  phone this round, the suspend never returned and the phone was only
  recovered by the TrustZone watchdog, so that switch needs more work
  before it is used again.
* **`mpm_warmup.slow_warmup`** appears in BB10's long-suspend mode strings
  next to `pxo.shutdown` (powermgr).  It calls `HAL_mpm_SetXOWarmup`, whose
  implementation is not in the OS image (only imported stubs are), like the
  rest of the `HAL_mpm_*` family.

**Correction (2026-12-16): the RPM firmware image was obtained.**  It is
AP-readable at SRAM `0x20000..0x41500` and was dumped as
`classic-rpm.bin` (136,448 B, sha256
`fc4a3921e471e6786672c6a7ba8496d3f7846cf2c19dddbba4292ef3b289cb2a`);
see "The Classic's RPM firmware image" at the end of this file.  The
earlier assumption that the code had to come from the QNX package,
`boot0`/`boot1` or a hidden `uda0` region was wrong.

## Hunting the RPM firmware image (2026-12-15)

The RPM firmware runs on the RPM core and is not in the BB10 OS image, so
the autoloader (`Z30_10.3.03.3216_STA100-1-2-3-4-5-6.exe`, PE32, 3 GB) and
the phone's flash were searched for it.

**QCFM V2 container (from the autoloader's own validator, `FUN_00425ec0`
at 0x425ec0, REA on Ghidra).**  This is how BB10's signed payloads are
laid out; the old `qcfm_parse.py` only knew the V1 form:

* Main header, 0x20 bytes at the payload start: magic `mfcq`
  (`0x7163666d`), version at +8, header length at +0x10, flags at +0x18.
* V2 main header at payload + flags, 0x1c bytes: magic `mfcq`, version at
  +8 (major in the high half), chunk-list offset at +0xc, chunk count at
  +0x10.
* Chunk header, 0x2c bytes: magic `qcfp` (`0x71636670`), version at +4,
  stride at +8, run-record offset at +0x10, run-record count at +0x14,
  hardware-variant offset/count at +0x18/+0x1c, block size at +0x28.
* Run record, 0x10 bytes: magic `qcrr` (`0x71637272`), stride at +4,
  block count at +0xc.  A run record describes `block size * blocks`
  bytes; the data of all runs follows the header area contiguously (the
  flasher streams it).

**What the OS package holds.**  The container at 0x8D2F0C has five chunks:
the 11,010,048-byte OS `.ifs`, the 402,849,792-byte `.rcfs`, a 64 KiB hash,
a 64 KiB QNX boot loader and a 2.42 GiB disk image.  The `.ifs` itself is
a 654,020-byte **TrustZone firmware image** (QSEE/tzbsp strings) followed
by the QNX startup header and the compressed QNX image filesystem.

**Where the RPM image is not.**
* boot0: a GPT with only SBL1 and SBL2; boot1 is empty.
* uda0: the RIM partition table names nvram, cal_work, cal_backup,
  dmi_mbr/sig/fsys, os_mbr/sig, system, os_fsys, radio_mbr/sig/fsys, user -
  no RPM, TZ or APPSBL partition.
* The OS `.ifs` and `.rcfs`: no RPM image.  The ThreadX-looking strings in
  the `.ifs` (v_threadx, RX WAKEUP, ...) turned out to be literal fragments
  of ordinary QNX binaries inside the compressed stream, not a firmware
  blob; the decompressed filesystem has none of the RPM strings.
* AP-visible SRAM `0x00100000-0x0010bfff` reads zero except the RPM
  message RAM at `0x00108000`.  That scan did not cover the RPM code
  region at `0x00020000`, which was found later (see "The Classic's RPM
  firmware image" below).

**Correction (2026-12-16).**  The RPM code is AP-readable at
`0x00020000..0x00041500` and was subsequently dumped as
`classic-rpm.bin` (see "The Classic's RPM firmware image" below).  The
AP-side request page is fully matched; the RPM's own MPM configuration
was the part still to analyze.

## BB10's live RPM and MPM state through pdbg (2026-12-15)

With root access on a Classic, `/dev/pdbg/powerman/` exposes the working
reference directly (read-only pulls from `bb10wireless`
(BLACKBERRY-C1A2) and `bb10root` (BLACKBERRY-976E)):

* `mpm/irqs` lists every MPM pin with its function name, enable, status,
  trigger and polarity.  Pin 5 is `PM8921 user irq (gpio 104)`, enabled,
  trigger 0 (level), polarity 0 (low) - the same configuration the Linux
  driver writes.  Other enabled pins: 0 (timetick), 7 and 8 (PM8018),
  9-15 (UARTs), 32, 53 and 54.
* `mpm/timetick` is the MPM counter; `mpm/cxo_off` read 0.
* `rpm/version` is `rpm version 1.1.35909`.
* `rpm/sleep_stats` counts the rpm sleep modes.  On the C1A2 after hours
  of use: `xo shutdown` 6100 entries / 430 s, `vdd min` 293771 /
  79,751 s, uptime 15,130 s.
* `rpm/master_stats` shows the RPM's per-master view.  C1A2:
  apss active_cores 3, num_shutdowns 544461; mpss 2512; lpass 61.
  bb10root right after its reboot: apss 0 shutdowns, because the RPM is
  reset together with the AP on a system reset.
* `rpm/ulog` is the decoded RPM log.  It records APSS `shutdown_req` for
  cores 0 and 2, `rpm_master_set_transition (leaving: Active Set)
  (entering: Sleep Set)` with a timer deadline, and on wake
  `rpm_mpm_wakeup_ints (interrupts: ...)` naming the MPM interrupt that
  ended the sleep, followed by the transition back and `bringup_req` for
  cores 0 and 2.

Twice, a clean Power-key sleep of the C1A2 (the only physical action
was a Power-key press, screen untouched, no swipe gesture) was ended by
`rpm_mpm_wakeup_ints (interrupts: "touchscreen pen irq (gpio 46)")`, not
by the PM8921 pin.  The AP-side MPM table does not list pin 1 as
enabled, so the RPM's wake sources and its pin-name table are not the
AP's request page alone.  The pin table lists pin 5 as the PM8921 user
IRQ (GPIO 104), yet the clean Power-key wake is attributed to pin 1;
how a Power press reaches pin 1 is not yet explained.

Two consequences for observability: the ulog ring is in RPM-internal
memory, not the 4 KB AP-visible message RAM (the last ulog index is absent
from a simultaneous 0x00108000 dump), so it cannot be read from Android;
and a Linux session ends in a full reset that also resets the RPM, so its
log cannot be read afterwards.

**The 2.42 GiB chunk.**  Carved from the autoloader (QCFM chunk 4 of the OS
package) it starts with the x86 QNX boot sector of a disk image, but holds
no QNX6 or QNX4 superblock (`0x68191122` little- or big-endian, QNX4
`0x00011954`), no startup header that validates, and no RIM filesystem
magic; after the boot sector the data is compressed or encrypted
(random-looking, with occasional plaintext log fragments such as a QNX
`SERVICE imagefs:` boot log at 2.56 GiB in).  No RPM image is visible in
it.

## The RPM log ring is AP-readable (2026-12-15)

REA of `rpm_pdbg_init` in `libamss_asic_8960.so` (through `mmap_device_io`)
found the addresses the BB10 RPM debug files use:

| What | Physical address | Size |
|---|---|---|
| RPM log ring (`/rpm/ulog`) | `0x0010c000` | `0x1c00` |
| RPM message RAM | `0x00108000` | `0xc` (the driver maps one page) |
| RPM master stats | `0x0010bb00` | `0x20` |
| MPM block (`/mpm/*`) | `0x00200000` | `0x1000` |

The ring layout (`rpm_ulog_cb`, `rpmlog_read_index`): read index at
`+0x80`, write index at `+0x84`, messages from `+0xa0`; each message is
`{u32 sclk timestamp, u32 format id, u32 args[5]}` with a length word
before it, padded to 4 bytes.  Messages wrap at `0x1800`.

`rpmlog_parse_message` decodes the format ids with the format table in
the same library.  The ids that matter for suspend (decoded with their
argument tables from `FUN_0004d870`):

| id | message |
|---|---|
| 0x11/0x12/0x13/0x14 | `rpm_bringup_req/shutdown_req/bringup_ack/shutdown_ack (master, core)` |
| 0x15 | `rpm_master_set_transition (master) (leaving set) (entering set)` |
| 0x1d | `rpm_xo_shutdown_enter/exit (count, planned_duration)` |
| 0x1e | `rpm_vdd_min_enter/exit` |
| 0x1f | `rpm_mpm_wakeup_ints (interrupts: "<name>")` |
| 0x20 | `rpm_request_queued (master, index)` |
| 0x22 | `rpm_transition_queued (master, scheduled, deadline)` |
| 0x24 | `rpm_master_set_transition_complete (master)` |
| 0x25 | `rpm_timed_transition (master, from set, to set, deadline)` |
| 0x26 | `rpm_halt_enter/exit` |
| 0x40 | `rpm_master_transition_bypass (master, cores awake, wakeup time)` |

Argument name tables (index in `FUN_0004d870`): 0 = sets
(`Active Set`, `Sleep Set`), 7 = resources, 8 = masters (`APSS`, `MSS SW`,
`LPASS`, `RIVA`, `DSPS`), 9 = the 64 MPM pins (`5 = PM8921 user irq
(gpio 104)`, `1 = touchscreen pen irq (gpio 46)`, ...).

This makes the RPM's own view observable from Linux for the first time:
a suspend's Sleep Set transition and any MPM wake attribution can be read
from `0x0010c000` with `/dev/mem` after the suspend (the ring survives
while the RPM runs; it is not cleared by the AP resuming).

## First RPM-side record of a Linux suspend (2026-12-16)

With the RPM ring readable from the phone (helper: mmap of /dev/mem at
0x0010c000, 7168 bytes, fetched as indexed base64) and the suspend-enabled
boot bundle installed (`q20_suspend=deep` verified on /proc/cmdline), one
guarded 20 s suspend was captured.  The decoded ring contains:

```
rpm_shutdown_req (master: APSS) (core: 0)
rpm_shutdown_req (master: APSS) (core: 2)
rpm_transition_queued (master: APSS) (scheduled: "no")
rpm_master_set_transition (master: APSS) (leaving: Active Set) (entering: Sleep Set)
rpm_master_set_transition_complete (master: APSS)
...
rpm_bringup_req (master: APSS) (core: 0)
rpm_bringup_req (master: APSS) (core: 2)
rpm_master_set_transition (master: APSS) (leaving: Sleep Set) (entering: Active Set)
rpm_master_set_transition_complete (master: APSS)
rpm_bringup_ack (master: APSS) (core: 0)
rpm_bringup_ack (master: APSS) (core: 2)
```

There is no `rpm_mpm_wakeup_ints` line: the sleep ended on the timer,
as the AP saw (MPM pending 0).  BB10's captured suspend instead showed
`rpm_transition_queued ... (scheduled: "yes") (deadline: 0x...)`, so in
BB10 the RPM had a scheduled wake deadline for the transition, while the
Linux request is queued with `scheduled: "no"` and wakes from the
TRIGGER_TIMED resource.  Whether that difference matters for the MPM
wake cannot be decided from the AP side.

A second capture with a real Power press during the sleep shows the same
picture.  The transition was scheduled this time
(`rpm_transition_queued (master: APSS) (scheduled: "yes") (deadline:
0x041a63bb)`, about 20 s after entry), the PMIC pin was asserted during
the sleep, and there is still no `rpm_mpm_wakeup_ints` entry before the
`leaving: Sleep Set` transition and bringup: the RPM recorded no MPM
wake and woke on the deadline (the AP's pending word was 0).  The
AP-side MPM request words are identical to BB10's, so the remaining
difference is in the MPM input or the RPM's handling of it.

Four further cycles (15 s fallback, ring dumped after every resume)
repeated this: four APSS Sleep Set entries and exits, no
`rpm_mpm_wakeup_ints` entry in any of them.  One cycle woke after 13.3 s
instead of 15.3 s, consistent with a shorter remaining deadline (the
cycles were ~18 s: 15.3 s asleep plus 2.68 s awake); it was still
without an MPM wake record.  **Caveat:** the host cues were 31-32 s
apart while the cycles were ~18 s, so this run is not four independent
one-press samples; the clean press samples remain G21 and the second
ring capture.  Across all runs the MPM has never been observed to latch
the PMIC pin.

## The Classic's RPM firmware image (2026-12-16)

The RPM code is AP-readable at physical `0x00020000..0x00041500`
(136,448 bytes); it was dumped through the AP as `classic-rpm.bin`
(sha256 `fc4a3921e471e6786672c6a7ba8496d3f7846cf2c19dddbba4292ef3b289cb2a`;
raw dump text `classic-rpm-dump.txt`).  Open as raw ARM, entry `0x20000`.

REA coordinates (`ghidra`):

* MPM version strings `0x2592c`/`0x25d98`.
* MPM register table `0x37e98`: enable `0x1089d8`, ack `0x108dd8`,
  detect `0x1089e0`, polarity `0x1089e8`, clear `0x1089f0`, pending
  `0x108df8`, internal banks `0x1093d8`/`0x1097d8`/`0x109dd8`.
* MPM init `FUN_000377ac`; MPM wake handler `FUN_00037adc` wakes when
  `enable & pending`; pending read `FUN_00025ce8`.

The dump was made after the G23/key-wake runs above.  The AP-side
request/ack words are matched; whether the RPM applies them to the
internal MPM banks and the MPM input routing is the open question.  The
internal banks `0x1093d8`/`0x1097d8`/`0x109dd8` are RPM-side addresses
in the firmware's map; the AP scan of `0x00100000-0x0010bfff` saw only
the message RAM at `0x00108000`, so their AP visibility is not
established.

## RPM sleep-mode architecture (REA, 2026-12-17)

The MPM wake log exists only inside the RPM's own sleep modes:

* All 61 ulog call sites in `classic-rpm.bin` were mapped to their format
  ids.  Format `0x1f` (MPM wake) is emitted at exactly one place,
  `0x3552a` in `FUN_00035510`.
* `FUN_00035510` is called from exactly two places: `0x3771a` in the
  VDD-min exit path and `0x37cd8` in the XO-shutdown exit path.  A
  capture can contain `rpm_mpm_wakeup_ints` only if the RPM itself
  entered VDD min or XO shutdown.
* The sleep modes are 0x3c-byte objects with a name string at +4 and a
  four-function vtable at +0x18 (query, deadline, enter, exit):

| mode | object | query | deadline | enter | exit |
|---|---|---|---|---|---|
| `xo_shutdown` | 0x3a0f4 | 0x37d64 (returns 2) | 0x37d12 | 0x37b7c | 0x37cb4 |
| `vdd_min` | 0x3a130 | 0x377a6 (returns 3) | 0x37754 | 0x37568 | 0x376dc |
| `rpm_halt` | 0x3a16c | 0x35ae2 (returns 1) | 0x35a96 | 0x35988 | 0x35a7c |

* `FUN_00036924` registers the RPM sleep service (`/sleep/uber`) and
  four power nodes: `/xo/cxo`, `/xo/pxo`, `/vreg/vddcx`, `/vreg/vddmx`.
  The service loop at `0x36354` reads each node's next-event time,
  clamps it between per-node limits and stores the result
  (0x38ddc, 0x38de0, 0x38e34, 0x38e38).  The `vdd_min` enter routine
  uses the VDDCX/VDDMX values; `xo_shutdown` uses the CXO/PXO values.
* The MPM register table at 0x37e98 holds six 0x2c-byte bank
  descriptors, not four as recorded earlier: 8 register addresses, a
  word count (4, 5, 2, 0, 1, 6), an IRQ number (14, 15, 16, 28, 22, 33)
  and a Thumb handler (0x35f90, 0x35fd0, 0x35fe0, 0x35fe0, 0x35fa0,
  0x35fc0; they acknowledge bits in a block at 0x63040).  Bank 1 is the
  main MPM set (enable 0x1089d8, pending 0x108df8); banks 2-6 are
  RPM-private sets from 0x1093d8 to 0x10bbd8.  `FUN_000377ac` zeroes
  all six banks at init; `FUN_00037adc` reads two pending words, masks
  them with enable, ORs them into each bank's summary register and
  calls a bank handler when `enable & summary` is nonzero.
* The MPM name table the ulog decoder uses is one pointer array at
  file offset 0x5da2c of `libamss_asic_8960.so`: [0] timetick,
  [1] touchscreen pen irq (gpio 46), [2] spare, [3] rpm grouped
  interrupt, [4] PM8921 secure irq (gpio 103), [5] PM8921 user irq
  (gpio 104), ... - the same order as the live `mpm/irqs` file.

## RPM master stats layout (2026-12-17)

Decoded from BB10's formatter `FUN_0004d2a4` in
`libamss_asic_8960.so`: the AP-visible block at 0x10bb00 holds five
masters at 0x20 bytes each; for master i, word 8i is the shutdown count
and word 8i+1 the active-core bitmap (converted by a helper at
`FUN_0004cf18`).  Order: apss, mpss, lpass, wcnss, spss.

Live reads (screen on, USB):

| master | Android (2026-12-17) | BB10 (2026-12-16) |
|---|---|---|
| apss | 1 shutdown, 3 cores | 0, 3 |
| mpss | 834, 0 | 339, 0 |
| lpass | 18, 0 | 11, 0 |
| wcnss | 0, 1 | 0, 1 |
| spss | 0, 1 | 0, 1 |

WCNSS and SPSS each keep one core up in both systems; the modem and
audio DSP are down.  The BB10 read was taken with the screen on, not in
standby, so whether WCNSS releases its crystal vote in BB10 standby is
not yet observed.

## The MPM request page is in the RPM message RAM (2026-12-17)

Correction to the register-table reading: the addresses 0x1089d8
(enable), 0x108df8 (status), 0x1089e0/0x108de0 (detect), 0x1089e8/
0x108de8 (polarity) are not the MPM hardware block.  They are the
AP->RPM MPM request and RPM->AP ack entries inside the RPM message RAM
at 0x108000 (the AP maps it at MSM_RPM_BASE; the kernel's
`devices-8960.c` sets `.mpm_request_reg_base = MSM_RPM_BASE + 0x9d8`
and `.mpm_status_reg_base = MSM_RPM_BASE + 0xdf8`).  The MPM hardware
block itself is the separate 0x00200000 region.

Consequences:

* The six bank descriptors in `classic-rpm.bin` at 0x37e98 are six RPM
  message-RAM pages at stride 0xa00 (`0x1089d8 + k*0xa00`, k=0..5),
  one MPM enable/status/detect/polarity set per master/context page.
  `FUN_00037adc` aggregates all six pages when it logs a wake.
* A live scan of 0x108000-0x10bfff from Android (`devmem`, 4096 words)
  returned 306 nonzero words.  It was validated by the master-stats
  block at 0x10bb00 (`apss 1/7`, `mpss 0x342/0`, `lpass 0x12/0`,
  `wcnss 0/1`, `spss 0/1`).  The APSS MPM enable word read
  0x02000000 - only bit 25, the USB PHY IRQ armed by `msm_otg.c`; the
  other five pages' enable words read zero.
* `msm_mpm_enable_pin()` is a read-modify-write of the enable word, and
  the MPM pin state mirrors IRQ mask/unmask through `gic_arch_extn`
  (`msm_mpm_enable_irq`/`disable_irq`).  The clear pin-5 bit at scan
  time therefore reflects the PMIC power-key IRQ's mask state at that
  moment, not a bug; at suspend time the wake-enabled IRQ is unmasked
  and `board-q20-suspend.c` arms pin 5 explicitly.
* No other master has any MPM enable bits set, so the MPM aggregation is
  not what keeps the RPM out of its sleep modes.

## RPM sleep-mode selection (2026-12-17)

* The sleep modes are entered only through the RPM's internal sleep
  service.  `rpm_halt` enter (0x35988) runs a shallow WFI on the
  0x63000 block and calls the decision helper 0x36d08, which logs the
  otherwise unused formats 0x29 and 0x2a (time and reason code).
  `vdd_min` (0x37568) and `xo_shutdown` (0x37b80) log 0x1e/0x1d
  unconditionally when they run.
* Android's RPM ring contains only the halt path (0x29/0x2a
  included); every BB10 capture lacks 0x29/0x2a and contains 0x1e.  The
  RPM therefore consistently selects halt on Android.
* The mode objects are registered in the RPM-internal sleep service
  (`/node/sleep/uber`, `lpr://uber`) and carry service id 0x1e9 (489).
  The AP's RPM resource id space has 452 ids (max 451), so the AP
  cannot request an RPM sleep mode through a resource id.
* Remaining question: the RPM-internal condition that makes the sleep
  service enter vdd_min or xo_shutdown instead of halt.  The decision
  helper compares the clamped resource delays (0x38e34/0x38e38, set by
  the sleep service loop at 0x36354) against the next scheduled event
  and logs 0x29/0x2a before setting the mode with 0x36cac.

## MPM hardware state and per-master pages (2026-12-17)

* The MPM hardware block (AP view, 0x00200000) reads zero for
  enable/detect/polarity/status (0x9d8, 0x9e0, 0x9e8, 0xdf8, 0xdd8)
  while the RPM request page at 0x1089d8 holds 0x02000020 (USB pin 25
  and PMIC pin 5).  The AP asks; the RPM has not applied it.  Writes to
  the MPM enable register from the AP do not stick (a 32-bit write of
  0x20 reads back 0), and the only AP kernel user of the MPM hardware
  block is timer.c reading the counter at +0x24.  The AP therefore
  cannot arm the MPM itself; the RPM must do it when it sleeps.
* The RPM message RAM is organised as 0xa00-byte per-master/context
  blocks at 0x108000, 0x108a00, 0x109400, 0x109e00, 0x10a800 and
  0x10b200, each with status, control, request and ack pages; the MPM
  request words sit at +0x9d8 of each block.  Only the APSS block has
  MPM enable bits set.
* BB10 comparison (bb10webkit, 2026-12-17): WCNSS 1 active core with 0
  shutdowns and SPSS 1 active, yet the RPM logged vdd min 24908 entries
  / 15,026 s and xo shutdown 11344 entries.  Active remote cores do not
  gate the RPM's deep sleep.
* RPM request page entries are indexed by `target_enum(id)`, a
  per-platform mapping (rpm.c `target_enum`), not by the AP enum id
  directly; request-page decoding must use that mapping.

## MPM hardware words from bb10webkit (2026-12-17)

Read from /dev/mem 0x00200000 (one 4 KiB page) on bb10webkit while its
`mpm/irqs` table showed pins 0,5,7-15,32,53,54 enabled:

| offset | value |
|---|---|
| 0x048 | 0x600100a1 |
| 0x04c | 0x00416492 |
| 0x050 | 0xfffefddf |
| 0x054 | 0xfffebbed |
| 0x058 | 0x9ffffd5f |
| 0x05c | 0x01bfbfef |
| 0x060 | 0x00000208 |
| 0x064 | 0x3e000080 |

The 0x050/0x054 words equal the polarity words captured from a BB10
suspend earlier, and 0x058/0x05c equal its detect words, so the
hardware order is 0x048 enable, 0x050 polarity, 0x058 detect.  The
enable bitmap is not the logical pin list of `mpm/irqs` (14 pins but
15 bits set, and pin 25 is set on Android although it is not in the
table), so the hardware bit layout uses a different encoding than the
logical pin numbers; `HAL_mpmint_GetPhysNumber` is an identity stub in
this build so the mapping must be elsewhere.

Driving the GPIO 104 pad low from Android changed none of these words,
so this page alone does not show where a pin assertion latches.

## MPM hardware register map from BB10's own pdbg formatter (2026-12-17)

`rpm_pdbg_init` (libamss `0x4d6e0`) maps the MPM block at 0x00200000 and
creates `/mpm/cxo_off` (base+0x14), `/mpm/timetick` (base+0x24) and
`/mpm/irqs`, whose formatter `FUN_0004d0c4` reads for pin p:

| field | register |
|---|---|
| en | byte array at base+0x48, index p>>4, bit p&0xf (sign-extended, so pins with bit index 8-15 print as enabled) |
| trig | hardcoded string, not a register |
| pol | byte array at base+0x50, same indexing |
| sts | byte array at base+0x64, same indexing |

So the enable words observed at 0x48/0x4c are the real hardware wake mask,
0x50/0x54 the polarity, and 0x64/0x68 the pin status - not the 0x9d8
request-page offsets.  On Android 0x64 = 0xfe416492 and on bb10webkit
0x3e000080; pin 5 (byte 0, bit 5) is 0 in both, i.e. the PMIC IRQ is not
asserted at rest.

`HAL_mpmint_IsPending`/`IsEnabled` in contrast operate on the 32-bit
request-page words (p>>5, p&0x1f) through the layout set by
`HAL_mpmint_InitializeRegisterLayout`.

Driving the GPIO 104 pad low (verified: GPIO_IN_OUT read back 0 while
driven, cfg function 0 + output enable) left the MPM status word at
0x200064 unchanged (0xfe416592, pin 5 bit clear), and the enable word
0x200048 stayed 0x02000020.  So the MPM pin-5 status does not follow the
GPIO 104 pad level; the MPM input may be a dedicated PMIC line rather
than the TLMM pad, or 0x64 is not a live input level.  The pad was
restored (cfg 0x3, io 0x1) afterwards.

## Writing the RPM mode mask from the AP: unsafe, cause not established (2026-12-17)

Reading RPM SRAM through /dev/mem is safe and was used throughout
(e.g. 0x37d80, 0x3fc20, 0x40548).  The mode-mask words at
0x3fc38/0x3fc3c were written from the AP twice, once with 7 and once
with 3 (the value BB10 itself reaches after hours of sleep).  Both
times the USB serial console stopped answering immediately afterwards
(screen on; the AP itself kept running - a later check showed the same
boot with a continuous uptime) and the console only returned after the
USB cable was unplugged and replugged or after a reboot.  Afterwards
the words read 1 again.  Whether the RPM wedged, restored the values
itself, or the writes were lost with the USB drop is not established.
Treat writing RPM-internal memory from the AP as unsafe until a
controlled test says otherwise.

## Full BB10 sleep-set request page recovered (2026-12-17)

Read from /dev/mem at 0x108000 (4 KiB, RPM message RAM) on bb10webkit
after the phone had been through real standby cycles.  The page held the
sleep-set request, not the active set:

| hw index | value | earlier interpretation |
|---|---|---|
| 8 / 9 / 10 | 0xfffefcff / 0xffffffff / 0xffffffff | invalidation selector mask |
| 28 | 0x0001eb86 | System Fabric Clock |
| 30 | 0x0000fa00 | Daytona Fabric Clock |
| 41 | 0x001e001e | Apps fabric ARB word |
| 45 | 0x1f000000 | Apps fabric ARB word |
| 49 | 0x00001f00 | Apps fabric ARB word |
| 59 | 0x001e001e | System fabric ARB word |
| 117 / 118 | 0x0092b128 / 0x069323e8 | PM8921 SMPS1 |
| 121 / 122 | 0x0088339c / 0x04800401 | PM8921 SMPS3 |
| 179 / 180 | 0x008b71b0 / 0x00000401 | PM8921 LDO24 |
| 246 / 248 / 250 | 0x600100a0 / 0x9dfffd5f / 0xfffefdde | MPM enable / detect / polarity, sleep-time pins cleared |

Note: the page index is `target_enum(id)`, the per-platform hardware
resource index, not the AP enum id.

These entries are the same values the kernel's `q20_bb10set` replay
already writes, so the AP's sleep-request content is captured and
matched - and matching it did not make the RPM enter VDD-min (G24).
The remaining difference is in the RPM's internal sequencing of the
sleep transition, which only the RPM's own code decides.

## BB10's ordered sleep mode sequence captured (2026-12-17)

From /dev/pdbg/powerman/ulog/Sleep_Requests on bb10webkit during an
unplugged standby window: the AP toggles `pxo.shutdown` on and off once
per sleep cycle (many enable/disable pairs in 40 s), interleaved with
`vdd_dig_svs` level changes (`svs_min_level` <-> `svs_nom_level`).  PXO
shutdown is therefore a reference-counted LPR mode raised and dropped
around every sleep, not a static sleep-set value.  The kernel instead
writes PXO off once (`msm_rpmrs_pxo_low_power`, `MSM_RPMRS_PXO_OFF = 0`)
and does not drive the RPM through the same per-cycle mode transitions.

The composite recipes are strings in `powermgr_asic_8960.so`
(0x471b3..0x48024), e.g. "spm_core0.handshake_with_rpm + rpm.handshake
+ pxo.shutdown + mpm_warmup.slow_warmup + vdd_dig.min_level_0 +
mpm_rampup.slow_rampup + afab.afab_min_level + l2_cache.no_retention +
rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs +
swfi_core0.l2cache_power_collapse"; its mode table around 0x51f54 holds
the name strings and Thumb helpers (e.g. 0x298bc arms a deadline).
