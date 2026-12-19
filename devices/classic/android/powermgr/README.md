# powermgr - BB10 power manager for Android

A port of BlackBerry 10's power manager to bb2droid.  On BB10 the power
manager is a QNX process (`powermgr_asic_8960.so`) built on the NPA and
LPR frameworks; on Android the same decisions must be made by code that
links against bionic and drives the Android kernel.  This component
holds the portable part of that port: the LPR engine that models sleep
modes, evaluates their latency and power, and chooses what to enter.

The reference binary is `powermgr_asic_8960.so` from the BB10 rootfs
(sha256 `6ad5c78f3a269e77e9e7fe2d6f071a4a6d841647d92ec1ba20c7ee3e4b1dacea`).
The reconstruction notes and the port plan are in
[`docs/powermgr-port.md`](../../../../docs/powermgr-port.md).

## Layout

| Path | Contents |
|---|---|
| `include/q20pm/lpr.h` | The LPR/LPRM model and registry API |
| `src/lpr.c` | Latency and power evaluation, registry policy |
| `src/solver.c` | The legacy sleep solver |
| `src/actions.c` | The 24 sleep-mode actions |
| `src/hal_spm.c`, `src/hal_mpmint.c` | SPM and MPM interrupt HAL |
| `src/bb10_modes.c` | The extracted BB10 mode inventory |
| `src/bb10_build.c` | Inventory to engine objects, action binding |
| `src/sleep.c` | The sleep decision loop |
| `src/rpm_resources.c`, `src/rpm_wire.c` | RPM accessors, parameters and wire |
| `src/platform_android.c` | /dev/mem MMIO and the MPM tick |
| `src/q20pmd.c` | The daemon (dry run by default) |
| `tests/` | Host tests, one per module |

## Build and test

Host only, no Android or phone needed:

```sh
make test
```

The engine is freestanding C11: it has no libc dependency beyond
`abort`/`fprintf` for internal assertions, which the Android platform
layer replaces.

## Status

Ported and host-tested: the mode model, enter/exit/power/backoff
evaluation with the per-core level cache, the registry's cheapest-mode
policy, the enter/exit sequencer (`CLprm_enter`/`CLprm_exit`, including
the refcount edges and the shrinking sleep duration) and the legacy
solver (`sleep_legacy_solver_fcn`).

Extracted from the binary into `src/bb10_modes.c`: all 13 LPRs readable
in the image, their 21 hardware modes with latency, power and backoff
providers, action addresses and flags, and the 16 composite sleep-set
recipes.  `src/bb10_build.c` instantiates that inventory as engine
objects and resolves each recipe's components by name.

Ported from the hardware HAL so far: the SPM register operations and
low-power-mode tables (`src/hal_spm.c`), and the MPM interrupt
controller with the MPM timer read (`src/hal_mpmint.c`).  The MPM
sleep-mode configuration setters of this build are empty stubs - the
RPM programs the MPM from the request page - while `HAL_mpm_Init` only
stores its config pointer.

The daemon `q20pmd` loads the inventory and runs the sleep loop; it is a
dry run unless `--apply` is given, and the RPM and WFI platform calls are
logged as needing the kernel glue.  Not yet ported: the SPM low-power
command tables (data that the current provider cannot read) and the
kernel-side glue that supplies RPM and idle callout access.
