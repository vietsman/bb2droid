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
| `/base/lib/libCameraDriver_asic_AF.so` | VFE, ISP and ISPIF driver (772 procedures) |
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

## Findings from the VFE driver

1. **The VFE driver is data-driven.** It copies register arrays from userspace into the
   hardware, as `msm_vfe32.c` does: `vfe32_config_axi()` takes one array that holds the
   bus format, the write-master channels and every write-master configuration, and
   `VFE_CMD_MODULE_CFG` copies whatever length the caller gives. The ISP tuning is
   therefore userspace data (camera engine and 3A), not a constant in the driver.

2. **Module-enable register 0x10.** `HAL_vfe_reg_module_cfg()` builds it bit by bit
   from a state block at `DAT_0005b308`; the derived mapping (preliminary) is:

   | Bits | Source |
   |---|---|
   | 0-4 | bytes 0-4; bit 4 is written by the demosaic config and set from `5b29c < 4` |
   | 5, 6 | byte 5 or 9, byte 6 or 8 |
   | 7 | bit 0 of byte 7 |
   | 8-18 | bytes 0xb-0x15 |
   | 19 | byte 0x16 or 0xa |
   | 20-26 | bytes 0x17-0x1d |

   `vfe_start_common()` sets bit 2 unconditionally and programs the block before
   `HAL_vfe_reg_module_cfg()`. The Q20 driver writes `0x14` (bits 2 and 4) for the PIX
   path.

3. **Demosaic defaults are in the driver.** `DAL_vfe_demosaic_config()` fills its
   register block from three static tables plus `0x9a66199d`:

   - `0x3d709`, 18 bytes: `01 00 01 01 00 01 01 00 00 01 00 01 01 01 00 01 01 01`
   - `0x3d72e`, 18 halfwords: `0002 0000 0000 ffff 0002 0000 ffff 0001 0000 ffff
     0002 0000 0002 0002 0001 0000 0064 0000`
   - `0x3d752`, 18 halfwords: `0089 005b 005b 03ff 039a 005d 00c3 0063 0040 013f
     01c5 0058 0054 006d 0097 0062 0042 004c`

   These are the ABF/ABCC/DBCC defaults BB10 runs with.

4. **The ISP block set is real and complete in firmware**: demosaic (DBPC, DBCC, ABCC,
   ABF), linearization, black level, white balance, colour correction, RGB gamma,
   chroma enhancement, chroma suppression and subsampling, main and secondary scalers,
   and the AWB/AE/AF/histogram statistics engines.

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
- The pieces identified so far: the module-enable layout above, the demosaic tables,
  and the write-master format register (`VFE_BUS_IO_FORMAT`, 0x6F8) whose value selects
  the output format.

## Plan

Each stage behind a camera variant, off until a phone runs it:

1. Demosaic only, output RGB through the PIX write master.
2. White balance, colour correction and RGB-to-YUV, output YUV422.
3. Main scaler for video sizes.
4. 3A statistics engines (AWB, AE) so the CPU stops estimating them.

Not done yet: the ISP register sequences, the output-format encoding, and the 3A
values. Nothing here has run on a phone.
