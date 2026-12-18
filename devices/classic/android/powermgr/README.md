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
| `tests/lpr_test.c` | Host test of the engine |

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

Ported from the hardware HAL so far: the SPM register operations
(`src/hal_spm.c`, control, low-power mode, PMIC data words).  The MPM
HAL of this build is a set of empty stubs - the RPM programs the MPM
from the request page - so there is nothing to port there.

Not yet ported: the action functions behind the recorded addresses
(they are unanalysed code in the image and cannot be decompiled with the
current tooling), the RPM message-queue platform layer, and the Android
service around it.
