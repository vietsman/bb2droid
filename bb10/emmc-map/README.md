<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# emmc-map: where Android's image files lie on the eMMC

`emmc-map` is a BB10 (QNX armle-v7) command-line tool for the installation on the internal
storage ([docs/emmc-install.md](../../docs/emmc-install.md)). It creates the image files in
BB10's data partition, finds out which eMMC sectors each file occupies, and proves it by reading
those sectors back. It never writes to a device.

It uses [`bb10/common/toolio.h`](../common/toolio.h) for its output, like the other BB10-side
tools.

## How it fits the installation

Android's `system`, `vendor` and `userdata` images are ordinary files in `user0`, the QNX6 file
system that holds BB10's data. Linux cannot read QNX6, so it reaches them as raw sectors through
`dm-linear` devices built from an extent map. This tool makes that map on the phone:

1. `prepare` creates each file, sets the file system's in-place mode on it (no copy-on-write) and
   grows it to its full size without writing data.
2. The installer writes the image into the file without truncating it (`dd conv=notrunc`).
3. `verify` maps the files and reads every extent back; only a verified map is used to boot.
4. Before every launch the boot chooser runs `map` and compares the result with the map in the
   boot bundle.

## Commands

```
emmc-map [-l logfile] [--offset <sectors>] <command>
```

| Command | What it does |
|---|---|
| `prepare <file> <bytes>` | Creates the file (it must not exist), sets `QNX6FS_EMODE_INPLACE`, grows it to `<bytes>` (a multiple of 512) with `DCMD_FSYS_PREGROW_FILE`. A failure removes the file again |
| `map <file>...` | Up to 8 files: asks the file system where each part of each file lies (`DCMD_FSYS_MAP_OFFSET` with `FS_BMAP_DEVICE`) and prints the map |
| `verify <file>...` | As `map`, then reads every extent from the partition node and from the whole user area node at the absolute sector, and compares both with the file read through the file system. Prints the map only if all of it matches |
| `space <folder>` | Free and total bytes of the file system holding the folder |

The partition's first sector comes from the driver (`DCMD_BLK_PARTENTRY`). The eMMC's partition
table is RIM's own format ([docs/research/emmc.md](../../docs/research/emmc.md)), so that value
is not taken on trust: `verify` reads every extent at `offset + position` through
`/dev/emmc/uda0` as well. If the driver does not report the offset, `--offset` gives it, and
`verify` proves it the same way.

Every line is written unbuffered. The last line is always
`EMMCMAP RESULT rc=<exit code> <verdict>`. With `-l` every line also goes to the log file, opened
`O_APPEND|O_SYNC`; the log must be a regular file or not exist yet.

| Exit code | Meaning |
|---|---|
| 0 | success |
| 1 | usage error |
| 2 | a call failed (open, devctl, read); errno is in the output |
| 3 | negative result: the eMMC does not hold the file's bytes where the map says, or `prepare` did not reach the size |
| 6 | refused: a file not on `/dev/emmc/user0`, files on different devices, a size or extent that is not whole sectors, an extent past the end of the partition, more than 4096 extents in a file, an unknown partition offset, a log that is not a regular file |

## The map

Printed between `MAP BEGIN` and `MAP END`:

```
BB2DROID-EMMC-MAP 1
device /dev/emmc/user0 offset 2883584 size 27893760
file system.img bytes 4194304 inplace 1
extent system.img 0 19398656 4096
extent system.img 4096 19529728 4096
crc32 85f78a8c
```

- `device`: the partition node, its first sector on the eMMC and its size in sectors.
- `file`: one line per file, its size in bytes and whether in-place mode is set on it.
- `extent <name> <file sector> <eMMC sector> <sectors>`: sectors are 512 bytes; the eMMC sector
  is absolute (the partition's offset plus the position inside it). Neighbouring pieces that are
  contiguous on both sides are merged into one line.
- `crc32`: CRC-32 (the one of zlib) of every line above it, newlines included.

## Why it does not write to a device

- Every `open()` carries `O_LARGEFILE`: without it QNX refuses files past 2 GiB (`prepare` of a
  6 GiB file failed with EFBIG on the phone).
- The only `open()` with write access is in `prepare`, with `O_CREAT|O_EXCL`: it creates a new
  file and cannot open anything that exists, a device node included. `prepare` writes no data
  either; the size comes from `DCMD_FSYS_PREGROW_FILE`.
- Every other `open()` is `O_RDONLY`, apart from toolio's log, which must be a regular file.
- There is no `mmap`, no `pwrite`, no `ftruncate` and no I/O privilege.

`build.sh` re-checks this on the linked image at every build: an allow list of imported symbols, no
privileged or coprocessor instruction anywhere, the flags of every `open()` call site (only
`O_RDONLY|O_LARGEFILE`, the log's and `prepare`'s create, each writable value once), `write()` called only by
toolio's output, `unlink()` only after a failed `prepare`, and exactly six `devctl()` call sites.

The executable is linked with the project's own start-up code ([`bb10/common`](../common/README.md)),
and the build fails if its link map shows anything taken from the BB10 SDK other than the
reference to `libc.so.3`.

## Build

```
bb10/emmc-map/build.sh
```

Inputs under `local/` as for the other BB10 tools ([docs/building.md](../../docs/building.md)):
the BB10 NDK sysroot, Android NDK r23c, and optionally the phone's `libc.so.3` for the import
check. Output: `bb10/emmc-map/out/emmc-map` and its SHA-256.

## Host test

```
bb10/emmc-map/hosttest/build-and-run.sh
```

A logic test only: it builds the tool natively for Linux in the `bb2droid-bb10-build` container
against [`hosttest/shim/shim.h`](hosttest/shim/shim.h). The eMMC partition is a sparse file; when
the tool asks where a file lies, the shim chooses a place and copies the file's bytes there, as a
file system would have stored them. The cases cover the map format and its CRC, merging,
fragmented files, a corrupted extent, a wrong partition offset, `--offset`, every refusal and the
cleanup after a failed `prepare`. It says nothing about QNX6, the real eMMC driver or whether the
sectors of `user0` are stored unencrypted; the first `verify` on the phone answers that.

## Status

Built and host-tested. Not yet run on a phone.
