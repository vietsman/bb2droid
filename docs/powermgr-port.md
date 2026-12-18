# Porting the BB10 power manager to Android

## Goal

Produce an Android implementation of BlackBerry 10's power manager,
behaviour-compatible with `powermgr_asic_8960.so` (sha256
`6ad5c78f3a269e77e9e7fe2d6f071a4a6d841647d92ec1ba20c7ee3e4b1dacea`) and
`libamss_asic_8960.so`, expecting the Android libc, the Android
kernel's interfaces, and idle callouts that live in Android's startup
code and kernel.

This page records what has been reconstructed from the binaries and
how the port is organised.  It distinguishes evidence from inference:
every structural claim below was read from the binary with REA.

## The QNX power manager

`powermgr_asic_8960.so` is a QNX userspace process with three layers.

### Framework layer

- **NPA** (Node Power Architecture): resources are nodes such as
  `/sleep/lpr`; clients issue requests and the node aggregates them
  (`npa_define_node_cb`, `npa_create_sync_client_ex`,
  `npa_issue_scalar_request`).
- **LPR** (low power resource): a named resource that owns modes, for
  example `rpm` owns `rpm.handshake`.  `CLpr` manages one LPR, `CLprm`
  one mode, `CLprRegistry` the set of all of them.
- **sleep_target**: the sleep engine (`sleep_target_init`,
  `sleep_target_lpr_init`, `sleep_target_swfi`,
  `sleep_target_apply_backoff_time`).  It creates one NPA client per
  hardware block, registers each block's modes, and enables them.

### Platform layer

`HAL_mpm`, `HAL_spm`, `HAL_mpmint` (the MPM interrupt controller),
`rpmsleep` and `RPM_MQueue` program the hardware.  `pdbg` exposes the
debug files (`/dev/pdbg/powerman/...`) and `pmic_sleep_control` talks to
the PMIC.

## Reconstructed model

### LPR and LPRM

From `CLpr_createSynth` (0x266b4), an LPR descriptor is
`{name, mode_count, modes_array, ...}`, with modes_array entries 8 bytes
apart.  Example, `swfi_core0`: `{name, 3, 0x52198, 1}`.

From `CLprm_enter` (0x27f68) and the latency/power getters (0x27ac0,
0x27be8, 0x27e48), a mode carries:

| Field | Role | Evidence |
|---|---|---|
| name | mode name | log string `(lprm: "%s")` |
| +0x00 | constant enter latency | `CLprm_getEnterLatency` |
| +0x04 | constant exit latency | `CLprm_getExitLatency` |
| +0x0c | enter action, called with the duration | `ldr r3,[r5,#0x30]; blx r3` at 0x28084 |
| +0x10/+0x14 | power coefficient/function | `CLprm_getPower` |
| +0x18/+0x1c/+0x20 | enter latency coefficient/tag/function | `CLprm_getEnterLatency` |
| +0x24/+0x28/+0x2c | exit latency coefficient/tag/function | `CLprm_getExitLatency` |
| +0x5c | per-core latency cache | `CLprm_getEnterLatency` |

A mode is either a leaf with constant values or a container whose
latency and power are the sum over its component modes.

### Registry policy

`CLprRegistry_updateMinLatencyEnabledMode` (0x27264): for each core,
walk every enabled LPR and every mode; if any mode has non-constant
latencies the core's cached mode is dropped, otherwise the mode with the
lowest enter+exit latency is cached at registry `+0x50`.

`CLprRegistry_getMinEnabledModeLatency` (0x273ac): return the cached
mode's enter+exit latency, or rescan when nothing is cached.

### RPM sleep protocol

`rpmsleep_put_sleep` (0x2c198) looks a resource up in the RPM resource
table, copies its value into a 0x348-byte request-page shadow, and sets
the resource's bit in a 3-word change set.  `rpmsleep_end` (0x2c06c)
pushes the page to RPM message RAM `+0x600`, writes APCS `+0x284 =
0x80000`, and waits for the acknowledge bit.  This is the same protocol
as the Android kernel's `msm_rpm.c`.

### Mode vocabulary

Strings in the binary define the modes.  The 11-mode sleep set that BB10
uses for deep sleep (0x47302) is:

`spm_core0.handshake_with_rpm + rpm.handshake + pxo.shutdown +
mpm_warmup.slow_warmup + vdd_dig.min_level_0 + mpm_rampup.slow_rampup +
afab.afab_min_level + l2_cache.no_retention +
rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs +
swfi_core0.l2cache_power_collapse`

with variants for `vdd_dig_svs.svs_min_level`/`svs_nom_level`,
`afab.afab_nom_level`, core1 and non-rampup layouts (0x47275-0x47eff).

## Port architecture

```
+-------------------------- Android userspace --------------------------+
|  q20pmd: engine + mode tables + pdbg-compatible debug service         |
|    libq20pm (portable):  registry, solver, sequencing                 |
|    platform_bionic:      mmap /dev/mem, epoll, ioctl, logging         |
+--------------------------------- ioctl --------------------------------+
+-------------------------- Android kernel -----------------------------+
|  q20pm driver: SPM/MPM/APCS register windows, RPM ack IRQ,             |
|  WFI callout on the idle path, wakeup accounting                     |
+------------------------------------------------------------------------+
```

The engine is deliberately freestanding C: it is the part that must be
behaviour-compatible with BB10, and it is tested on the host.  The
platform layers hold everything OS-specific.

## Milestones

1. Engine model and registry policy, host-tested.  **Done**.
2. Enter/exit sequencing and the legacy solver, host-tested.  **Done**.
3. Mode tables: every LPR/mode with its latency, power and action.
   **Extracted**: 13 LPRs, 21 hardware modes, 16 recipes
   (`src/bb10_modes.c`); the action functions are not ported yet.
4. Android platform layer: MMIO, interrupts, idle callout.
5. Kernel glue and on-phone validation against BB10 measurements.

## Mode table extraction

`CLprRegistry_registerLpr` (0x26e8c) walks each LPR's mode array with a
100-byte stride, so an LPR descriptor is `{name, mode_count, modes,
core_mask}` and a mode record holds `name` at +0x00, power at
+0x0c/+0x10/+0x14, enter at +0x18/+0x1c/+0x20, exit at
+0x24/+0x28/+0x2c, the enter and exit actions at +0x30/+0x34, backoff at
+0x38/+0x3c/+0x40, flags at +0x44, the lock id at +0x48, the enable and
disable bytes at +0x50/+0x51 and the parent LPR at +0x60.

The composite recipes are `{recipe string, component count}` entries of
the synth LPRs; the components are resolved from the dotted names in the
string itself by `CLprm_addIfComponentMode` (0x289ac).

The LPR list is complete for the readable image except that
0x4fa00-0x50b00 could not be read through the provider.  The LPRs
referenced by recipes but missing from the table (`pxo`, `vdd_dig_svs`,
`cpu_vdd0/1`) are exactly those expected there or not defined on this
build; `tests/modes_test.c` pins that set so a future read of the gap
shows up as a test change, not a silent one.

## Honesty note

The port is behavioural, not ABI-identical: it reproduces decisions and
hardware effects, not the QNX memory layout.  Where the decompiler output
was ambiguous (for example the guard on the power provider at mode
`+0x0c`), the code says so and the behaviour is verified against the
binary's semantics where possible.  No success is claimed until the
Android build runs on the phone and matches BB10.
