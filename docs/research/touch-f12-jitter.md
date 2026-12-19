<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Touch: the F12 firmware jitter filter

Phone: BlackBerry Classic (Q20), touch controller Synaptics S2716 (RMI4), product id
`58807-002.`, firmware `S2716BR DS5 R4.2.0`, I2C address 0x67 on GSBI11 (`/dev/i2c-11`).
Android 12L (LineageOS 19.1) on the bb2droid kernel 3.4.113.
Kernel patch: `0158-ARM-msm-Q20-F12-jitter-filter-strength.patch`.

## Summary

- The controller has an F12 firmware jitter filter. Its strength is **byte 8 of the F12
  control 11 register**.
- BB10's touch stack (`libmtouch-synaptics.so.1`) sets it to **1**, its compiled-in default
  (`firmware_jitter`, struct offset 0x43c). At 1 the Classic still reports visible wobble at
  rest: about **0.7 px RMS** on the 720 px screen.
- **4** removed the wobble in the measurements (0.00 px residual); 8 measured the same. The
  kernel now sets 4 by default, writes it again when the chip reports a reset, and exposes it
  as `/sys/devices/platform/q20-touch/f12_jitter` (0..255, 0 disables the filter, 1 is BB10's
  value).
- Control 20 holds report thresholds. Raising them only lowered the report rate; the wobble
  did not improve. They are left at the values BB10 left (`01 01 00`).
- An earlier kernel-side software coordinate filter was tested and removed. The controller
  setting alone is the fix; with `f12_jitter=0` the driver reports the controller's
  coordinates unchanged.

## RMI4 register addressing (what tripped the analysis)

The controller is descriptor based (F12 query register 0, bit 0 is set). The I2C address
byte selects a **register**, and a read returns that register and the following registers
concatenated. Registers have different sizes, so `base + N` is the Nth register after the
base, not the Nth byte:

| Address | Register | Bytes seen (as found) |
|---|---|---|
| 0x13 | F12 control 8 | 14 bytes: `bb 09 bb 09 7b 48 e1 46 00 00 26 0e 1c 07` (max x/y = 2491 at bytes 0..3) |
| 0x14 | F12 control 9 | starts `1e 05 47 48 e5 0f 2e 2e ...` |
| 0x15 | F12 control 10 | starts `bb 0f 96 0f 0a 20 01 01 ...` |
| 0x16 | F12 control 11 | `01 01 01 04 04 0a c0 05 01 ...` (jitter strength in byte 8) |
| 0x19 | F12 control 20 | 3 bytes: `01 01 00` |
| 0x1b | F12 control 23 | 2 bytes: `05 0a` (byte 1 = 10 objects) |

A read of 56 bytes at 0x13 gives one continuous stream through those registers. A read at
0x14 returns the same bytes as stream positions 14.., a read at 0x16 the bytes from position
35 on, and so on. That is why a write at 0x13+11 does not land in control 11: address 0x1e is
a different register (it changed the reported maximum, which was then written back).

A long read crosses into the next function's registers. A 128-byte read started at 0x13
contains `53 59 4e 41 50 54 49 43 53 20 52 34 2e 32 2e 30` ("SYNAPTICS R4.2.0") and the
product id `58807-002.`; a single read at 0x2e returns the same `35` ('5') that starts the
product id in F01's query block (F01 query base is 0x23; product id is query register 11).

The RMI4 page select register (0xff) read 0. Writing page 4 and reading 0x13 gave zeros;
page 0 was written back. There is no second page in use.

Register sizes can also be parsed from the F12 query descriptor structure, the way the
mainline Linux `rmi_f12_read_register_descs()` does. That parse gives control sizes
14, 15, 7, 15, 7, 20, 3, 1, 2, 8, 1 for controls 8, 9, 10, 11, 15, 18, 20, 22, 23, 27, 28.
The stream offsets agree for every register that was checked (control 8 at 0, 9 at 14,
10 at 29, 11 at 35, 20 at 78), except control 10: the descriptor says 7 bytes, the stream
puts control 11 one byte earlier. Nothing in the driver depends on that byte; it is an
open detail, not a known bug.

### Dumps as found

F12 query, 48 bytes from 0x40 (stream continues past 0x45 into other registers):

```
01 03 1d ff 07 01 01 01 01 03 03 1d ff 0f 01 01 05 03 17 80 9e d2 c6 01 01 01 03 03 07
92 80 02 01 01 05 17 00 8f d4 18 0e 0f 0f 07 07 0f 0f 0f
```

F12 control, 56 bytes from 0x13 (as found, before any write):

```
bb 09 bb 09 7b 48 e1 46 00 00 26 0e 1c 07 1e 05 47 48 e5 0f 2e 2e fe 30 fd 08 cf 60
ea bb 0f 96 0f 0a 20 01 01 01 01 04 04 0a c0 05 01 26 26 80 80 00 00 4d ff 00 1e 35
```

The driver computes the control register positions from the presence bytes
`00 8f d4 18` (read at 0x45): control 8 at +0, 20 at +6, 23 at +8, and control 11 at
`hweight(0x8f & 0x07)` = +3. Every one was confirmed by reading or writing the register
and seeing the expected byte change.

## What BB10 does

`libmtouch-synaptics.so.1`, `synaptics_f12_configure()` (Thumb code at file offset
0x11ae0) reads 9 bytes at `control_base + 3` (control 11), replaces byte 8 with the
`firmware_jitter` option (struct offset 0x43c, default 1 set in `mtouch_driver_init2()`
at 0xd86c) and writes the 9 bytes back. It then sets the maximum X/Y, the delta X/Y
thresholds, the palm filter mode and F12_2D_CTRL27 (gesture control) using offsets from
its own self-discovery map. Its log strings name each step: "Error setting jitter filter
strength", "Setting X threshold to %d", "Failed to set palm filter mode",
"Unable to read F12_2D_CTRL20", "Unable to read F12_2D_CTRL27".

BB10 also runs host-side filters, configured in `/base/etc/system/config/mtouch/classic.conf`:
a doa filter (area_threshold=120), an edge-swipe filter (yl/yh jitter=1, filter_order=2)
and a ballistic filter (scale=256, min_gain=8, low_speed=200). Android's input stack has
none of these, which is why the controller has to do more of the work.

## Measurements

Method: root ADB, one 5-second single-finger hold per setting, `f12_jitter` and control 20
written through `/dev/i2c-11` between holds, events read from `/dev/input/event4`.
The first 0.5 s after touch-down are dropped; the coordinates are detrended with a local
linear fit over ±0.25 s to remove slow finger drift; the residual RMS is in screen pixels
(sensor units × 720/2492). One run per setting, so these are indicative numbers, not a
statistical result. The report interval stayed at the stock ~8.9 ms (about 110 Hz) for all
jitter strengths.

| `f12_jitter` | residual RMS (px) | note |
|---|---|---|
| 0 | 1.04 | filter off in the controller |
| 1 | 0.66 - 0.91 | BB10's default; wobble of ±1-3 sensor units report to report |
| 2 | 0.68 | |
| 4 | 0.00 - 0.37 | the coordinates stopped changing in one run, near zero in the other |
| 8 | 0.00 | |
| 16 | 0.32 | |
| 32 | 0.23 | |

The run-to-run spread (for example 4 measured twice as 0.00 and 0.37) is larger than the
differences between the strong settings. What is solid: 0 and 1 still wobble, 4 and above
are at or near zero, and the report rate does not change. 4 was chosen as the lowest
strength that measured flat; 8 measured the same but smooths more, which can add lag to
fast drags. Fast-drag latency was not measured.

### Control 20 (report thresholds)

| Bytes | median report interval | residual RMS (px) |
|---|---|---|
| `00 00 00` | 8.9 ms | ~1.0 |
| `01 01 00` | 8.9 ms | 0.77 |
| `02 02 00` | 8.9 ms | 0.83 |
| `04 04 00` | 17.8 ms | 0.91 |
| `08 08 00` | 26.6 ms | 1.67 |

The thresholds gate how often the controller reports, they do not filter the position.
They were restored to `01 01 00`, the value BB10 left.

## Driver change

`arch/arm/mach-msm/board-q20-input.c` (patch 0158):

- after `q20_touch_setup_f01()` has woken the controller, `q20_touch_f12_jitter_set(4)`
  read-modify-writes control 11, changing only byte 8;
- the same call runs in `q20_touch_f01_event()` when the chip reports a reset, after the
  F01 control byte is written again;
- `f12_jitter` (0644) shows the controller's byte and accepts 0..255;
  `info` prints `f12_jitter <n>`;
- the control 11 offset is computed from the F12 presence bytes (`off8 + hweight(q5[2] & 7)`,
  which is 3 on this controller); if control 11 is not present nothing is written.

## Verification

- Kernel `q20_android_test_defconfig`, zImage sha256
  `dbccf2947b15525e83e40b3f8fed35f8a087f3b867ae67bf224143df69db805a`:
  `check-image.py --android --test` and `check-android-config.py --test` pass,
  `make-atags.py selftest` passes.
- Test release `0.1.0-ujitter1` (eMMC, no wipe, `q20_standby=off`) installed on the Classic.
  dmesg: `q20: touch: F12 jitter filter strength 4`; `/sys/.../f12_jitter` reads 4.
- Runtime write test as root: `4 -> 1 -> 4`; control 11 byte 8 followed each write
  (`01 01 01 04 04 0a c0 05 04`), maximum coordinates stayed 2491x2491.
- The full 158-patch series applies to base `e52cfeaf...` and gives tree
  `5fe9f336e2c69846b2ee55100705bc531caf4711` (`tools/ci/kernel-series.sh`).

A first diagnostic boot with `q20_standby=mmfab` died in a kgsl/Adreno deadlock
(`adreno_idle spun too long`, then a surfaceflinger soft lockup and panic after about
72 s). Booting with `q20_standby=off` stayed up and produced all the measurements above.

## Reading and writing from Android

`/dev/i2c-11` is world-root accessible in the dev flavour. A tiny i2c-dev helper does the
same 2-message transfer the kernel does:

```c
int fd = open("/dev/i2c-11", O_RDWR);
uint8_t reg = 0x16, buf[9];
struct i2c_msg m[2] = {
    { .addr = 0x67, .len = 1, .buf = &reg },              /* register address */
    { .addr = 0x67, .flags = I2C_M_RD, .len = 9, .buf = buf }, /* repeated start, read */
};
struct i2c_rdwr_ioctl_data d = { .msgs = m, .nmsgs = 2 };
ioctl(fd, I2C_RDWR, &d);
```

A write is one message holding the register address followed by the bytes. To change the
jitter strength by hand, read 9 bytes at 0x16, set byte 8 and write all 9 back (the kernel
does the same; writing fewer bytes would leave the rest undefined).
