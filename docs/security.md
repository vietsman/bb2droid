<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# Security status

bb2droid in its present state is a development system. It is not hardened, and a phone running
it should not hold data you need to keep private. This page lists what is weak, specifically, on
both the Android side and the BB10 side.

Statements here are read from the source in this repository unless marked otherwise. "Not
verified" means the behaviour has not been observed on a phone.

To report a vulnerability, see [Reporting a vulnerability](#reporting-a-vulnerability).

## Summary

| Area | State |
|---|---|
| Android build type | `userdebug` |
| Image signing | `dev`: public AOSP test keys. `standard`: the builder's own keys, required by the build (no `standard` image has been built yet) |
| SELinux | Permissive; neverallow checks ignored at build time |
| Verified boot | None. Boot state reported as `orange` |
| User data | Unencrypted ext4 on a removable card |
| Key storage, lock-screen credential check | Software only, no hardware backing |
| adb | Unauthenticated with the debug ramdisk of the `dev` flavour. The plain ramdisk, the default, keeps stock adb authorisation (not verified on a phone) |
| USB root shell | Only a `dev` image opens it, with `development.json`. The test kernel opens one when no ramdisk is passed |
| Kernel | Linux 3.4.113 with 2014-era GPU, ION and Wi-Fi drivers. `/dev/mem` in the test configuration; the release configuration has none (not booted on a phone yet) |
| Bluetooth | In every image by default, off until the user turns it on; once on, a remote attack surface ([Wi-Fi and Bluetooth](#wi-fi-and-bluetooth)) |
| BB10 side | Stays rooted; any BB10 app can become root |

Every boot of a phone so far used a `dev` image, the debug ramdisk, the test kernel and the command
line of `development.json`. What this page says about the `standard` flavour, the plain ramdisk and
the release kernel is read from the source and checked by host tests only.

## Android side

### Build and signing

- The only build target is `lineage_classic-userdebug`. A `userdebug` build contains the `su`
  SELinux domain and honours `androidboot.selinux=permissive`.
- Images of the `dev` flavour are signed with the **public AOSP test keys** unless the builder
  gives a key folder. Anyone can sign an app or an update with them. An app signed with the
  platform test key can share the system user id and obtain signature-level permissions.
- `standard` images are signed with a key folder of the builder's own
  ([`android/README.md`](../android/README.md), "Signing keys"); the build refuses the AOSP test
  keys and two equal certificates for them, and `tools/release/assemble.py` refuses a `standard`
  release whose images or build record show a test key. Apps whose source folder carries a
  certificate of its own stay signed with that public key; `release-info.txt` lists them. Such
  an image reports `ro.build.tags=dev-keys`. No `standard` image has been built yet.
- The base is LineageOS-UL's fork set for Android 12L on old kernels. The build merges the
  official LineageOS `frameworks/base` up to a pinned commit to pick up later security
  backports; the other forks are as their upstream left them. The base manifest is not pinned.

### SELinux

- Both boot configurations pass `androidboot.selinux=permissive`. Nothing is enforced.
- `BoardConfig.mk` sets `SELINUX_IGNORE_NEVERALLOWS := true`.
- An enforcing policy has not been written. Under permissive mode, the SELinux labels mentioned
  below restrict nothing.

### Verified boot and the ramdisk

- There is no verified boot, no dm-verity and no AVB. Nothing checks the images on the card. The
  boot chooser recognises the card only by a fixed disk signature, which is not a secret.
- Both boot configurations pass `androidboot.verifiedbootstate=orange`. With it, init accepts
  the debug properties of a debug ramdisk.
- `android/ramdisk/mk-q20-ramdisk.py` makes a plain ramdisk by default (the build's, repacked)
  and a **debug ramdisk** with `--debug`, for the `dev` flavour only: `ro.adb.secure=0` (adb
  without host authorisation), `persist.sys.usb.config=adb`, `ro.debuggable=1`, and core
  services marked non-fatal so that a crashing service does not reboot the phone. The plain
  ramdisk adds none of this. A phone has only been booted with the debug ramdisk.

### The two boot configurations and the USB port

| Configuration | USB |
|---|---|
| `devices/classic/boot/default.json` | No USB serial shell switch. The port follows Android's own USB rules. **This configuration has never been run on a phone**; whether Android boots with it and what the port then does is not verified |
| `devices/classic/boot/development.json` | Adds `androidboot.q20.usb=acm`. In a `dev` image, init turns the port into a serial port and runs a **root shell on it without authentication**, restarted whenever it exits. It is available to whoever connects a cable, before `/data` is mounted and while the screen is locked. A `standard` image never starts that shell, whatever the command line says (not verified on a phone) |

Two things `default.json` does not close:

- With the debug ramdisk of the `dev` flavour, adb is unauthenticated.
- The test kernel configuration (`q20_android_test_defconfig`), the only one that has booted
  Android so far, has a built-in ramdisk whose `/init` opens a root shell on the USB serial port
  **when no Android ramdisk is passed**. It does not read `androidboot.q20.usb`. Only
  `q20init.usb=off` on the command line turns it off, and neither configuration sets that. The
  release configuration `q20_android_defconfig` has no built-in ramdisk, and the boot bundle
  script refuses to make a bundle for it without an Android ramdisk.

With the test kernel, the first key presses and touch reports after boot go to the kernel log
(`CONFIG_Q20_INPUT_LOG`; `q20_kbd=full`, `q20_touch=on`, `q20_tpad=on`). The release kernel has
no such log, and `make-atags.py` refuses the `debug` words of `q20_touch=` and `q20_tpad=` for
it. Both configurations also ask for selected logcat lines to be copied into the kernel log
(`androidboot.q20.logkmsg=1`), which only a `dev` image does, and set `ignore_loglevel`. The
kernel log is kept in preserved memory and can be read from BB10 after a reset, so with the test
kernel a passcode typed right after boot can end up readable there. The release kernel lets only
privileged readers see the kernel log (`CONFIG_SECURITY_DMESG_RESTRICT`).

Both set `q20_wdt_max=0`: a hung Android whose kernel still runs is never reset by the AP
watchdog. `tools/release/assemble.py` refuses that, the USB shell switch, `logkmsg=1` and the
`debug` words for a `standard` release, so neither file can be used for one as it is.

### User data

- `/data` is plain ext4 on partition 4 of the microSD card. The `fstab` has no encryption flag
  and the 3.4 kernel has no file-based encryption. Whoever holds the card can read everything.
- The card's first partition is writable from BB10 apps and from Android.
- KeyMint and Gatekeeper are the AOSP software implementations. Keys and the lock-screen
  credential verifier are not protected by hardware.
- In `dev` images a device overlay disables the lock screen for users who have not set a screen
  lock. `standard` images keep the stock lock screen (not verified on a phone).

### The key-mapping app and its root helper

- The app `Q20Keys` (`devices/classic/android/device/keysapp`) is signed with the platform key
  and runs as the **system user** (`android.uid.system`), so that it can set the properties
  `persist.q20.key.*`.
- Changing any of those properties starts `/vendor/bin/q20-keys.sh`, an init service that runs as
  **root with `seclabel u:r:su:s0`**. A resident instance of the same script reads key events
  and acts on them: it sends key codes, starts the launcher activity of a named package, closes
  the focused task, or toggles the ringer mode.
- **`persist.q20.key.*` has no entry in the device's `property_contexts`.** The properties take
  the default label, and with SELinux permissive any process allowed to set properties can write
  them. The helper validates each value against a fixed list (16 action words, a key code, or
  `app:` plus a package name), which limits the result to "send a key" or "open an installed
  app".
- A root shell script in the `su` domain as a permanent service can exist only in a `userdebug`
  build.

Other init services in the device tree also run as root in the `su` domain: the boot helper
`q20-boot.sh` in several roles, the USB shell and its guard, the log copier, a GPU test started
only by a boot switch; the last four start only in a `dev` image. The sensors service is given the `input` group, so it can read every
input device, keyboard and touch screen included.

### The hardware test app

Every image, `standard` included, carries the hardware test app `org.bb2droid.hwtest`
(`/vendor/app/Q20HwTest`, launcher entry "Q20 Hardware Test"), built from
[`tools/hwtest-app`](../tools/hwtest-app/README.md) by the Android build. What it can do, read
from its manifest and source:

- It is an ordinary app: its own user id, no `sharedUserId`, not privileged, not platform-signed.
  The build signs it with its default key (`releasekey` of the key folder; the AOSP test key in a
  `dev` build without one), which it shares with every other app that names no certificate; it
  asks for no signature permission, so that gives it nothing.
- Permissions: `VIBRATE`, `HIGH_SAMPLING_RATE_SENSORS`, `ACCESS_NETWORK_STATE`,
  `ACCESS_WIFI_STATE`, and `RECORD_AUDIO`, a runtime permission it asks for on its audio screen.
  No `INTERNET`, location, storage or Bluetooth permission.
- One exported component, the launcher activity, which reads nothing from the intent that starts
  it. No service, provider or manifest receiver.
- It reads the input events of its own window, the sensors, battery, Wi-Fi and Bluetooth state,
  build properties and world-readable `sysfs` files (thermal zones, backlight, CPU clocks). It does
  not read the serial number, MAC, Bluetooth or IP address, or the Wi-Fi network name. No root, no
  shell commands, no writes to settings or files.
- It logs nothing and writes no file. Keys, touch positions and the text of its keyboard test
  field are only drawn on the screen; that field keeps no saved state and is excluded from
  autofill and content capture. The five-second microphone test stays in memory.

`android/hosttest` checks the manifest, the module definition and the absence of logging, file,
process and network calls in the source. What remains: an extra launcher entry and exported
activity in every image; like any app, its last screen may appear in the recent-apps thumbnail
the system keeps; a granted microphone permission stays until revoked. The app cannot be
uninstalled, only disabled in Settings. Not verified on a phone with the app built this way.

### App signature spoofing

LineageOS-UL's `frameworks/base` carries an "app signature spoofing" change. It adds the
permission `android.permission.FAKE_PACKAGE_SIGNATURE`, with protection level `dangerous`: once
a user grants it, an app can present another app's signature to the system, which is how a
free reimplementation of Google's services passes as the original. It also lets a malicious app
do the same.

bb2droid does not need it. `android/patches/series.txt` applies that change **in reverse**, as a
`recommended` step that `apply-patches.sh` runs by default, so an image built as documented does
not have the permission. The patch file is in the repository only for that purpose. Not
verified: that the permission is absent from an image built from this tree, and a build from the
alternative manifest for the official LineageOS base, which was never built.

### Kernel

- Linux 3.4.113, long out of support, with the kgsl GPU driver, ION and the bcmdhd Wi-Fi driver
  of that period. The GPU user-space driver is a closed binary built for Android 4.4.
- The test configuration enables `/dev/mem`, logs the first input events and leaves the kernel
  log readable without privileges. The release configuration has none of these; it has not been
  booted on a phone yet.
- `/dev/kgsl-3d0` is mode `0666`; `/dev/ion` is `0664`. Per-process GPU page tables are switched
  on by the boot configurations (`kgsl.perprocess=1`).
- The display and GPU IOMMUs are switched off.
- debugfs is mounted in `dev` images; `standard` images do not mount it.
- The series adds root-writable `/proc/q20_*` control files with large effects (clock requests
  to the power manager, watchdog control). Some world-readable ones print physical addresses.
- The kernel holds the TrustZone watchdog token material in memory for as long as it runs.
- The magnetometer's `cal` attribute (AMI306 serial number) is 0400 (root only) since kernel
  patch 0069 (not verified on a phone).
- Wi-Fi uses a fixed, locally administered address per phone; there is no per-network address
  randomisation. Regulatory transmit power limits are not configured.

### Wi-Fi and Bluetooth

- Bluetooth: the stack is in every image by default and off until the user turns it on
  (`def_bluetooth_on=false`); once on, it is a remote attack surface like on any phone (the
  LineageOS 19.1 stack, with BB10's BCM4334 patch or the chip's ROM firmware). The address is a
  random locally administered one kept in `/data`; it is printed to logcat by the HAL and libbt
  at every switch-on (not collected by any tool of the project). Not verified on a phone in this
  form.
- Wi-Fi and Bluetooth firmware: the files live in MiB 1 to 3 of the card, outside every
  partition; only root (BB10 or Android) can write there (on BB10, that the card's device node is
  root-only has not been checked on a phone). Android takes a file only when its SHA-256 and
  size are in the vendor image's list, and keeps the copies in a read-only tmpfs. The import runs
  in the `su` domain (userdebug); an enforcing policy needs a domain of its own with read access
  to the whole card (`root_block_device`). Not verified on a phone.

### Google apps

Not in any image by default. If you add them at build time, Google's services are installed as
privileged apps, as on any Android device with them.

### WebView

- The system WebView is LineageOS's prebuilt Chromium with a few instructions changed
  (`devices/classic/android/device/webview`), so that it can use the Adreno 225. It is signed with
  the image's default key like the stock module. Security fixes for it arrive only with a new
  image: Google Play cannot update this package, and the overlay `Q20WebViewProviders` stops
  Android from switching to Google's WebView. Each WebView update needs the change made again
  before it can ship.
- WebGL, WebGL 2 and WebGPU stay off for web pages in both flavours: the changed WebView always
  reports them as blocklisted or disabled, whatever the GPU lists and command-line switches say,
  and Chromium's GPU service then refuses every WebGL context. Page scripts cannot send shaders or
  GL commands to the driver. Not verified on a phone.
- What remains is the compositor's own use of GL: every app that shows a web page drives the
  2014-era GPU driver from its own process to composite tiles and video frames, as hwui already
  does for the rest of the screen. Page content reaches the driver only as pixels (tiles are
  rastered on the CPU) and as decoded video frames.

## BB10 side

### The phone stays rooted

bb2droid requires a phone rooted with AutoRoot and does not undo that. What follows was observed
on the phone this project was developed on and is a property of the rooting method, not of
bb2droid:

- helper programs installed by the rooting tool let **any app become root**;
- a root SSH server listens on the phone;
- the system accepts unsigned apps;
- the root boot chain registers the add-ons' files as trusted for execution at each boot.

`tools/hardening` holds an optional, unsupported script that tightens one of these points.

### What the boot chooser adds

- A root service at every boot (`/var/addons/bb2droid`), and a resident root process that waits
  for requests from the app.
- The loader, which can stop the operating system, and `physmem-read`, which reads physical
  memory, are registered as trusted at every boot while the boot chooser is enabled.
  `boot-chooser.sh disable` reduces the trust list to the script alone.
- The app is unprivileged and unsigned. It can only write requests to one PPS object that is
  writable by the app's group; the boot chooser checks every request against allow-lists. With
  `go_confirm=app`, the default, a real start is confirmed only on the app's own screen;
  `go_confirm=system` adds a system dialog that an app cannot imitate.
- The add-on's folders must be owned by root with mode `0700`; the start script does nothing
  otherwise. Expected hashes of the tools and the bundle are kept there and are checked before
  each use.
- **There is no check of the tools against known-good hashes held by the project.** The hash
  list on the phone is computed by the installer from whatever was built. A tool build that is
  new to the phone has never run there. Do the first start by hand and as a rehearsal
  (`armed=0`, the state after installation), and enable automatic start only after a real start
  has succeeded.
- `/var/rootdata` is world-writable without the sticky bit on a stock phone. The boot chooser
  refuses to export the watchdog state unless the folder is protected (`chmod +t`), because
  another process could otherwise swap its run folder.
- **During app installation the app package is a file with mode `0666`** directly under
  `/var/rootdata/bb2droid-install`, and the installer job object is created with mode `666`. The
  stock installer did not respond to stricter modes. The file is world-writable by its mode;
  the SHA-256 of the copy is compared before it is handed to the installer, and the file is
  deleted afterwards. The window between that comparison and the installer reading the file is
  not closed.
- The card markers are protected by a keyed hash. The key (`state/marker.key`) is a secret of
  that phone. A marker without a valid token is ignored, except the one that can only keep the
  phone on BB10.

### TrustZone watchdog state

To keep the phone alive after QNX stops, bb2droid has to send the watchdog pets the stock
software would have sent. `tzwdt-state` reads the stock daemon's counter and recomputes its hash,
read-only, and exports the state to a root-only file that is copied and deleted at once. The
loader passes it to the kernel, which wipes the hash from the hand-over block after reading it
and never prints it. The token material is specific to one boot.

### PMIC watchdog

The boot chooser pauses the PMIC watchdog with the stock command just before the launch. Linux
arms it again. If a launch is aborted the chooser turns it back on, and the removal script does
the same.

### What the autostart hook does to a stock process

The hook is a library placed in the private library folder of one stock app. BB10 starts that
app's headless process at every boot, and the process then loads the hook **instead of the
system logging library**. The hook passes logging calls through to the real library and sends
one invocation that starts BlackBerry World's service. No stock file is replaced, but code from
this project runs inside a stock process, with that process's (unprivileged) identity, at every
boot.

The hook has a boot-loop failsafe ([`bb10/autostart-hook/README.md`](../bb10/autostart-hook/README.md)):
it counts its starts in `/var/rootdata/bb2droid-autostart-hook.count`, stops starting the root
boot chain after three starts in a row that did not stay up ten minutes, and skips a start while
Volume Down is held. Only the root side deletes the count, and it never opens it. The folder is
world-writable; with its sticky bit (set by the installer) only the hook's user and root can
delete or replace the file. Another app could still switch the hook off by putting a file of its
own under that name, and with the sticky bit cleared it could delete the count and keep the
failsafe from stopping a fault. The failsafe is tested on the computer only, and the installer
places the hook only on request.

### Preserved memory

Reserving the project's objects takes space in a region that stock components also use for crash
records. A stock component that reserves later than usual may not fit.

## Minimum bar for a standard image

A `standard` image, the flavour meant for people other than developers, must meet items 1, 2, 3,
4, 5, 11, 13 and 15 below. Items 6 to 9 and 14 stay below the bar: they remain weaknesses
documented on this page. The `standard` flavour also applies part of item 12 (debugfs not
mounted) and keeps the stock lock screen, the setup wizard and the screen timeout.

"Tooling" means the Android build or `tools/release/assemble.py` enforces the item, checked by
host tests. **No item has been verified on a phone, and no `standard` image or release has been
made yet.**

| # | Requirement | State |
|---|---|---|
| 1 | Signed with the project's own release keys, kept outside the repository | Required. Tooling: the build refuses a `standard` image without a key folder, with the AOSP test keys or with two equal certificates; `assemble.py` refuses a test-key platform signer, `ro.build.tags=test-keys`, and a build record without own keys or with an app signed from the AOSP test folder. Apps whose source folder carries its own certificate are listed, not refused |
| 2 | No USB root shell: `default.json`, verified on a phone | Required. Image: a `standard` image never starts the shell. Tooling: `assemble.py` refuses `androidboot.q20.usb=` on the command line. `default.json` has never been booted |
| 3 | Non-debug ramdisk by default; adb requires host authorisation | Required. The ramdisk tool makes the plain ramdisk by default; `assemble.py` makes the plain one for `standard` and refuses a debug ramdisk. adb as in stock LineageOS `userdebug`. Never booted with it |
| 4 | A kernel configuration without `/dev/mem`, without the built-in shell and without input logging | Required. `q20_android_defconfig`; `assemble.py` checks the kernel's configuration. Never booted |
| 5 | No key or touch events in the kernel log; logcat not copied to the kernel log | Required. The release kernel has no input event log and restricts the kernel log; a `standard` image never starts the logcat copy; `assemble.py` refuses `androidboot.q20.logkmsg=1` and the `debug` words of `q20_touch=`/`q20_tpad=`. Both boot configurations still carry `logkmsg=1` |
| 6 | A property context for `persist.q20.key.*`; the key helper in its own SELinux domain | Documented weakness. Default label; `su` domain |
| 7 | The key-mapping app without the system user id | Documented weakness. Runs as system |
| 8 | SELinux enforcing | Documented weakness. Permissive; no policy written |
| 9 | A `user` build | Documented weakness. `userdebug` only |
| 10 | A stated position on unencrypted user data: an encryption option, or a prominent warning | Unencrypted, documented here. Whether the installer must state it is open |
| 11 | A finite watchdog deadline so that a hung Android returns to BB10 | Required. Tooling: `assemble.py` refuses `q20_wdt_max=0`. No value has been chosen; both boot configurations have `0` |
| 12 | Root-only modes and input limits on the `/proc/q20_*` control files; debugfs not mounted | debugfs: a `standard` image does not mount it. The `/proc/q20_*` modes are a documented weakness |
| 13 | Tool hashes pinned by the release, checked by the installer | Required. `release.json` lists every file of a release with its SHA-256, and the installer checks them |
| 14 | The app package not world-writable during installation, or the window closed | Documented weakness. Mode `0666` |
| 15 | The hardware test app an ordinary app that logs nothing ([above](#the-hardware-test-app)); the Wi-Fi debug settings absent from the standard image | Required. The app is in every image, built from source and signed with the image's default key; `android/hosttest` checks that its manifest has no shared user id, no `INTERNET` and only the launcher activity exported, that its module names no certificate or privilege, and that its source has no logging, file, process or network calls. The build record's device tree state covers its source, so `assemble.py` takes a `standard` image only with the repository's app. The device tree sets no Wi-Fi debug options; that the kernel's Wi-Fi driver is a debug build ([status.md](status.md)) is not covered here |

Items 8 and 9 depend on each other and on item 6, and are the largest pieces of work. Also
stated on [status.md](status.md) and not part of the bar: no verified boot, software key storage,
the age of the kernel and the GPU driver, and the rooted BB10 side.

## Reporting a vulnerability

Do not open a public issue for a security problem. Follow [SECURITY.md](../SECURITY.md), which
points to GitHub's private vulnerability reporting for this repository.

The weaknesses listed on this page are known and do not need a private report. Improvements to
them are welcome as ordinary issues and pull requests.
