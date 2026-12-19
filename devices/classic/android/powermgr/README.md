# powermgr - BB10 power manager for Android

A port of BlackBerry 10's power manager to bb2droid.  On BB10 the power
manager is a QNX process (`powermgr_asic_8960.so`) built on the NPA and
LPR frameworks; on Android the same decisions must be made by code that
links against bionic and drives the Android kernel.  This component
holds the portable part of that port: the LPR engine that models sleep
modes, evaluates their latency and power, chooses what to enter, and the
hardware layers below it, with a daemon around them.

The reference binary is `powermgr_asic_8960.so` from the BB10 rootfs
(sha256 `6ad5c78f3a269e77e9e7fe2d6f071a4a6d841647d92ec1ba20c7ee3e4b1dacea`).
The reconstruction notes and the port plan are in
[`docs/powermgr-port.md`](../../../../docs/powermgr-port.md).

## Layout

| Path | Contents |
|---|---|
| `include/q20pm/lpr.h` | The LPR/LPRM model and registry API |
| `include/q20pm/solver.h` | The legacy solver interface |
| `include/q20pm/actions.h` | The sleep-mode actions and their platform operations |
| `include/q20pm/hal_spm.h`, `hal_mpmint.h` | SPM and MPM hardware interfaces and tables |
| `include/q20pm/bb10_modes.h`, `bb10_build.h` | The extracted inventory and its instantiation |
| `include/q20pm/sleep.h` | The sleep decision loop |
| `include/q20pm/rpm.h` | RPM resource accessors, message RAM and wire |
| `include/q20pm/platform.h` | Android MMIO and the MPM tick |
| `src/lpr.c` | Latency/power/backoff evaluation, registry, enter/exit |
| `src/solver.c` | The legacy sleep solver |
| `src/actions.c` | The 24 sleep-mode actions |
| `src/hal_spm.c` | SPM registers, low-power-mode table, handshake patch |
| `src/hal_mpmint.c` | MPM interrupt controller, pin map, timer |
| `src/bb10_modes.c` | The extracted BB10 mode inventory |
| `src/bb10_build.c` | Inventory to engine objects, action binding |
| `src/sleep.c` | The sleep decision loop |
| `src/rpm_resources.c`, `src/rpm_wire.c` | RPM accessors, parameters and wire |
| `src/platform_android.c` | /dev/mem MMIO and the MPM tick |
| `src/q20pmd.c` | The daemon (`make all`; dry run by default) |
| `tests/` | Host tests: `lpr`, `engine`, `cycle`, `modes`, `spm`, `build`, `mpmint`, `actions`, `rpm`, `sleep`, `platform` |

## Build and test

Host only, no Android or phone needed:

```sh
make test   # the 11 host test programs
make all    # additionally builds q20pmd
```

The engine is portable C11.  It uses only `string.h` and, for internal
assertions and logging, `stdio.h`/`stdlib.h`; the Android platform layer
supplies the hardware side.

## Status

Ported and host-tested:

- **Engine** (`src/lpr.c`, `src/solver.c`): the mode model; enter, exit,
  power and backoff evaluation with the per-core level cache; the
  registry's cheapest-mode policy; the enter/exit sequencer
  (`CLprm_enter`/`CLprm_exit`) with its refcount edges, flags and
  shrinking duration; the legacy solver (`sleep_legacy_solver_fcn`);
  the sleep-set enter-and-reverse; and the sleep decision loop
  (`sleep_perform_lpm`).
- **Actions** (`src/actions.c`): all 24 sleep-mode actions - the VDD-min
  and SVS rail votes (RPM resources 30/32/61) with TSENS control, AFAB
  votes (8/16), the SPM modes, the WFI callout, the l2cache power
  collapse, the per-core deadline arming, the RPM handshake and batch
  send.
- **SPM** (`src/hal_spm.c`): control fields, low-power-mode index, PMIC
  data words, the extracted low-power-mode table with its command
  sequences, command programming into the command RAM, and the RPM
  handshake patch.
- **MPM** (`src/hal_mpmint.c`): the register layout (enable `+0x9d8`,
  detect `+0x9e0`, polarity `+0x9e8`, clear `+0x9f0`, wakeup `+0xdf8`),
  enable/disable/clear and mask operations, pending state, trigger
  get/set, the 64-pin map, interrupt setup and the stable timer read.
  The MPM sleep-mode configuration setters of this build are empty
  stubs - the RPM programs the MPM from the request page.
- **RPM** (`src/rpm_resources.c`, `src/rpm_wire.c`): the resource offset
  and size accessors with the extracted tables, the request/ack
  parameter writers (message RAM request `+0x40c`, selectors `+0x42c`,
  ack `+0x43c`, ack selectors `+0x45c`, five 2560-byte sets), and the
  wire send/ack-collect path.
- **Data** (`src/bb10_modes.c`): 13 LPRs, 21 hardware modes with their
  latency, power and backoff providers and action addresses, and the
  16 composite sleep-set recipes, all in ELF address space.
- **Platform** (`src/platform_android.c`): `/dev/mem` mapping and the
  exact 32.768 kHz tick conversion.
- **Daemon** (`src/q20pmd.c`): loads the inventory, binds the actions and
  runs the sleep loop; dry run unless `--apply`.

Not yet ported: `HAL_mpmint_update_gpio_wakeup_status` (needs the GPIO
interrupt-info plumbing), the RPM and WFI platform callouts (they need
the kernel glue), and on-phone parity validation.
