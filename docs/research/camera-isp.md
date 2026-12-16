<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Camera: video and the VFE ISP

Phone: BlackBerry Classic SQC100-1, BB10 10.3.3.3216, MSM8960.
Date: 2026-12-16. Tools: REA on the BB10 binaries below; the VFE32 driver in this
kernel tree (`drivers/media/video/msm/vfe/msm_vfe32.c` and `.h`).

## What works today

The Q20 capture driver (`board-q20-camera-capture.c`) streams raw 10-bit Bayer from
CSIPHY/CSID/ISPIF into a VFE write master. The V4L2 nodes are
`V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING` with several buffers, so continuous capture
(video at the raw level) already works. What is missing is above that:

- **video recording**: the Android camera HAL is torch-only and the test app takes
  stills, so nothing records. This is a HAL/app gap, not a kernel one.
- **ISP**: the VFE's image pipeline (demosaic, white balance, colour correction,
  RGB-to-YUV, scaler) is not programmed, so the HAL converts Bayer to RGB/YUV/JPEG on
  the CPU.

## The BB10 camera stack on the Classic

| File | Role |
|---|---|
| `/base/bin/camera2-qcom` | camera service |
| `/base/lib/libCameraDriver_asic_AF.so` | VFE, ISP and ISPIF driver |
| `/base/lib/libCamera_asic_AF.so` | camera engine |
| `/base/lib/libCamera3A.so`, `libCamera3A_302.so` | 3A: auto exposure, AWB, autofocus |
| `/base/lib/libCameraPlatform_asic_AF.so` | platform layer |
| `/base/lib/libCameraSensorRIMProxy.so` | sensor proxy |
| `/base/lib/libcamera_config-classic.so` | Classic board config: power, GPIO, sensor open |
| `/base/usr/lib/libcamapi.so.1`, `libcameraframework.so.1` | public camera API and framework |
| `/base/bin/jpeghw_dec_core_asic_BF` | hardware JPEG decoder |

`libcamera_config-classic.so` carries only the board plumbing (strings: the S5K3H7,
OV8835 and A2030 open functions, the QNX flash driver, `/dev/gpio`); it has no ISP or
video tables.

## How BB10 drives the VFE (the full path)

1. **The engine opens the VFE device.** `CameraDeviceManagerInitialize`
   (`libCamera_asic_AF.so`, `0x149140`) loads `libcamera_config.so`, asks
   `GetCameraConfigInterface` for the driver list, and dlopens each
   `lib<name>.so`. It registers every device with
   `CameraDeviceManagerRegisterDevice(manager, descriptor, open_fn)`, where `open_fn`
   is `vfe_device_open` (the only VFE import of the engine, together with
   `vfe_pwrmgr_getclk` and `vfe_get_gemini_imem_address`). The manager keeps
   `{id, name, open_fn}` triples at `DAT_00238544` (up to 12).

2. **`vfe_device_open` returns a small ops table** at `DAT_0005a9c8` in the driver:
   `{process_command (0x1d664), vfe_device_close (0x1ba8a), &LAB_0001ba7c}`.
   `CameraDeviceOpen` (`0x1494b8`) finds the device by id and calls the stored
   `open_fn`, which fills this table.

3. **Every engine command goes through `process_command`** (`FUN_0001d664`) into the
   dispatcher `FUN_0001c1f4`, a jump table over VFE command ids 1..0xaf. The driver has
   a 0x50-byte-per-entry command table at `0x54164` with the names of 176 commands:
   `VFE_CMD_ID_POWER_ON`, `_START`, `_UPDATE`, `_OPERATION_CONFIG`,
   `_DEMOSAICV3_CONFIG`, `_WHITE_BALANCE_CONFIG`, ... `_STATS_AWB_START`, buffer
   enqueue/dequeue/flush, `_CAPTURE`, `_AF_FRAME_DATA_CONFIG`.

4. **Per-module config commands only fill a state block.** E.g.
   `DAL_vfe_linearization_config` writes its byte and calls
   `HAL_vfe_linearization_setup`; `DAL_vfe_update` then calls
   `HAL_vfe_reg_module_cfg(&DAT_0005b308)` (the module-enable word) and
   `HAL_vfe_reg_update_cmd()` to latch the register set.

So the ISP configuration is spread over the engine's `CConfigurer` objects
(`CPreviewConfigurer`, `CSnapshotConfigurer`, `COfflineConfigurer`,
`CIdealRawSnapshotConfigurer`, `CRawSnapshotConfigurer` in `Camera::Core::VFE::Configurers`,
each with `ConfigureDemosaic`, `ConfigureWhiteBalance`, `ConfigureColorCorrection`,
`ConfigureGamma`, `ConfigureChromaSuppression`, `ConfigureASF`, `ConfigureMainScaler`,
`ConfigureStats*`, ...), the 3A library that produces their inputs, and the
Chromatix tuning structures (`chromatix_color_conversion_type`,
`chromatix_gamma_table_type`, `chromatix_adaptive_bayer_filter_data_type2`, ...).
Preview and snapshot configure the full ISP chain; video is a viewfinder mode
(`CAMERA_VFMODE_VIDEO`) and uses the preview path. Raw snapshot configurers enable
only CAMIF, AXI output and the Bayer statistics.

## The module-enable word (VFE register 0x10)

`HAL_vfe_reg_module_cfg` (`0x30444`) builds the 27-bit word from the state block at
`DAT_0005b308` and writes it to VFE `0x10`. Each byte is written by the matching
`DAL_vfe_*_config`/`DAL_vfe_stats_*_start` function, so the firmware itself names
every bit:

| Bit | State byte | Module (BB10 name) |
|---|---|---|
| 0 | 0x00 | linearization |
| 1 | 0x01 | roll-off (3D roll-off shares it) |
| 2 | 0x02 | set at start; no per-module config byte |
| 3 | 0x03 | colour conversion flag from `DAL_vfe_operation_config` |
| 4 | 0x04 | demosaic V3 |
| 5 | 0x05 or 0x09 | AE/BG statistics |
| 6 | 0x06 or 0x08 | AF/BF statistics |
| 7 | 0x07 | AWB statistics |
| 8 | 0x0b | RS statistics |
| 9 | 0x0c | CS statistics |
| 10 | 0x0d | FOV crop |
| 11 | 0x0e | main scaler |
| 12 | 0x0f | white balance |
| 13 | 0x10 | CLF |
| 14 | 0x11 | colour correction |
| 15 | 0x12 | RGB gamma |
| 16 | 0x13 | IHIST statistics |
| 17 | 0x14 | luma adaptation |
| 18 | 0x15 | chroma enhancement |
| 19 | 0x16 or 0x0a | skin/BHIST statistics |
| 20 | 0x17 | chroma suppression |
| 21 | 0x18 | skin enhancement |
| 22 | 0x19 | ASF |
| 23 | 0x1a | chroma subsample |
| 24 | 0x1b | scaler 2 Y |
| 25 | 0x1c | scaler 2 CbCr |
| 26 | 0x1d | AXI output |

Bits 5, 6 and 19 have two source bytes because the legacy statistics and the Bayer
statistics engines share them (`AE_BG_ENABLE_MASK` = bit 5, `AF_BF_ENABLE_MASK` = bit 6,
`SKIN_BHIST_ENABLE_MASK` = bit 19 in `msm_vfe32.h`; bit 13 = CLF there too, matching).

`vfe_start_common` (`0x1dfdc`) sets byte 2, computes byte 4 (demosaic on when
`DAT_0005b89c <= 3`) and byte 0x17 from other state, then programs the word. The Q20
capture driver writes `0x14` (bits 2 and 4) for the PIX path, BB10's raw snapshot
value.

## The ISP registers in the BB10 driver

The driver has 262 `HAL_vfe_*` functions (the ARM implementations at 0x2e000-0x33xxx;
the 0x18xxx/0x19xxx ones are veneers). They program the same offsets the GPL VFE32
header names, which validates the map:

| Module | VFE registers | BB10 function |
|---|---|---|
| demosaic data | 0x298 | `HAL_vfe_demosaic_data_config` (0x31a3c) |
| demosaic interpolation | 0x61c, 0x620-0x664 (18), 0x66c, 0x670 | `HAL_vfe_demosaic_interp_config` (0x31abc) |
| demosaic DBPC | 0x29c, 0x2a0, 0x604, 0x608 | `HAL_vfe_demosaic_dbpc_config` (0x31be8) |
| demosaic DBCC | 0x60c-0x618 | `HAL_vfe_demosaic_dbcc_config` (0x31b70) |
| demosaic ABF | 0x2a4-0x354, 0x2b0-0x2cc, ... | `HAL_vfe_demosaic_abf_config` (0x31c60) |
| demosaic ABCC | DMI writes at 0x5a0 | `HAL_vfe_demosaic_abcc_config` (0x32588) |
| white balance | 0x384 | `HAL_vfe_white_balance_config` (0x31700) |
| colour correction | 0x388-0x3b8 (9 coefficients, 3 offsets, k) | `HAL_vfe_color_correction_config` (0x31e18) |
| RGB-to-YUV (3x3) | 0x3c4-0x3e4 | `HAL_vfe_chroma_enhan_config` (0x31214) |
| chroma upsample | 0x35c | `HAL_vfe_chroma_upsample_config` (0x2fe60) |
| main scaler | `HAL_vfe_main_scaler_config` (0x3105c) | |
| write master | `HAL_vfe_wm_config` (0x2f2b8), `HAL_vfe_bus_config` (0x30314) | |

The demosaic interpolation block packs 18 entries of
`{u16 at +0x50, bit 31 from byte +8, 5 bits from byte +0x1a, 12 bits of s16 +0x2c}`
into 0x620-0x664, plus 0x61c from `{u16[0] masked high, u16[1] low 9 bits}` and
0x66c/0x670 from bytes 0x74-0x77. Colour correction masks the nine coefficients to
12 bits (signed) and the three offsets to 11 bits, with a 2-bit k factor at 0x3b8.

Demosaic defaults in `DAL_vfe_demosaic_config` come from three static tables plus
`0x9a66199d`:

- `0x3d709`, 18 bytes: `01 00 01 01 00 01 01 00 00 01 00 01 01 01 00 01 01 01`
- `0x3d72e`, 18 halfwords: `0002 0000 0000 ffff 0002 0000 ffff 0001 0000 ffff
  0002 0000 0002 0002 0001 0000 0064 0000`
- `0x3d752`, 18 halfwords: `0089 005b 005b 03ff 039a 005d 00c3 0063 0040 013f
  01c5 0058 0054 006d 0097 0062 0042 004c`

These are the ABF/ABCC/DBCC defaults BB10 runs with.

## The public API boundary (BBNDK)

The 10.3.1 NDK has the public camera headers (`camera_api.h`, `camera_meta.h`,
`camera_encoder.h`, `camera_h264avc.h`, `camera_hdr.h`) and an unstripped
`libcamapi.so.1`, so the API side can be read with names. What it shows:

- Viewfinder modes include `CAMERA_VFMODE_VIDEO`, `VIDEO_SNAPSHOT`, `HIGH_SPEED_VIDEO`
  and `HDR_VIDEO`, so video is a viewfinder mode of the same pipeline.
- The viewfinder knobs are geometry and codec only (`CAMERA_IMGPROP_WIDTH`, `HEIGHT`,
  `FRAMERATE`, `ROTATION`, `VIDEOCODEC`, `JPEGQFACTOR`, ...); there is no ISP tuning
  property. `_camera_set_videovf_property()` forwards them to
  `camera_private_set_vf_property_internal()`, which the camera service handles.
- The NDK does not ship the VFE-level structs or the `DAL_vfe_*` interfaces; the
  `libcamapi.a` archive is an empty stub.

So the named trail is app and API -> camera service -> camera engine -> VFE driver, with
the ISP configuration chosen inside the service/engine, not at the public API.

## What this means for the kernel driver

- There is no single "BB10 preview pipeline" constant to copy: the firmware driver
  writes what its userspace gives it. A hardware ISP in our driver has to be built from
  the VFE32 register model (in this tree) with values from the BB10 defaults where they
  exist (demosaic) and standard matrices otherwise.
- The module-enable layout, the per-module register blocks, and the demosaic tables are
  now known (above). What is still needed for a working ISP: the field encoding of each
  register (fixed point, sign, masks) and sensible default tuning values for WB, CCM,
  the YUV matrix, gamma and the scaler.

## Plan

Each stage behind a camera variant, off until a phone runs it:

1. Demosaic only, output RGB through the PIX write master.
2. White balance, colour correction and RGB-to-YUV, output YUV422.
3. Main scaler for video sizes.
4. 3A statistics engines (AWB, AE) so the CPU stops estimating them.

Nothing here has run on a phone.
