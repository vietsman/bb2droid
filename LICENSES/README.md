<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Licences

bb2droid is not under one licence. Each file says which licence applies to it, either in an
`SPDX-License-Identifier` line near its top or in the notice of the work it was adapted from.
That line decides; the table below is a summary.

| Part of the repository | Licence | Text |
|---|---|---|
| Code, scripts and documentation written for this project (`bb10/`, `installer/`, `tools/`, `artwork/`, `android/` outside `patches/`, the scripts in `kernel/msm8960/`, `docs/`) | Apache-2.0 | `Apache-2.0.txt`, the same text as [`LICENSE`](../LICENSE) |
| The Android device tree, `devices/classic/android/` | Apache-2.0 | `Apache-2.0.txt` |
| The kernel patch series, `kernel/msm8960/patches/`, and every file the series creates or changes | GPL-2.0-only, the licence of the kernel it applies to | `GPL-2.0-only.txt` |
| `devices/classic/android/device/gralloc-ion/q20_ion.h`, which restates part of the kernel's user-space interface | GPL-2.0-only WITH Linux-syscall-note | `GPL-2.0-only.txt`, `Linux-syscall-note.txt` |
| Patches under `android/patches/` | The licence of the project each patch changes: Apache-2.0 for the Android and LineageOS projects, GPL-2.0-only for the kernel tree | `Apache-2.0.txt`, `GPL-2.0-only.txt` |

Exceptions inside those folders:

- Files adapted from the Android Open Source Project, the Qualcomm display HAL or the Linux
  kernel keep the copyright and licence notice they came with. [`NOTICE`](../NOTICE) lists them.
- `tools/ims-probe/third_party/` holds the AMR and AMR-WB speech codecs of opencore-amr and
  vo-amrwbenc (Apache-2.0) with the copyright notices, licence files, notice files and patent
  disclaimers they came with; `tools/ims-probe/third_party/README.md` says what was taken and
  which one file is changed.
- `artwork/boot-picture/gen-logo-header.py` is Apache-2.0. The C header it writes goes into the
  kernel series and is marked GPL-2.0-only.
- The bitmap font of the boot chooser app is rendered from the DejaVu fonts. Their licence is in
  `bb10/boot-chooser-app/FONT-LICENSE.txt`.
- [`CODE_OF_CONDUCT.md`](../CODE_OF_CONDUCT.md) is the Contributor Covenant 2.1, which its
  authors publish under CC BY 4.0.

## Texts for release images

`LICENSE.qcom` and `NOTICE.qcom` are the terms under which the linux-firmware project
distributes the Adreno microcode files `a225_pm4.fw` and `a225_pfp.fw`. The microcode is not in
this repository. A kernel image that has it built in must be accompanied by these two texts;
see "GPU microcode" in [`kernel/msm8960/README.md`](../kernel/msm8960/README.md).

## Third-party components

Components that bb2droid fetches, patches or places in a release image are listed with their
licences in [`THIRD-PARTY-NOTICES.md`](../THIRD-PARTY-NOTICES.md).

## New files

A new file starts with two lines in its own comment syntax:

    SPDX-License-Identifier: Apache-2.0
    Copyright The bb2droid Authors

Files created by a kernel patch use `GPL-2.0-only`. See
[`CONTRIBUTING.md`](../CONTRIBUTING.md), "Licence headers".
