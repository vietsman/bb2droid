<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Third-party speech codecs used by ims-call

Source files copied from two upstream release archives, so that `ims-call` can encode and
decode AMR and AMR-WB. Each folder keeps the upstream paths, licence and notice files. Only C
sources and headers were taken: no build scripts, no assembly, no test programs. `../codecs.sh`
compiles them; nothing in these folders is run.

| Folder | Upstream | Version | Licence | Used for |
|---|---|---|---|---|
| `opencore-amr/` | opencore-amr, <https://sourceforge.net/projects/opencore-amr/> (PacketVideo's OpenCORE codecs from the Android Open Source Project, with wrappers by Martin Storsjo) | 0.1.6, `opencore-amr-0.1.6.tar.gz`, SHA-256 `483eb4061088e2b34b358e47540b5d495a96cd468e361050fae615b1809dc4a1` | Apache-2.0 (`opencore-amr/LICENSE`, `opencore-amr/opencore/NOTICE`) | AMR encoder and decoder, AMR-WB decoder |
| `vo-amrwbenc/` | vo-amrwbenc, same project page (VisualOn's encoder from the Android Open Source Project, with a wrapper by Martin Storsjo) | 0.1.3, `vo-amrwbenc-0.1.3.tar.gz`, SHA-256 `5652b391e0f0e296417b841b02987d3fd33e6c0af342c69542cbb016a71d9d4e` | Apache-2.0 (`vo-amrwbenc/COPYING`, `vo-amrwbenc/NOTICE`) | AMR-WB encoder |

What was taken:

- `opencore-amr/`: `LICENSE`, `README`, `opencore/NOTICE`, `opencore/README`,
  `opencore/codecs_v2/audio/gsm_amr/patent_disclaimer.txt`; `amrnb/wrapper.cpp`,
  `amrwb/wrapper.cpp` and the headers beside them; `oscl/*.h`; under
  `opencore/codecs_v2/audio/gsm_amr/` every header and the `.cpp` files that upstream's
  `amrnb/Makefile.am` and `amrwb/Makefile.am` compile (the ones those files list as excluded
  are not here). The `.cpp` files are compiled as C, as upstream's `--enable-compile-c` does.
- `vo-amrwbenc/`: `COPYING`, `NOTICE`, `README`, `amrwbenc/NOTICE`,
  `amrwbenc/patent_disclaimer.txt`, `common/NOTICE`; `wrapper.c`, `enc_if.h`,
  `common/cmnMemory.c`, `common/include/*`, `amrwbenc/inc/*` and the `amrwbenc/src/*.c` files
  that upstream's `Makefile.am` compiles (no `asm/`).

One file differs from upstream:
`opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/dec_gain2_amr_wb.cpp`. The loop
that moves the decoder's history of past gains down by one place copied only one element, so
the history the bad-frame handling takes its median from stayed empty and a lost frame came out
as silence. The loop now moves all elements, as the erasure branch of the same function and
3GPP TS 26.173 do. The change is marked in the file. Decoding of frames that arrive is not
affected (`hosttest/media_test.c` has the checks).

The codecs implement 3GPP AMR (TS 26.073) and AMR-WB (TS 26.173). Both upstream packages carry
a `patent_disclaimer.txt`; it is kept here and applies.
