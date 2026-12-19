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

## Address spaces

The ELF is a shared object with two loadable segments: the first
(code, read-only data) is loaded with `vaddr == file offset`, the
second (writable data) with `vaddr == file offset + 0x1000`.  The
program headers decoded from the image are the authority.

All addresses in this page are ELF virtual addresses.  Early sessions
used a Ghidra program that had been rebased by `+0x10000`; the IDA
analysis and the inventory in `src/bb10_modes.c` use ELF addresses.
Data that lives in the second segment was read from a raw-binary view at
`file = vaddr - 0x1000`; pointers stored in the image are ELF addresses.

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

From `CLpr_createSynth` (0x166b4), an LPR descriptor is
`{name, mode_count, modes_array, ...}`.  `CLprRegistry_registerLpr`
(0x16e8c) walks a hardware LPR's mode array with a 100-byte stride; a
synth LPR's entries are 8-byte `{recipe string, component count}` pairs.

A 100-byte mode record holds:

| Offset | Role | Evidence |
|---|---|---|
| +0x00 | mode name | log string `(lprm: "%s")` |
| +0x0c | power tag | `CLprm_getPower` 0x17e48 |
| +0x10 | power coefficients | `CLprm_getPower` |
| +0x14 | power constant or function | `CLprm_getPower` |
| +0x18 | enter latency tag | `CLprm_getEnterLatency` 0x17ac0 |
| +0x1c | enter latency coefficients | `CLprm_getEnterLatency` |
| +0x20 | enter latency constant or function | `CLprm_getEnterLatency` |
| +0x24 | exit latency tag | `CLprm_getExitLatency` 0x17be8 |
| +0x28 | exit latency coefficients | `CLprm_getExitLatency` |
| +0x2c | exit latency constant or function | `CLprm_getExitLatency` |
| +0x30 | enter action | `ldr r3,[r5,#0x30]; blx r3` at 0x18084 |
| +0x34 | exit action | `CLprm_exit` 0x180dc |
| +0x38 | backoff selector (coeffs when nonzero) | `CLprm_getBackOffTime` 0x17d10 |
| +0x3c | backoff tag | `CLprm_getBackOffTime` |
| +0x40 | backoff function | `CLprm_getBackOffTime` |
| +0x44 | flags: bit 0 always act, bit 1 no lock | `CLprm_update`/`CLprm_enter` |
| +0x48 | lock id | `CLprm_enter` |
| +0x4c | refcount | `CLprm_enter`/`CLprm_exit` |
| +0x50 | enabled byte | `CLprm_update` 0x18198 |
| +0x51 | disabled-in-config byte | `CLprRegistry_registerLpr` |
| +0x54 | last timestamp | `CLprm_enter`/`CLprm_exit` |
| +0x58 | enter count | `CLprm_enter` |
| +0x5c | per-core evaluation cache | `CLprm_getEnterLatency` |
| +0x60 | parent LPR | `CLprRegistry_registerLpr` |

A mode is either a leaf with its own values or a container whose
latencies and power are the sum over its component modes.

### Provider encodings

`CLprm_getLPRMLatency` (0x17a74) defines the latency tags: 1 means the
constant is stored in the function slot, 2 and 3 mean `fn(coeffs, x)`,
anything else is zero.  Power uses a different convention
(`CLprm_getPower`): tag 0 carries the constant in the function slot,
any other tag calls `fn(coeffs, x)`.

`CLprm_addComponentMode` (0x188d8) maintains the aggregate flags of a
container: bit 0 (enter constant), bit 8 (exit constant), bit 16
(backoff constant); `CLprm_hasConstantLatencies` (0x182b8) tests
`(flags & 0x101) == 0x101`.

### Registry policy

`CLprRegistry_updateMinLatencyEnabledMode` (0x17264): for each core,
walk every enabled LPR and every mode; if any mode has non-constant
latencies the core's cached mode is dropped, otherwise the mode with the
lowest enter+exit latency is cached at registry `+0x50`.

`CLprRegistry_getMinEnabledModeLatency` (0x173ac): return the cached
mode's enter+exit latency, or rescan when nothing is cached.

### Enter and exit

`CLprm_enter` (0x17f68) walks a mode's components in order, records them
on an entered stack, decrements each refcount and runs the action when it
reaches zero (or always), shrinking the duration it passes to each action
by the time spent so far.  `CLprm_exit` (0x180dc) walks the stack in
reverse, increments the refcounts and runs the exit actions at the
matching edges.  `sleep_modes_enter_and_reverse` (0x1a47a) enters a whole
sleep set and reverses it for the exit.

### Solver

`sleep_legacy_solver_fcn` (0x192f0) takes
`{latency budget, hard duration, soft duration, registry, max modes,
level}`.  Per enabled LPR it keeps the mode with the highest power saving
that fits both the budget and the remaining duration, appends it, adds its
backoff time, and charges enter+exit to the budget and hard duration and
enter to the soft duration.

### Sleep loop

`sleep_perform_lpm` (0x1ae60) queries the wakeup deadlines from NPA,
records the attempt in a 100-entry per-core history ring, and asks the
solver for at most one mode.  If time allows, it enters the chosen modes
forward and exits them in reverse, then checks for a late wakeup; if not,
it falls back to a plain SWFI.  Early wakeups (pending interrupts) are
recorded with the high history bit.

### Actions

The 24 action functions of the modes were read from the corpus.  The
substantial ones:

- `vdd_dig.min_level_0`: RPM votes S1 `0x0092b128/0x069323e8`,
  SMPS3 `0x0088339c/0x04800401`, LDO24 `0x008b71b0/0x00000401` on
  resources 30/32/61, then disables TSENS; the exit re-enables it.
  `vdd_dig.svs_min_level` votes two rails at `0x008e7ef0`.
- `swfi_coreN.clk_gate_with_ramp`: SPM low-power mode 0, SPM enable, WFI
  callout.  `l2cache_power_collapse` refcounts entries and picks the
  shutdown mode (1, 3 or 7).
- `l2_cache.*`: SPM on core 2 with modes 9, 8, 7 (retention also sets the
  RPM bypass).
- `rpm.handshake`: sends the three invalidation selector words
  (`0xfffefcff, 0xffffffff, 0xffffffff`, initialised by `rpm_lpr_init`)
  as RPM resource 1 and arms the nearest per-core deadline as a relative
  timed trigger.  `rpm_batch.send_handshake` pushes resource 9 and ends
  the transaction.
- `afab.*`: votes resources 8 and 16 with 0 or 200000 us.

### RPM message RAM

The RPM interface is a register block of five 2560-byte sets.  Per set
(`RPM_SetRequestParameters` 0x31938, `RPM_SetAckParameters` 0x31bcc):

| Offset | Contents |
|---|---|
| +0x40c | request word |
| +0x42c | request selectors (3 words) |
| +0x43c | ack word |
| +0x45c | ack selectors (3 words) |
| +0x600 | AP request page (0x348 bytes) |
| +0x9d8/+0x9e0/+0x9e8/+0xdf8 | MPM enable/detect/polarity/status words |

`rpmsleep_put_sleep` (0x1c198) stages a resource value in the page shadow
and sets its selector bit; `rpmsleep_end` (0x1c06c) pushes the page,
writes APCS `+0x284 = 0x80000`, and waits for the acknowledge bit.
`RPM_Wire_SendFromQueue` (0x3148c) programs each queued resource and the
request parameters; `RPM_Wire_CollectAcknowledgements` (0x31510) marks
nodes acknowledged from the ack selectors and clears the ack.

## Extracted data

| Table | Where | Contents |
|---|---|---|
| LPR/mode inventory | `src/bb10_modes.c` | 13 LPRs, 21 hardware modes, 16 recipes |
| SPM low-power modes | `src/hal_spm.c` | pin table at 0x42d20, commands at 0x42ce0 |
| MPM pin map | `src/hal_mpmint.c` | 64 pins `{trigger, gpio}` at 0x42820 |
| RPM resource offsets | `src/rpm_resources.c` | 91 uint16 offsets at 0x44122 |
| RPM resource sizes | `src/rpm_resources.c` | from the `RPM_GetResourceSize` switch |

The SPM table: core 0 and 1 declare LPMs 0/2/3, the L2 block 7/8/9; each
entry is `{id, command offset, length, patch offset}`.  The RPM handshake
mode patches the byte at the patch offset with 3 or 7.

## Port architecture

```
+-------------------------- Android userspace --------------------------+
|  q20pmd: engine + mode tables + debug service                         |
|    libq20pm (portable):  registry, solver, sequencing, inventory      |
|    platform:             mmap /dev/mem, MPM tick, logging             |
+--------------------------------- ioctl --------------------------------+
+-------------------------- Android kernel -----------------------------+
|  RPM and idle callouts: the remaining kernel glue                      |
+------------------------------------------------------------------------+
```

The engine is deliberately portable C: it is the part that must be
behaviour-compatible with BB10, and it is tested on the host.  The
platform layers hold everything OS-specific.

## Kernel interface

The daemon and the kernel driver share `devices/classic/android/powermgr/kernel/q20pm.h`
(installed as `include/uapi/linux/q20pm.h` by the kernel patch).  The
kernel owns the RPM message RAM, the SPM/MPM registers and the WFI
callout; the daemon holds the policy and asks for operations through a
misc device:

| ioctl | Operation |
|---|---|
| `Q20PM_IOC_RPM_SET` | place one resource vote in the RPM sleep set |
| `Q20PM_IOC_RPM_SET_ACTIVE` | place one resource vote in the active set |

WFI is deliberately not an ioctl: halting the core belongs to the
kernel's idle and suspend path (`pm-8x60.c`), which the daemon drives
through the standard suspend interface.  The driver is the hardware
service; the daemon holds the policy.

## Milestones

1. Engine model and registry policy, host-tested.  **Done**.
2. Enter/exit sequencing and the legacy solver, host-tested.  **Done**.
3. Mode tables and action functions.  **Done**: inventory extracted,
   actions ported and bound (`src/actions.c`, `q20pm_bb10_bind_actions`).
4. Android platform layer.  **Partly done**: MMIO mapping, MPM tick and
   the `q20pmd` daemon exist; the RPM and WFI callouts need the kernel.
5. Kernel glue and on-phone validation against BB10 measurements.
   **Not done.**

## Method and limits

The binary was analysed with Ghidra (ELF view, later refused for this
shared object), IDA (ELF analysis and decompiler) and Kuna (opened, no
raw memory reads).  Raw segment reads used a Ghidra raw-binary import;
data tables were located structurally and confirmed against the program
headers and the code that indexes them.

The MPM HAL's sleep-mode configuration setters are empty stubs in this
build, and `HAL_mpm_Init` only stores its config pointer.  The MPM is
programmed by the RPM from the request-page words above.

## Android compatibility triage

Before more kernel work, the ported code was reviewed against what
Android provides (bionic, the Q20 kernel configurations).

Works as-is:

- The engine, solver, sleep loop, action logic and the inventory
  builder: portable C using only `string.h` and `stdio.h`/`stdlib.h`,
  all present in bionic.
- The provider-free data tables (`bb10_modes.c`, the SPM and MPM tables,
  the RPM offset table).
- `q20pm_ns_to_sclk` and the `CLOCK_BOOTTIME` tick (bionic, API 21+).
- The daemon skeleton (`getopt`, `signal`, `usleep`, `mmap`).

Works only on the test configuration or as root:

- `/dev/mem` MMIO (`q20pm_mmio_open`): `q20_android_defconfig` has
  `CONFIG_DEVMEM` off; only `q20_android_test_defconfig` turns it on.

The kernel side - not "glue":

- The WFI callout (`apps_shutdown`): user space cannot halt the CPU, so
  the kernel's idle/suspend path is the implementation.
- The SPM, MPM and RPM drivers are changed to BB10's behaviour - its
  sequences, register values and state machine (rules 16 and 17) -
  rather than wrapped by a shim: the SPM LPM commands and control
  fields, the MPM layout, pin map and RPM-programmed model, the RPM
  request/ack page and selector protocol, and the mode actions' rail
  votes.
- TSENS control belongs to the kernel thermal driver.

Conclusion: the portable half - decision logic, tables and action
sequencing - is Android-ready. The hardware half is not an adapter but a
change of the Android kernel drivers to work for the hardware as BB10
did, through the kernel patch series.

## Runtime validation (bb10root)

`/dev/pdbg/powerman/ulog/Sleep_Info_c0` on the running Classic logs the
real solver decisions, and they validate the extraction:

- Every composite mode the solver considers is named exactly as in
  `src/bb10_modes.c` (for example the 11-component deep-sleep recipe).
- Latency deltas between recipes equal the extracted per-mode
  constants. One recipe carries `vdd_dig.min_level_0` and
  `mpm_rampup.slow_rampup`, another does not: the logged difference is
  +0x6 enter and +0x2e exit, exactly 0x6 + 0xd (vdd_dig enter/exit) and
  0x0 + 0x21 (mpm_rampup enter/exit) from the mode table.
- The solver runs with hard duration 0xffffffff, soft duration = the
  sleep duration and latency budget 0x8000.
- The RPM firmware reports version 1.1.35909, matching the earlier RPM
  work.

The recipe total logged at runtime is 0x12 above the sum of the modes
the table can resolve: the two components not defined in the readable
tables (pxo.shutdown and cpu_vdd0.power_collapse_rpmhs) account for it.

## Honesty note

The port is behavioural, not ABI-identical: it reproduces decisions and
hardware effects, not the QNX memory layout.  Where the decompiler
output was ambiguous the code says so.  No success is claimed until the
Android build runs on the phone and matches BB10.
