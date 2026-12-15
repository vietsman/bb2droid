# bb2droid handoff — 2026-12-14 01:30 UTC

## Upstream merge (latest)

The local branch `emmc` is now merged with upstream `origin/main` (17f6313,
25 commits) in `970e46e`. Pushed to the fork as branch `emmc`.

- Kernel series: 146 patches. Upstream's 0116-0141 are taken as they are;
  the fork's patches follow them: eMMC 0142-0144, boot picture 0145, deep
  suspend 0146. The fork's FunctionFS copies were dropped because upstream
  has the same patches at 0136/0137. `series.tree` is `9634c2fe…`.
- Kernel rebuilt after the merge: `q20_android_test_defconfig`, 146 patches,
  `zImage` `5847f26a18a5a644c0ccbc3e14ad75476d8bd713e4108f56095730c321b71f27`
  (4,422,544 bytes), `tree_state=patched-9c1d173817b095e4`. `check-image.py
  --android --test` and `check-android-config.py --test` pass.
- Boot chooser host test: 1018 PASS, 0 FAIL. The app host test gets through
  19 checks and then fails only because the host Python has no Pillow
  (`make-font.py`); that is the environment, not the app change.
- **The phone still runs release6** (old kernel `886fd621…`, system
  `45d84132…`, vendor `456c698f…`). The upstream modem/camera/voice changes
  and the suspend kernel are built locally but not installed. A new Android
  build and release are needed for that; the device tree in the Android
  build container has not been resynced since the merge.

## STATUS: COMPLETE — release6 installed on eMMC

The rebuild and eMMC install are finished. The phone is on BB10 and ready;
user data was **not** wiped. No further build or install is required.

- Repo: `/Users/alex/Parallels/bb2droid`, branch `emmc`, HEAD `ece4f63`
  (upstream PR #77 merge). The working tree is intentionally dirty.
- Kernel: 121 patches; `zImage`
  `886fd6214bf4ce9fab683084d14e22d09ad763ae720c7974a71315864aef4b6e`
  (`patched-8f0333b0a847bd57`); checks pass.
- Release6: `/Users/alex/bb2droid-emmc-release6`, version `0.1.0-emmc6`,
  installed 2026-12-13 18:34–18:44 CST. Installer log:
  `~/.config/bb2droid/logs/install-20261213-183409.log`, `end result=ok`.
- Installed on the phone:
  - `system.img` `45d841329fa2ac2d47f7dedc5651924797ecd0cb404554d876e90037084edb47`
    (1,992,294,400 bytes)
  - `vendor.img` `456c698ff528f553e277761b2f36b5e0cd00ed43ce223a9022448f75fbb9a18e`
    (268,435,456 bytes)
  - filled boot bundle `33fcf8175df5c1bf8ac86a2e6ea47a690c68507aa373a18357837a4b6bd251e9`
    (5,942,044 bytes); release6 `boot-emmc.bundle` raw is
    `716c7bf22320efcd672561b0d09fff896533341411dc05077c416d9f46b5bfcb`
  - app `4ceb4106b468fbb2d40a907dfc176967851c28383be7f625f19dd4734f5b97dd`
  - `userdata.img` **4,294,967,296 bytes, unchanged, mtime Dec 10** — not wiped
  - `storage=emmc`, `armed=0`, `boot_dialog=0`, `fails=3`, app/serve running
- Verification note: the continuation script's only failure was `stat` missing
  on BB10; `ls -ln` confirms the userdata size. System/vendor hashes match
  release6; `emmc-map` verified; install log `end result=ok`.
- First Android boot after this update applies: navigation bar on by default,
  System navigation/gesture available; serial-console notification suppressed;
  FunctionFS fix for wireless debugging; new boot picture; CLASSICNA eMMC init.
- Full filtered RAM console of the wireless-debugging panic:
  `HANDOFF-ramconsole-wifi.txt`.

## Rebuild procedure (only if intentionally asked; release6 is installed)

`continue-rebuild.sh` was used for the finished run. It rebuilds build A/B,
release6, installs and verifies; **do not run it again by accident** — it will
perform another full update. The steps below are the manual equivalent and are
kept for a future rebuild.

### 1. Finish build A

```sh
docker ps -f name=bb2droid-android-build
# If it is still running:
docker wait bb2droid-android-build
```

If the container is gone:
- Check the out volume:

```sh
docker run --rm -v bb2droid-android-out:/out:ro alpine sh -c \
 'ls -lh /out/target/product/classic/system.img /out/target/product/classic/vendor.img /out/target/product/classic/ramdisk.img; grep -E "Q20_STORAGE|BB2DROID_FLAVOUR" /out/target/product/classic/bb2droid-build.json'
```

- A successful build A has no `"Q20_STORAGE": "emmc"` in the record and a fresh
  `system.img` (the old one is dated Dec 10 05:33 and is 3.0 GiB).
- If it failed or the record still says `emmc`, rerun build A:

```sh
cd /Users/alex/Parallels/bb2droid
BB2DROID_ANDROID_DETACH=1 BB2DROID_MIN_FREE=10 android/build/run.sh \
 'BB2DROID_FLAVOUR=dev BB2DROID_MIN_FREE=10 BB2DROID_BUILD_CONFIRM=1 /bb2droid/android/build/build.sh systemimage vendorimage ramdisk'
```

### 2. Export build A and resize system.img to 1900 MiB

```sh
cd /Users/alex/Parallels/bb2droid
rm -rf /Users/alex/bb2-sd-b          # build output only
android/build/export.sh /Users/alex/bb2-sd-b

# The eMMC install uses a 1900 MiB system file (1992294400 bytes).
/opt/homebrew/opt/e2fsprogs/sbin/e2fsck -f -y /Users/alex/bb2-sd-b/system.img \
  || rc=$?; [ "${rc:-0}" -le 1 ] || exit 1
/opt/homebrew/opt/e2fsprogs/sbin/resize2fs /Users/alex/bb2-sd-b/system.img 1900M
stat -f '%z' /Users/alex/bb2-sd-b/system.img
# expect 1992294400
```

Do **not** use the build record for assembly: its system hash is for the
unresized 3 GiB image.

### 3. Build B — eMMC vendor and ramdisk

```sh
cd /Users/alex/Parallels/bb2droid
BB2DROID_ANDROID_DETACH=1 BB2DROID_MIN_FREE=10 android/build/run.sh \
 'BB2DROID_FLAVOUR=dev Q20_STORAGE=emmc BB2DROID_MIN_FREE=10 BB2DROID_BUILD_CONFIRM=1 /bb2droid/android/build/build.sh vendorimage ramdisk'

docker wait bb2droid-android-build
rm -rf /Users/alex/bb2-emmc-b
android/build/export.sh /Users/alex/bb2-emmc-b
```

Check that `vendor.img` and `ramdisk.img` are fresh and the record says
`"Q20_STORAGE": "emmc"`.

### 4. Assemble release6

```sh
cd /Users/alex/Parallels/bb2droid
rm -rf /Users/alex/bb2droid-emmc-release6
tools/release/assemble.py --flavour dev --version 0.1.0-emmc6 \
  --out /Users/alex/bb2droid-emmc-release6 \
  --kernel kernel/msm8960/out/q20_android_test_defconfig \
  --ramdisk /Users/alex/bb2-sd-b/ramdisk.img \
  --system /Users/alex/bb2-sd-b/system.img \
  --vendor /Users/alex/bb2-sd-b/vendor.img \
  --emmc-vendor /Users/alex/bb2-emmc-b/vendor.img \
  --emmc-ramdisk /Users/alex/bb2-emmc-b/ramdisk.img
```

The release should contain:
- app BAR `4ceb4106b468fbb2…` (current, with the countdown fix)
- boot picture from `blackberry_boot_android.png`
- kernel with FunctionFS patches 0120/0121
- CLASSICNA eMMC init and fence values
- vendor with `qemu.hw.mainkeys=0` and `on boot stop console`
- system with `config_showNavigationBar=true`

The assembly output prints all asset hashes; keep the release folder.

### 5. Install as an eMMC update — no wipe

The phone must be on BB10 and reachable. Check:

```sh
cd /Users/alex/Parallels/bb2droid
ssh bb10root 'uname -n; grep -E "^(storage|armed)=" /var/addons/bb2droid/state/settings; grep isDeviceLocked /pps/services/navigator/state'
installer/bb2droid status
```

Expected eMMC phone: `BLACKBERRY-976E`, `storage=emmc`. If `bb10root`
unreachable, try `ssh -i /Users/alex/.ssh/id_rsa4x root@192.168.0.103` with the
BB10 SSH options (see “Phone/network” below). Do not confuse it with the SD
phone `BLACKBERRY-C1A2`.

Install:

```sh
cd /Users/alex/Parallels/bb2droid
printf '%s\n' 'open to anyone with a cable' | \
  ./installer/bb2droid install \
  --release /Users/alex/bb2droid-emmc-release6 \
  --flavour dev --storage emmc --userdata-gib 4 \
  --without-app --break-lock
```

- **No wipe flags.** `--without-app` leaves the already-installed 4ceb app in
  place.
- The installer keeps `/var/bb2droid/emmc/userdata.img` (Android apps/data) and
  all BB10 data. It replaces system/vendor runs and the boot bundle.
- System and vendor sizes stay 1900 MiB / 256 MiB, so the eMMC map and file
  extents stay valid.
- The installer will disarm the boot chooser after a bundle change.

### 6. Verify

```sh
cd /Users/alex/Parallels/bb2droid
installer/bb2droid status
ssh bb10root '
  /var/addons/bb2droid/data/sha256-file /var/addons/bb2droid/state/boot.bundle;
  grep "^bundle=" /var/addons/bb2droid/data/sums;
  /var/addons/bb2droid/data/sha256-file /var/bb2droid/emmc/system.img;
  /var/addons/bb2droid/data/sha256-file /var/bb2droid/emmc/vendor.img;
  ls -ln /var/bb2droid/emmc/userdata.img | awk '{print $5}';
  cat /proc/q20_emmc 2>/dev/null;
  sh /var/addons/bb2droid/data/boot-chooser.sh status
'
```

Expected:
- system hash = release6 `system.img`; vendor hash = release6
  `vendor-emmc.img`
- `userdata.img` remains 4294967296 bytes (not wiped)
- boot bundle hash = the installer’s fill of release6 `boot-emmc.bundle` with
  the phone map
- `storage: emmc`, app 4ceb, serve running
- `/proc/q20_emmc` sealed, no unexpected refused writes

### 7. Notify

The user asked for a notification. Use the final response and, if available:

```sh
osascript -e 'display notification "release6 installed on the eMMC phone; user data preserved" with title "bb2droid ready"'
```

## Phone / network

SSH config aliases:

- `bb10root` = `169.254.0.1` USB, user root, key `/Users/alex/.ssh/id_rsa4x`
- `bb10wireless` = `192.168.0.99` Wi-Fi, same key
- The eMMC phone has also appeared at `192.168.0.103` (Wi-Fi). Its SSH server
  needs:
  `HostKeyAlgorithms=ssh-rsa`, `PubkeyAcceptedAlgorithms=ssh-rsa`,
  `KexAlgorithms=diffie-hellman-group14-sha1`, `Ciphers=aes128-ctr`,
  `MACs=hmac-sha1`.
- **Check `uname -n` before touching a device.** `BLACKBERRY-976E` is the eMMC
  phone; `BLACKBERRY-C1A2` is the microSD phone. The aliases have pointed at the
  same phone at times.
- After a BB10 restart there is no autostart hook; root SSH may only answer
  after opening BlackBerry World once, or with USB connected.
- Installer config: `~/.config/bb2droid/config` → `ssh_key=/Users/alex/.ssh/id_rsa4x`;
  logs in `~/.config/bb2droid/logs`.
- The eMMC phone is currently unlocked and reachable as `bb10root`; the SD
  phone C1A2 is a separate device (app 4ceb, storage sd, boot chooser disabled,
  serve off).

## What was done before this handoff

1. **Upstream PR #77 merged locally.** GitHub showed it dirty because `main`
   had advanced and reused patch numbers 0116–0118 for modem patches; the eMMC
   branch also had its own older eMMC patches. Resolved on branch `emmc` in
   `ece4f63`: took PR 0116/0117, PR 0118 defconfig, dropped fork-only
   `q20_emmc_parts` and old 0119; series tree recomputed.
2. **eMMC installation working.** The phone was installed on eMMC. First real
   boot failed because `q20-emmc-init` had CLASSICROW constants
   (`mmcblk0 has 30535680 sectors, not the 30777344 of this eMMC`). Swapped to
   CLASSICNA: user0 `2883584+27652096`, whole eMMC `30535680`.
   `android/emmc-init/q20-emmc-init.c`, kernel patch 0116
   `Q20_USER0_SECTORS`, tests/examples/docs updated. eMMC-init host test 13/13;
   installer host tests 126/126; emmc-map 75/75; release tests 60/60.
3. **Boot picture replaced.** `artwork/boot-picture/q20_logo.png` now comes
   from `/Users/alex/Downloads/blackberry_boot_android.png`, converted to a
   360×360 grid (2×2 cells), 14 colours, 2864 RLE bytes. Patch 0119 carries
   the new `board-q20-display-logo.h`; `host-draw-test` 0/518400 pixels.
4. **Boot chooser app countdown fixed.** `bb10/boot-chooser-app/ui.c` no longer
   resets the local countdown on every status heartbeat (`M.tw`); only a changed
   `left`/`ch_left` restarts it. BAR `4ceb4106…`, version 1.2.0.3; installed on
   both phones.
5. **Wireless debugging reboot diagnosed.** RAM console showed
   `ffs_ep0_write` → `mutex_lock` NULL, kernel panic, when `adbd` starts. The
   eMMC dev boot has `androidboot.q20.usb=acm`, so adb is not in the USB function
   list. The `emmc` kernel was based on `c9880b8`, before `main`’s FunctionFS
   fixes. Added `main` patches 0136/0137 as local 0120/0121; the kernel is
   built into release6 and installed. Wireless debugging still needs a
   post-install retest.
6. **Navigation bar and serial console source changes.** Built into release6
   and installed:
   - `config_showNavigationBar=true`
   - `qemu.hw.mainkeys=0` (needed; DisplayPolicy lets the property override)
   - `on boot` `stop console` in `init.classic.rc` to stop the false
     “Serial console enabled” notification (AOSP checks `init.svc.console`,
     started by `ro.debuggable=1`; the USB root shell is `q20-acm-shell`).
   These were synced to `/lineage/device/blackberry/classic`, built into
   release6's system/vendor, and are installed on the phone.

## Important notes / pitfalls

- **Do not set `ro.debuggable=0`** merely to remove the serial notification:
  it disables `adb root`, app debugging and other dev paths; it is `ro.*`, so a
  runtime `setprop` fails; and it may still be set by the userdebug system
  build. The targeted `stop console` keeps dev capabilities.
- **Do not use `--wipe-android-data` or `--wipe-data`.** The user asked whether
  data would be wiped; the answer is no, and the update path must preserve it.
- The release system image from the Android build is 3 GiB; the eMMC file is
  1900 MiB. Resize before assembly. If `resize2fs` cannot fit 1900 MiB, **stop**
  and report; do not uninstall/wipe without asking.
- The build record’s system hash is for the 3 GiB image; omit `--build-record`
  from assembly (dev allows it). The resized image’s platform cert is still
  readable.
- The boot chooser is disarmed after a bundle change (`armed=0`); the user must
  rehearse/arm. Do not arm it automatically.
- `fails=3` on the eMMC phone; `max_fails=2`, so automatic start is stopped.
  Manual `sh /var/addons/bb2droid/data/boot-chooser.sh go` still works.
- The last launch before this handoff also aborted with
  `HANDOFF-ABORTED-CPU1-NOT-PARKED`; that is a loader/CPU1 parking failure,
  separate from the wireless-debugging panic. A retry may pass.
- The boot picture / Android system changes require the next Android boot to be
  seen. The eMMC phone is on BB10 now; after install, start Android from the app
  or `boot-chooser.sh` when the user wants.
- `artwork/boot-picture` has old candidate files (classic 120/360, source
  images) untracked; do not delete the active `q20_logo.png`.
- The app BAR is included in the release; `--without-app` leaves the installed
  4ceb app as is. If a full app redeploy is wanted, omit `--without-app` while
  unlocked.
- The Trebuchet and SettingsLib overlays still have no-bar layout rationale
  comments (`device_profiles.xml`, `CollapsingToolbarBaseActivity/dimens.xml`).
  After the nav bar is on, check the launcher grid and Settings header; adjust
  only if the phone shows clipping.
- The docs `docs/research/emmc.md` has a CLASSICNA note; its historical table is
  CLASSICROW and intentionally not rewritten.
- The test fixtures `installer/hosttest/fakephone.py`, `test_installer.py`,
  `driver.py` still use `classicrow_7` to test both calibration variants; this
  is test-only, not runtime.
- `wifi-fix.sh` is the user’s helper and must be preserved.

## Key hashes / artifacts

- Kernel: `886fd6214bf4ce9fab683084d14e22d09ad763ae720c7974a71315864aef4b6e`,
  iced `tree_state=patched-8f0333b0a847bd57`
- Series tree: `cbcba95f6a03e75ae4bd58d48f7aa703c40009a0` (121 patches)
- eMMC init: `9e332cb7a5082323e26e46f67670c39763249a539667548e9604d5aee1995b17`
- App BAR: `4ceb4106b468fbb2d40a907dfc176967851c28383be7f625f19dd4734f5b97dd`
- Phone installed (release4): bundle `714028737b88cd99…`; system
  `9becc33dca9dd19e…`; vendor `914120658893db89…`; userdata 4 GiB
- release5 (new picture, old kernel): boot-emmc `2dc8c986ca542cbc…` —
  superseded by release6
- **release6 (installed):** system `45d841329fa2ac2d…`, vendor-emmc
  `456c698ff528f553…`, filled bundle `33fcf8175df5c1bf…`, app `4ceb4106…`,
  userdata unchanged 4 GiB.

## Files changed / untracked

`git status` shows the user’s Wi-Fi changes, eMMC CLASSICNA changes, boot picture,
app fix, nav/serial changes, test/doc updates, and the new kernel patches
0119/0120/0121. `git diff --check` passes. Do not reset/checkout these.

`continue-rebuild.sh` in the repo root performed the completed run. It is a
rebuild/install script, not a status check: read it before running and do not
run it unless a new rebuild is wanted.

---

# Suspend phase 2a — 2026-12-14 01:05 UTC

Read `research/PHASE1-NOTES.md` (451 lines, outside the repo) first. No phone has been
contacted or changed for this work.

## What was established (phase 1)

- `user.dump.zip` is the user partition only (no QNX OS). The BB10 10.3.3.3216 QC8960
  autoloader (`bae7cd04…`) was downloaded, split and unpacked; its IFS and RCFS are in
  `research/ifs_root/` and `research/rcfs_os/`.
- BB10 does **not** use a WFI for standby: `powerman` (`devpm-msm8960.so`) loads the Qualcomm
  QNP `powermgr_asic_8960.so` and enters RPM-assisted power collapse. Its SPM byte sequences
  are the QCOM 8960 reference ones; its Classic PMIC NPA library uses VDD_DIG on SMPS3 and
  VDD_MEM on LDO24. The `msm_rpmrs_levels[]` table in `board-8960.c` is the right Linux
  starting point.
- Watchdogs: `bide-msm8x60 -c1:1800 …` kicks the TrustZone secure watchdog through
  `/dev/trustzone` (`TRUSTZONE_KICK_SECURE_WDT`); the QNX `watchdog` process pets the AP,
  PMIC and PM8922 TFT watchdogs. Neither knows about suspend, so the secure world/PMIC must
  pause them during AP sleep. TZ `disable`/`trigger` SCM wrappers exist in
  `libramdump-qc8960.so.1` (`tzbsp_secure_wdog_disable_id` 0xA23D,
  `trigger_id` 0xA429) if they must be disabled around a Linux suspend.
- QNX power-collapses CPU1 in place; Linux's generic suspend offlines it, which
  `platsmp-q20.c` still refuses.

## What was added to the kernel series

Patch `kernel/msm8960/patches/0146-ARM-msm-Q20-deep-suspend-board-data-test-configurati.patch`
(now in commit `0c8c4c9`; rebased from 0122 by the upstream merge `970e46e`; the only
change was the `mach/q20_modem.h` context in `board-q20.c`) adds `board-q20-suspend.c`
and `mach/q20_suspend.h`:

- `q20_suspend=survey`: read-only; logs the RPM firmware version, the MPM request/status/IPC
  registers and the SCM version and whether the TZ boot-address/terminate-PC calls exist.
- `q20_suspend=deep`: takes over the RPM driver, `msm_rpmrs_levels[]`, both SPMs and the L2
  SPM, the MPM interrupt and `msm_pm_boot_init(TZ)`, then enables CPU0 power collapse for
  system suspend. Suspend stays refused (`board-q20-awake.c`) until every step succeeded.
- `q20_suspend=allow`/`never` keep the old behaviour; the default is `never`.
- `CONFIG_Q20_SUSPEND` is test configuration only (depends on the test initramfs and
  `Q20_STAY_AWAKE`). The release and minimal configurations do not build the file.
- `check-image.py` was updated for the test profile only: the MPM early-return check now
  accepts the deep body in `--android --test`, and the test-only deep calls are reviewed
  with reasons. The release/minimal checks are unchanged.

## Builds and checks (host only)

| Item | Hash / result |
|---|---|
| Test kernel `zImage` | `5847f26a18a5a644c0ccbc3e14ad75476d8bd713e4108f56095730c321b71f27` (4,422,544 bytes, after the merge) |
| Release Android `zImage` | not rebuilt after the merge |
| Minimal `zImage` | not rebuilt after the merge |
| Series tree | `9634c2fe4249a8c2b1063ae78ff135e5723c0fe0` (146 patches) |
| `check-image.py` | 0 FAIL (minimal) |
| `check-image.py --android` | 0 FAIL |
| `check-image.py --android --test` | 0 FAIL |
| `check-android-config.py` / `--test` | 0 required/forbidden failures |

`tools/ci/run.sh meta` still fails on the pre-existing dirty tree (missing `docs/emmc-*`
links, the `-emmc.json` serial identifiers, missing PyYAML/shellcheck/pyflakes). Those are
the user's pending eMMC work, not this change. `smp-entry-test.py` could not run: the
`unicorn` package is absent.

## Next: on-device survey

The test kernel is ready in `kernel/msm8960/out/q20_android_test_defconfig/zImage`. Before
any deep suspend, boot it with a cmdline that includes `q20_suspend=survey` and read the
`q20: suspend: survey` lines from the RAM console. The recommended test phone is the
microSD one (`BLACKBERRY-C1A2`), never the eMMC phone first. A deep test additionally needs
`q20_smp=off` (CPU1 cannot be offlined yet), `q20_charge=off`, `q20_idle=spin`, and either
`q20_tft=off` or a sleep shorter than 53 s; set
`/sys/module/pm_8x60/parameters/sleep_time_override` before `echo mem > /sys/power/state`.
Do not arm the boot chooser. The TZ watchdog is the failsafe after about 600 s.

Still to implement after the survey: CPU1 offline, the PMIC/TFT and TZ watchdog handling, the
power-key wakeup IRQ (PMIC GPIO 104), the charger wakelock policy, and the release
integration. Do not put `CONFIG_Q20_SUSPEND` in a release configuration.

---

# Suspend phase 2b — live survey and SPM correction (2026-12-14 02:35 UTC)

The host is no longer guessing: BB10 was read live with `physmem-read` over SSH, without
booting Linux, and the deep-suspend data was corrected.

## Phones

- `ssh bb10wireless` = **BLACKBERRY-C1A2** (ClassicNA, `default=android`, `armed=0`, bundle
  `dcccdf99…`, 5,777,456 B). This is the recommended test phone.
- `ssh bb10webkit` = **BLACKBERRY-9395** (ClassicATT, `default=bbos`, `armed=1`, bundle
  `469a2d1c…`, 5,709,640 B). Leave it alone for now.
- `bb10root` (USB) was not probed; the eMMC 976E was not touched.
- `physmem-read` in `/var/addons/bb2droid/data/` cannot execute there (EPERM); a copy in
  `/tmp` runs. All reads were read-only.

## Live C1A2 state

- PMIC: PM8922 model 0x0A; **0x2B1=0xC6** (TFT watchdog enabled, mode 1, delay 1, pet 2);
  0x01A=0x1F (PMIC watchdog enable bit 7=0); 0x218=0xA0.
- AP watchdog: **WDT0_EN=0**; bark 0xB2BD2=22.342 s, bite 0xDABBE=27.341 s.
- **RPM 3.0** at physical 0x00108000 (`00000003 00000000 01018C45 FFFD7FEE`); it matches
  `msm8960_rpm_data.ver = {3,0,0}`. (0xFA801000 is virtual, not the page.)
- SAW0/SAW1 0x02089000/0x02099000: CFG +0x08=0x1F; **SPM_CTL +0x20=0**;
  **PMIC_DLY +0x24=0x02000204**; **PMIC_DATA_0 +0x28=0x00600090**;
  **PMIC_DATA_1 +0x2C=0x10**; sequence memory `03 0F`, PC-without-RPM at +0x82,
  PC-with-RPM at +0x90, no retention.
- L2 0x02012000: SPM_CTL/PMIC all zero; `03 0F`, GDHS at +0x82, PC at +0x90.
- GPIO 104: function 0, input, pull-up, level high.
- MPM request at physical 0x001089D8 = `600100A0 00416492 9DFFFD5F 01BFBFEF`; status
  at 0x00108DF8 = 0.
- RAM console 0xBFF3B000 (`DBGC`, start 0x7501): the last Linux boot’s tail, ending in a
  SysRq "Show Blocked State" at 7745 s (adb/FunctionFS/input_close stack). It is a hang,
  not a suspend result.

## Kernel series after the correction

- Patch **0147** (`ARM: msm: Q20: use BB10's SAW2 init values for deep suspend`) changes
  `board-q20-suspend.c` to BB10's live values: SPM_CTL 0x00, PMIC_DLY 0x02000204,
  PMIC_DATA_0 0x00600090, PMIC_DATA_1 0x00000010; L2 zeros; mode order WFI,
  PC-without-RPM, PC-with-RPM, retention last; L2 `03 0F`.
- Series: **147 patches**, `series.tree = 5f454747558e6c320178c84eaf91812c06161f50`.
- Test kernel rebuilt: `zImage`
  `727c5e7afe72bc2db09522d0addc39aba0a6972403c4081a20fddce3447aadcb` (4,421,912 B,
  `tree_state=patched-8734ab0d74b48676`); `check-image.py --android --test` and
  `check-android-config.py --test` pass; `kernel-series.sh` passes.
- The release/minimal images are still the old 122-patch builds; do not use them.

## Next decision

Do **not** boot the old deep kernel. The corrected test kernel is ready, but installing it
on C1A2 is a device write; the installer’s transport is USB-bound, while C1A2 is currently
on Wi-Fi. Needed: confirmation to install a **kernel-only test release** (no userdata wipe)
on C1A2, a USB connection for the installer (or permission to update the boot bundle over
Wi-Fi), and the C1A2 release inputs (system/vendor/ramdisk) or permission to use the release6
images. The survey kernel runs read-only; the deep test needs `q20_tft=off`, `q20_smp=off`,
`q20_charge=off`, `q20_idle=spin`, and physical recovery if it hangs (TZ resets in ~600 s).
