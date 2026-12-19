#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Builds the Q20 IMS APK (org.bb2droid.ims) outside the Android build, with every compiler
# warning an error. Android.bp describes the same app as a module (Q20ImsService) for the image;
# no image carries it yet.
#
# Run from anywhere:
#   devices/classic/android/ims-service/build.sh
#
# Tools: the LineageOS build image (bb2droid-android-build), the prebuilts of the LineageOS
# source volume (bb2droid-android-src) and the framework built in the out volume
# (bb2droid-android-out: framework.jar, the exact platform API of this device's 12L build -
# ImsService and MmTelFeature are @SystemApi, not in the public android.jar).
#
# Output (out/, not committed): Q20ImsService.apk, unsigned. The real image build signs it with
# the platform key (it is a privileged system app); a hand-installed copy needs
# "pm install" into /system/priv-app (or an adb root remount) and the config_ims_package overlay
# pointing at org.bb2droid.ims. See README.md.
set -euo pipefail

# ---------------------------------------------------------------------------------------------------
# Inside the container: /src (this folder, read-only), /build (out/), /lineage and /out (read-only)
if [ "${1:-}" = "--inside" ]; then
  SDK=/lineage/prebuilts/sdk
  BIN=$SDK/tools/linux/bin
  LIB=$SDK/tools/linux/lib
  export PATH=/lineage/prebuilts/jdk/jdk11/linux-x86/bin:$PATH
  FW=/out/soong/.intermediates/frameworks/base/framework/android_common/turbine-combined/framework.jar
  W=$(mktemp -d)
  trap 'rm -rf "$W"' EXIT

  echo "== tools"
  "$BIN/aapt2" version
  javac -version 2>&1

  echo "== aapt2 link (no resources of its own)"
  "$BIN/aapt2" link -I "$SDK/32/public/android.jar" --manifest /src/AndroidManifest.xml -o "$W/base.apk"

  echo "== javac (-Xlint:all -Werror, against the platform framework)"
  find /src/src -name '*.java' | sort > "$W/sources.txt"
  mkdir "$W/classes"
  javac -encoding UTF-8 --release 8 -classpath "$FW" -Xlint:all,-classfile -Werror \
        -d "$W/classes" @"$W/sources.txt"
  echo "$(wc -l < "$W/sources.txt") sources, $(find "$W/classes" -name '*.class' | wc -l) classes"

  echo "== d8"
  mkdir "$W/dex"
  find "$W/classes" -name '*.class' | sort > "$W/classes.txt"
  mapfile -t CLASSES < "$W/classes.txt"
  java -cp /lineage/prebuilts/r8/r8.jar com.android.tools.r8.D8 --release --min-api 31 \
       --lib "$FW" --output "$W/dex" "${CLASSES[@]}"
  ls -l "$W/dex/classes.dex"

  echo "== package + zipalign"
  TZ=UTC touch -t 200801010000 "$W/dex/classes.dex"
  (cd "$W/dex" && TZ=UTC zip -X -9 -q "$W/base.apk" classes.dex)
  "$BIN/zipalign" -f -p 4 "$W/base.apk" /build/Q20ImsService.apk
  "$BIN/zipalign" -c -p 4 /build/Q20ImsService.apk

  echo "== aapt2 dump badging"
  "$BIN/aapt2" dump badging /build/Q20ImsService.apk
  echo "== contents"
  unzip -l /build/Q20ImsService.apk
  exit 0
fi

# ---------------------------------------------------------------------------------------------------
# Host part
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="$HERE/out"
IMAGE="${BB2DROID_ANDROID_IMAGE:-bb2droid-android-build}"
SRC_VOLUME="${BB2DROID_ANDROID_SRC_VOLUME:-bb2droid-android-src}"
OUT_VOLUME="${BB2DROID_ANDROID_OUT_VOLUME:-bb2droid-android-out}"
export PATH="$PATH:/Applications/Docker.app/Contents/Resources/bin"

# A missing named volume would be created empty by "docker run -v": stop instead.
for volume in "$SRC_VOLUME" "$OUT_VOLUME"; do
  docker volume inspect "$volume" > /dev/null 2>&1 || {
    echo "no Docker volume $volume: set up the LineageOS source with android/build" >&2; exit 1; }
done
docker image inspect "$IMAGE" > /dev/null 2>&1 || {
  echo "no Docker image $IMAGE: set BB2DROID_ANDROID_IMAGE, or set it up with android/build" >&2; exit 1; }

mkdir -p "$OUT"
rm -f "$OUT/Q20ImsService.apk"

docker run --rm --platform linux/amd64 \
  -v "$HERE":/src:ro \
  -v "$OUT":/build \
  -v "$OUT_VOLUME":/out:ro \
  -v "$SRC_VOLUME":/lineage:ro \
  "$IMAGE" bash /src/build.sh --inside

echo
echo "APK      $OUT/Q20ImsService.apk (unsigned)"
