<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Installer

`installer/bb2droid` puts bb2droid on a rooted BlackBerry Classic from a release folder or a
release zip and removes it again. How to use it: [docs/install.md](../docs/install.md) and
[docs/removal.md](../docs/removal.md).

> **It has run on one phone, once, and only in part.** Run there: `status`,
> `install --dry-run`, `install` as an update of a card that already had the layout (`dev`
> flavour), and a second `install` that changed nothing. Not run on a device: a first
> installation that erases a whole card, `uninstall`, `--with-autostart` on a phone without a
> hook, `--wipe-android-data`, `--wipe-data`, an interrupted installation, the `standard`
> flavour, the `wifi-bt` step (the phone's Wi-Fi, Bluetooth and GPU files into the card's firmware
> area) and the stop before the app on a locked phone. Those have been exercised only against a
> fake phone on a computer (`hosttest/`). Also only against the fake phone: a release zip,
> `guided` and the macOS launcher (`tools/release/hosttest/package-test.sh`).

```sh
installer/bb2droid --help
installer/bb2droid status
installer/bb2droid install --release FOLDER|ZIP [--dry-run] [--wipe-android-data | --wipe-data]
installer/bb2droid guided --release FOLDER|ZIP
installer/bb2droid install --release FOLDER --storage emmc [--userdata-gib N] [--dry-run]
installer/bb2droid uninstall [--dry-run]
installer/bb2droid logs
```

`guided` is what the launcher of a release zip runs (`macos/install-bb2droid.command`, packed
as `Install bb2droid.command`): it asks once for the path of your SSH key and writes it into
`config`, shows `status` and a dry run, lists the phrases you will have to type, asks before it
starts, runs `install`, and when the app step finds the phone locked it asks you to unlock it
and runs `install` again. It ends with what to do next. A zip given to `--release` is checked
and its release folder unpacked into `cache/releases/` of the configuration folder before the
phone is contacted (`lib/package.py`).

On a card that already has the bb2droid layout, `install` is an update: it replaces system and
vendor and keeps the partition table, the BB10 partition and the Android user data.
`--wipe-android-data` also zeroes the start of the user-data partition, which Android then
formats at its next start; the BB10 partition and the table stay. `--wipe-data` writes the whole
card anew and loses everything on it.

It needs Python 3.8 or later (standard library only) and `ssh`. It does not need Docker, and it
builds nothing.

## Layout

| Path | What |
|---|---|
| `bb2droid` | The entry point |
| `lib/cli.py` | Command line, exit status |
| `lib/release.py` | `release.json` and the check of every release file against it |
| `lib/package.py` | A release zip: its layout, its checks, unpacking its release folder |
| `lib/guide.py` | `guided`: the installation with explanations, as the launcher runs it |
| `macos/install-bb2droid.command` | The launcher at the top of a release zip (`tools/release/package.py`) |
| `lib/transport.py` | The one way to the phone: `ssh` with your key, bound to the USB network, with its own `known_hosts` |
| `lib/install.py`, `lib/uninstall.py` | The steps, in order |
| `lib/card.py` | Writing the card through the phone |
| `lib/emmc.py` | Fork: the internal storage, the parts on the computer: sizes, the map rebuilt from the phone's records and checked, the map put into the boot bundle's slot |
| `lib/b2dlog.py` | The record lines the phone-side scripts answer in, and the log |
| `lib/profile.py` | The one supported phone and firmware build, and the sizes and SHA-256 of BB10's Wi-Fi, Bluetooth and GPU files |
| `phone/` | Scripts that run in the phone's root shell: `probe.sh` (read-only), `step.sh`, `card.sh`, `firmware.sh`, `emmc.sh` (fork), with `common.sh` in front of each |
| `sdcard/` | Card layout and write plan (`sdcard.py`), used by `lib/card.py` |
| `hosttest/` | The fake phone and the tests |

The phone-side scripts for the boot chooser and the autostart hook are with those components:
`bb10/boot-chooser/device-install.sh`, `device-remove.sh` and `bb10/autostart-hook/device-hook.sh`.

## How it works

- **Every step** checks whether the phone already is as the step would leave it, acts if not,
  verifies, and records. That is what makes a second run change nothing and lets an interrupted
  run continue.
- **The manifest** `/var/addons/bb2droid/manifest` on the phone records what was placed (path,
  SHA-256, mode), what existed before, and what was found but not placed (a hook from elsewhere).
  Removal reads it and refuses a manifest with any line or path the installer does not write.
- **The phone-side scripts** are sent on standard input to `sh -s`, so no file needs to be
  trusted on the phone for them. They answer in lines `B2D <step> key=value ...`.
- **The log** is built only from such lines whose step, keys and values match the fixed lists in
  `lib/b2dlog.py`. Anything else the phone prints is counted and dropped. No identifier can
  reach the log, because no key accepts a value of that shape.
- **The card** is written through the phone only. The device name is a constant in
  `phone/card.sh`; no disk of the computer is ever named. Ranges are sent in rising order, each
  as one stream, read back on the phone with `sha256-file -m` (which seeks; `dd skip=` is not
  used because on BB10 it reads from the start of the card), and the partition table goes last.
  On the one phone it was measured on, this took about a second per MiB.
- **BB10's Wi-Fi, Bluetooth and GPU files** (`wifi-bt` step) never pass through the computer:
  `phone/firmware.sh` copies them into the stage folder on the phone, checks each copy against
  `lib/profile.py` and makes the image of the card's firmware area (MiB 1 to 3, outside every
  partition; the format is at the top of the script) from those that match. `card.sh area`
  writes that image and reads it back. The computer gets states and hashes only. The Wi-Fi
  calibration file is the one BB10 links to from `/var/wlan/`. The GPU file is the Adreno 225
  microcode for chips of patch level 5 (`/usr/lib/graphics/msm8960/pm4_microcode_a225_v2.fw`),
  which the kernel uses only when `board_q20_gpu.chipid` names patch level 5; without it a
  normal boot is the same. Android checks every file again against its own list before it uses
  it.
- **A locked phone**: the stock app installer answers no install job while the phone is locked,
  so the `app` step first reads `isDeviceLocked` of `/pps/services/navigator/state`. When it is
  locked the run stops (exit status 3) before the app, with everything done so far kept; the
  next run continues there.
- **The chooser's app service** is started by the `finish` step, detached, the way `start.sh`
  starts it at every start of BB10; the installer then reads the chooser's own `status` and
  reports whether the service runs and whether the chooser accepts its run folder.
- **Authentication** is your SSH key, passed to `ssh -i`. The installer never opens the key
  file and never asks for the device passcode.

## The internal storage (fork)

`--storage emmc` puts Android on the phone's internal storage instead of the card
([docs/emmc-install.md](../docs/emmc-install.md)). The release must carry `emmc-map`; its
`boot.bundle` and `vendor.img` are then the eMMC ones (`lib/release.py`, `has_emmc()`). Nothing of BB10 is changed:
Android's images are four files in BB10's own data partition, `/var/bb2droid/emmc/system.img`,
`vendor.img`, `userdata.img` (`--userdata-gib`, 1 to 12, default 4; fixed once made) and
`firmware.img` (the 3 MiB firmware area). The steps, after `tools` (which then brings `emmc-map`
and leaves the boot bundle for later), `firmware` and `sticky`:

- **emmc**: `phone/emmc.sh` creates the files with `emmc-map prepare` (full size, in-place mode,
  no data written), writes system and vendor through the file system in runs of 64 MiB and reads
  each run back; a run that is already there is not sent again. A new userdata starts with a zero
  MiB, so Android formats it. The script writes only into those four regular files, never into a
  device node, and checks that every range lies inside the file.
- **wifi-bt**: BB10's Wi-Fi, Bluetooth and GPU files, composed on the phone as for the card
  (`firmware.sh compose`), into `firmware.img`.
- **emmc-map**: `emmc-map verify` reads every sector of system, vendor and firmware back through
  the partition and through the whole user area and compares them with the files; userdata only
  at the start and end of each extent (`--sample`: its contents are Android's). The map comes back
  as records, is rebuilt here and accepted only when its CRC-32 and SHA-256 are the phone's. A run
  whose map is unchanged and recorded skips the read-back.
- **bundle**: the release's eMMC boot bundle with the map written into its slot
  (`lib/emmc.py fill_slot`: only the slot and two checksums change), placed together with the map
  by `device-install.sh bundle`; the chooser's setting `storage=emmc`, which makes it re-check the
  map before every start of Android.

`uninstall` deletes the four files and `/var/bb2droid` (when the installer made it); BB10 gets the
space back. `status` says where Android is. `--wipe-android-data` (and `--wipe-data`) zero the start
of userdata. A file of another size than the release needs is refused: `uninstall`, then install
again. The fake phone runs it with a stand-in for `emmc-map` (`hosttest/make_fixture_release.py`,
class `Emmc` of the tests). The steps were first run by hand on a phone
([docs/emmc-install.md](../docs/emmc-install.md)), then through the installer: run on a phone on
2026-12-08 through the desktop installer
([docs/emmc-install-guide.md](../docs/emmc-install-guide.md)): every step placed, the map proved
on the phone, and two repeated runs that changed nothing. That phone's app installer did not take
the unsigned app, hence `--without-app`; and BB10's `/tmp` (`/dev/shmem`) holds no folders, which
the quick map check had assumed.

## Tests

```sh
installer/hosttest/run.sh              # all of them
installer/hosttest/run.sh -k Resume    # one group (unittest arguments)
```

Needs `python3`, a C compiler and a ksh. No container, no phone, no network.

A release zip, `guided` and the macOS launcher are tested with the same fake phone by
[`tools/release/hosttest/package-test.sh`](../tools/release/hosttest/package-test.sh)
([`tools/release/README.md`](../tools/release/README.md), "Test").

The fake phone is a folder plus a real ksh. `hosttest/fake-phone/ssh` takes the place of `ssh`
through `BB2DROID_SSH`, puts every phone path under the folder, and runs the unchanged
phone-side scripts. The card is a sparse file. `sha256-file` is the real program, built for the
computer. A release folder with stand-in files is made by `hosttest/make_fixture_release.py`.

The fake is kept to what was seen on a phone (`hosttest/fakephone.py` lists it, and the
`Fidelity` tests hold it there):

- a phone-side script finds only the commands BB10 has. There is no `rmdir`, `printf`, `head`,
  `tr`, `uniq`, `paste`, `id`, `strings`, `xargs`, `find`, `od`, `tee`, `diff` or `seq`; `grep`
  has no `-o` and no `-A`, no `\|` and no empty pattern; `date +%s` prints `%s`; `cksum` of
  standard input prints three fields;
- the battery level is in the `BatteryInfo` value of `/pps/services/BattMgr/status`;
- the stock app that holds the autostart hook has dots in its folder name;
- `/var/rootdata/bb2droid` does not exist before an installation;
- the stock app installer gives no result for a package path longer than 48 characters, and
  none for an install while the phone is locked (`isDeviceLocked` other than `notLocked`); it
  does answer an uninstall then;
- BB10 keeps links in `/var/wlan/` to the Wi-Fi files it loads; the Wi-Fi and Bluetooth files
  under `/lib/firmware/` are stand-ins with the real names, and the stock image's calibration
  file of another hardware variant is there too;
- the GPU microcode under `/usr/lib/graphics/msm8960/` is a stand-in with the real name, next to
  four other microcode files of the same GPU, which are not taken (the stand-ins all have the
  same size, so only the name tells them apart).

A test also reads every script that runs in the phone's shell (the installer's, the boot
chooser's, the developer tools') and fails on a command or an option from that list.

What the fake shows: the order of steps, what is written where, idempotence, continuing after a
failure at each step, refusals, what removal leaves, what reaches the log.

What it cannot show, and what therefore is known only as far as a run on a device has gone:

- whether BB10's `ksh`, `awk`, `ls`, `df`, `dd`, `mount` and `umount` behave as the scripts
  assume (the fake uses the computer's). The paths taken by `status`, `install --dry-run` and an
  updating `install` have run on a phone; those of `uninstall`, of a first installation and of
  placing the hook have not;
- how the card's device node behaves beyond what that update did (`sha256-file -m`, `-z` and
  `dd seek=` worked there);
- the stock app installer, PPS, trust registration and ownership on a real file system (the fake
  imitates them);
- the real boot chooser (`boot-chooser.sh`), which the fake replaces with a stand-in for
  `enable`, `disable`, `set`, `serve` and `status`; its own host test is
  `bb10/boot-chooser/host-test.sh`;
- the SSH connection itself (a test checks the options given to `ssh`, not a connection);
- how BB10's `ls -ln` shows the links in `/var/wlan/` (the script takes the last field after
  `->` as the target), whether they are there right after a restart, and `dd` from `/dev/zero`
  with the block sizes `firmware.sh` uses.
