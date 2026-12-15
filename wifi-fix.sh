#!/usr/bin/env bash

#source ~/bb10venv/bin/activate

python3 - <<'PY'
from pathlib import Path

HASH = "a427484a5bca7ec09e8ce5907b2c0094e48b9e82506afe09697276b3bf5a25df"
OLD_HASH = "87f76029ea4899fdf42819d473dad524ba968a509c17cff8f040a30c1c942225"

changes = []

def replace_once(path, old, new):
    p = Path(path)
    s = p.read_text()
    if new in s and old not in s:
        return
    if s.count(old) != 1:
        raise SystemExit(f"STOP: expected exactly one old entry in {path}; found {s.count(old)}")
    p.write_text(s.replace(old, new, 1))
    changes.append(path)

# 1. Installer profile: replace classicrow_7 with classicna_7.
replace_once(
    "installer/lib/profile.py",
    "'wifi-cal': (('classicrow_7', 1831, '" + OLD_HASH + "'),),",
    "'wifi-cal': (('classicna_7', 1831, '" + HASH + "'),),"
)

# 2. Phone-side staging list: use the North American calibration file.
replace_once(
    "tools/wifi-diagnostics/stage-wifi-firmware.sh",
    "lib/firmware/bcm/bcm_cfg_bcm4334_classicrow_7.ini|" + OLD_HASH +
    "|note|bcm_cfg_bcm4334_classicrow_7.ini|vendor/etc/wifi/nvram_net.txt",
    "lib/firmware/bcm/bcm_cfg_bcm4334_classicna_7.ini|" + HASH +
    "|note|bcm_cfg_bcm4334_classicna_7.ini|vendor/etc/wifi/nvram_net.txt"
)

# 3. Android runtime allowlist: replace classicrow_7 with classicna_7.
replace_once(
    "devices/classic/android/device/wifi/q20-firmware.txt",
    f"wifi-cal {OLD_HASH} 1831",
    f"wifi-cal {HASH} 1831"
)

# 4. Android build-time proprietary-file hash.
replace_once(
    "devices/classic/android/device/wifi/proprietary-files-wifi.txt",
    "vendor/etc/wifi/nvram_net.txt|" + OLD_HASH,
    "vendor/etc/wifi/nvram_net.txt|" + HASH
)

print("Updated:" if changes else "Already up to date.")
for path in changes:
    print("  " + path)
PY

git diff --check
git diff -- installer/lib/profile.py \
  tools/wifi-diagnostics/stage-wifi-firmware.sh \
  devices/classic/android/device/wifi/q20-firmware.txt \
  devices/classic/android/device/wifi/proprietary-files-wifi.txt