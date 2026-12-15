#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Continue the 2026-12-13 rebuild: build A -> export/resize -> build B ->
# assemble release6 -> install on the eMMC phone without wiping user data.
#
# Run from /Users/alex/Parallels/bb2droid. Read HANDOFF.md first.
# This script does NOT use --wipe-android-data or --wipe-data.
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$PWD
RELEASE=${RELEASE:-/Users/alex/bb2droid-emmc-release6}
SD=${SD:-/Users/alex/bb2-sd-b}
EMMC=${EMMC:-/Users/alex/bb2-emmc-b}
PHONE=bb10root
PHRASE='open to anyone with a cable'
E2FS=/opt/homebrew/opt/e2fsprogs/sbin

say() { printf '\n== %s\n' "$*"; }
die() { printf '\n!! %s\n' "$*" >&2; exit 1; }

say "1/6 finish Android build A"
if docker ps -q -f name='^bb2droid-android-build$' | grep -q .; then
  rc=0
  docker wait bb2droid-android-build >/dev/null || rc=$?
  [ "$rc" = 0 ] || die "build A failed (docker wait rc=$rc); check docker logs before retrying"
else
  echo "build A container is not running; checking its record"
fi
docker run --rm -v bb2droid-android-out:/out:ro alpine sh -c '
  test -f /out/target/product/classic/bb2droid-build.json || exit 1
  grep -q "\"Q20_STORAGE\": \"emmc\"" /out/target/product/classic/bb2droid-build.json && exit 2
  exit 0' || die "build A did not produce a non-eMMC record; rerun build A (see HANDOFF.md)"

say "2/6 export build A and resize system.img to 1900 MiB"
rm -rf "$SD"
android/build/export.sh "$SD"
rc=0
"$E2FS/e2fsck" -f -y "$SD/system.img" || rc=$?
[ "$rc" -le 1 ] || die "e2fsck failed (rc=$rc)"
"$E2FS/resize2fs" "$SD/system.img" 1900M
size=$(stat -f '%z' "$SD/system.img")
[ "$size" = 1992294400 ] || die "system.img is $size bytes, expected 1992294400"

say "3/6 build B (eMMC vendor/ramdisk)"
BB2DROID_ANDROID_DETACH=1 BB2DROID_MIN_FREE=10 android/build/run.sh \
  'BB2DROID_FLAVOUR=dev Q20_STORAGE=emmc BB2DROID_MIN_FREE=10 BB2DROID_BUILD_CONFIRM=1 /bb2droid/android/build/build.sh vendorimage ramdisk'
rc=0
docker wait bb2droid-android-build >/dev/null || rc=$?
[ "$rc" = 0 ] || die "build B failed (docker wait rc=$rc)"
rm -rf "$EMMC"
android/build/export.sh "$EMMC"
docker run --rm -v bb2droid-android-out:/out:ro alpine sh -c \
  'grep -q "\"Q20_STORAGE\": \"emmc\"" /out/target/product/classic/bb2droid-build.json' \
  || die "build B record does not say Q20_STORAGE=emmc"

say "4/6 assemble release6"
rm -rf "$RELEASE"
tools/release/assemble.py --flavour dev --version 0.1.0-emmc6 \
  --out "$RELEASE" \
  --kernel kernel/msm8960/out/q20_android_test_defconfig \
  --ramdisk "$SD/ramdisk.img" \
  --system "$SD/system.img" \
  --vendor "$SD/vendor.img" \
  --emmc-vendor "$EMMC/vendor.img" \
  --emmc-ramdisk "$EMMC/ramdisk.img"
python3 - "$RELEASE" <<'PY'
import json, sys
r = json.load(open(sys.argv[1] + '/release.json'))
a = {x['role']: x for x in r['assets']}
for role in ('system.img', 'vendor.img', 'vendor-emmc.img', 'boot-emmc.bundle', 'boot-chooser.bar'):
    assert role in a, role
assert a['system.img']['size'] == 1992294400, a['system.img']['size']
assert a['vendor-emmc.img']['size'] == 268435456
assert a['boot-chooser.bar']['sha256'] == '4ceb4106b468fbb2d40a907dfc176967851c28383be7f625f19dd4734f5b97dd'
print('release6 assets ok')
PY

say "5/6 install on $PHONE (update, no wipe)"
name=$(ssh -o BatchMode=yes -o ConnectTimeout=8 "$PHONE" 'uname -n' 2>/dev/null || true)
[ "$name" = BLACKBERRY-976E ] || die "bb10root is '$name', expected the eMMC phone BLACKBERRY-976E"
ssh -o BatchMode=yes "$PHONE" 'grep -q "^storage=emmc" /var/addons/bb2droid/state/settings' \
  || die "the phone is not set to storage=emmc"
printf '%s\n' "$PHRASE" | \
  ./installer/bb2droid install --release "$RELEASE" \
    --flavour dev --storage emmc --userdata-gib 4 --without-app --break-lock

say "6/6 verify"
./installer/bb2droid status | tail -25
map=$(mktemp)
ssh -o BatchMode=yes "$PHONE" 'cat /var/addons/bb2droid/state/emmc.map' > "$map"
expected=$(python3 - "$RELEASE" "$map" <<'PY_VERIFY_MAP'
import hashlib, sys
sys.path.insert(0, 'installer')
from lib import emmc
b = open(sys.argv[1] + '/boot-emmc.bundle', 'rb').read()
m = open(sys.argv[2], 'rb').read()
print(hashlib.sha256(emmc.fill_slot(b, m)).hexdigest())
PY_VERIFY_MAP
)
rm -f "$map"
check=$(mktemp)
ssh -o BatchMode=yes "$PHONE" '
  /var/addons/bb2droid/data/sha256-file /var/addons/bb2droid/state/boot.bundle;
  grep "^bundle=" /var/addons/bb2droid/data/sums;
  /var/addons/bb2droid/data/sha256-file /var/bb2droid/emmc/system.img;
  /var/addons/bb2droid/data/sha256-file /var/bb2droid/emmc/vendor.img;
  ls -ln /var/bb2droid/emmc/userdata.img | awk '{print $5}';
  sh /var/addons/bb2droid/data/boot-chooser.sh status | tail -15
' | tee "$check"
python3 - "$RELEASE" "$check" "$expected" <<'PY_VERIFY_PHONE'
import json, re, sys
rel = json.load(open(sys.argv[1] + '/release.json'))
assets = {a['role']: a for a in rel['assets']}
text = open(sys.argv[2]).read()
hashes = re.findall(r'SHA256FILE sha256=([0-9a-f]{64}) size=(\d+)', text)
sums = re.search(r'^bundle=([0-9a-f]{64}):(\d+)$', text, re.M)
assert len(hashes) == 3, hashes
assert hashes[0][0] == sys.argv[3], ('bundle', hashes[0], sys.argv[3])
assert hashes[0][1] == str(assets['boot-emmc.bundle']['size'])
assert hashes[1][0] == assets['system.img']['sha256'], ('system', hashes[1], assets['system.img']['sha256'])
assert hashes[1][1] == str(assets['system.img']['size'])
assert hashes[2][0] == assets['vendor-emmc.img']['sha256'], ('vendor', hashes[2], assets['vendor-emmc.img']['sha256'])
assert hashes[2][1] == str(assets['vendor-emmc.img']['size'])
assert sums and sums.group(1) == sys.argv[3] and sums.group(2) == hashes[0][1]
assert re.search(r'^4294967296$', text, re.M), 'userdata size changed'
assert 'storage: emmc' in text, 'storage is not emmc'
print('phone verification ok: bundle, system, vendor, userdata unchanged')
PY_VERIFY_PHONE
rm -f "$check"

say "done"
osascript -e 'display notification "release6 installed on the eMMC phone; user data preserved" with title "bb2droid ready"' 2>/dev/null || true
echo "Phone is ready. The boot chooser is disarmed by the update; rehearse/arm it when wanted."
