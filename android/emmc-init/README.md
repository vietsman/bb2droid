<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# q20-emmc-init: the first step of the ramdisk on the internal storage

Fork. For the installation on the internal storage ([docs/emmc-install.md](../../docs/emmc-install.md)),
Android's `system`, `vendor` and `userdata` images, and the 3 MiB firmware area with BB10's own
Wi-Fi, Bluetooth and GPU files (`firmware`), are files in BB10's partition user0, each in
several extents (BB10's file system allocates in pieces of about 124 MiB). This small static
program runs as `/init` of the ramdisk, before Android's own init (`/init.android`):

1. It mounts a tmpfs on `/dev`, proc and sysfs for itself and makes `/dev/kmsg`, `/dev/mmcblk0`
   and `/dev/mapper/control`.
2. It waits for `mmcblk0`, checks that it is the eMMC (type MMC) and reads its size.
3. It reads `/emmc.map`, the map `bb10/emmc-map verify` printed on BB10, and checks it: the format
   and its CRC-32, user0's offset and size as the phone reported them (they must lie inside the
   size read), the three files and optionally `firmware` (exactly
   3 MiB), each covered by its extents from the first sector to the last, every extent inside user0,
   no two extents overlapping. A map slot that the installer never filled (below) is named as such.
4. It checks that `system` and `vendor` start with an ext4 superblock.
5. It writes the extents of `userdata`, and nothing else, into the kernel's write fence
   (`/proc/q20_emmc`, patches 0142 and 0144 of `kernel/msm8960`, `q20_emmc=rw`) and seals it.
6. It creates the device-mapper devices `system`, `vendor`, `userdata` and `firmware`, in that
   order, so that they are `dm-0` to `dm-3`: `userdata` writable, the others read-only. The eMMC
   fstab of the Android 11 tree (`devices/classic/android-11/device/rootdir/etc/fstab.classic.emmc`,
   built with `Q20_STORAGE=emmc`) mounts the first three; `q20-boot.sh firmware-import` reads the
   firmware area from `dm-3` (on the microSD card it reads MiB 1 to 3 of the card). Without a
   `firmware` file Android starts with Wi-Fi off.
7. It undoes its mounts and runs Android's init as process 1.

When a check fails it writes `q20-emmc-init: ...` to the kernel log and sets nothing up. Android's
init then cannot mount `/system` and stops, and the watchdog restarts the phone into BB10.

## Build and use

```sh
android/emmc-init/build.sh                       # -> out/q20-emmc-init; needs a complete NDK in local/android-ndk-r27c
python3 android/ramdisk/mk-q20-ramdisk.py --debug \
    --emmc-init android/emmc-init/out/q20-emmc-init --emmc-map <map> -o <ramdisk> <ramdisk.img of the build>
```

`<map>` is the text between `MAP BEGIN` and `MAP END` that `bb10/emmc-map --offset 2883584 verify`
printed for the files on the phone. The ramdisk tool refuses a ramdisk whose fstab is not the eMMC
one.

A release cannot know a phone's map, so its eMMC ramdisk is made with `--emmc-map-slot` instead of
`--emmc-map`: `/emmc.map` is then a 16 KiB slot in a second, uncompressed archive after the gzip
one, holding only the line `BB2DROID-EMMC-MAP-SLOT 1` and zero bytes. The installer finds that line
in the boot bundle, writes the phone's verified map in its place, pads it with zero bytes (this
program stops reading at the first zero byte) and recomputes the checksums of the ramdisk segment
and of the bundle's header. A bundle whose slot was never filled starts nothing: this program says
so in the kernel log.

## Host test

```sh
sh android/emmc-init/hosttest/run.sh
```

Builds the unchanged source with the computer's C compiler (`main` renamed) and feeds its map
reader good and bad maps: with and without the firmware area, padded with zero bytes as in the
slot, an empty slot, a firmware file of another size, a wrong CRC, a missing file, overlapping
extents, an extent past user0, a gap in a file, another user0, an unknown file, a line after the
CRC. The device-mapper calls, the write fence and the mounts run only on a phone.

## Status

Run on a phone (2026-12-08, Classic SQC100-1, test kernel with `q20_emmc=rw`): the map of
three images in `/var/bb2droid/emmc` (69 extents) was accepted, the 53 userdata extents went
into the allow table and the table was sealed; dm-0 and dm-1 were mounted read-only as `/system`
and `/vendor`, and Android formatted dm-2 as ext4 and mounted it as `/data`. The ACM root shell
of the `dev` flavour showed 16 s after the handoff, and Android 11 reached the launcher.
