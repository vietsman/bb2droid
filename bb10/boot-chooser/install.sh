#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Installs the boot chooser add-on on the phone. Runs on the host computer and reaches the phone's root shell through
# an SSH helper, so it changes the phone: run it only when that is intended.
#
#	sh bb10/boot-chooser/build.sh					 # sha256-file (once; no phone involved)
#	sh bb10/boot-chooser/install.sh [bundle file]
#	  [bundle file]	 a boot bundle made by the loader's bundle script. Give it only to change the bundle: without it the
#					 phone's state/boot.bundle and its sha256 record stay as they are (the first installation needs it).
#					 The bundle must be made for the preserved-memory addresses in the phone's config (pmem, park;
#					 defaults 0xbfefb000 and 0xbff7b000): the loader refuses any other on the phone and BB10 stays on.
#	The app is installed separately by bb10/boot-chooser-app/install.sh (this add-on must be installed first).
# Environment:
#	BB2DROID_SSH			 (required) executable that runs its first argument as a command in the phone's root shell and
#						 passes standard input through:	 "$BB2DROID_SSH" '<command>' < file
#	BB2DROID_MARKER_KEY	 (required) path of the secret key file of the card markers (one line of 64 hex digits, 0600).
#						 Created if missing. Keep it outside the repository; the Android side needs the same value.
# What it does: local checks (the four tool builds exist; sha256-file matches its recorded sha256; script syntax; the bundle
#	with the loader's pack-bundle.py split and the payload's make-payload.py show) -> uploads with cat to
#	/var/addons/bb2droid/stage/ (0700 root), comparing cksum on both sides -> manifest (name=sha256:size, computed on the
#	host) -> device-install.sh install (the phone first checks sha256-file by cksum, then compares the rest by sha256).
#	The marker key file is uploaded as state/marker.key; its value is never printed.
# A tool build that is new to the phone has not run there before: keep armed=0 until a rehearsal with it has passed.
# Nothing else runs on the phone (the installer does not start the boot flow). config is created only at the first
# installation, with armed=0.
# Success: last line "CHOOSER install OK ...". Failure: "CHOOSER host FAIL ..." and exit code 1.
set -eu

H=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$H/../.." && pwd)
RSSH=${BB2DROID_SSH:-}
KEYF=${BB2DROID_MARKER_KEY:-}
STG=/var/addons/bb2droid/stage
BUNDLE=${1:-}

# emmc-map: the map of the image files on the internal storage (storage=emmc); the chooser uses it
# only then, and the release installer installs it the same way.
TOOLS="handoff-loader pmem-object tzwdt-state physmem-read emmc-map"
# host path of a tool's build
src_of() {
	case $1 in
	handoff-loader) echo "$ROOT/bb10/loader/out/handoff-loader" ;;
	pmem-object) echo "$ROOT/bb10/preserved-memory/out/pmem-object" ;;
	tzwdt-state) echo "$ROOT/bb10/tz-watchdog-state/out/tzwdt-state" ;;
	physmem-read) echo "$ROOT/bb10/physmem-read/out/physmem-read" ;;
	emmc-map) echo "$ROOT/bb10/emmc-map/out/emmc-map" ;;
	esac
}

die() { echo "CHOOSER host FAIL $*" >&2; exit 1; }
lsum() { cksum < "$1" | awk '{print $1 ":" $2}'; }
lsha() { echo "$(shasum -a 256 "$1" | awk '{print $1}'):$(wc -c < "$1" | awk '{print $1}')"; }
rsum() { "$RSSH" "cksum < $1" < /dev/null | awk '{print $1 ":" $2}'; }

[ -n "$RSSH" ] || die "BB2DROID_SSH is not set (the helper that runs a command in the phone's root shell)"
[ -x "$RSSH" ] || die "$RSSH is missing or not executable"
[ -n "$KEYF" ] || die "BB2DROID_MARKER_KEY is not set (path of the card marker key file)"
[ -f "$H/out/sha256-file" ] || die "$H/out/sha256-file is missing: sh $H/build.sh"
if [ -f "$H/out/sha256-file.sha256" ]; then
	[ "$(awk '{print $1; exit}' "$H/out/sha256-file.sha256")" = "$(shasum -a 256 "$H/out/sha256-file" | awk '{print $1}')" ] || die "the sha256 of sha256-file differs from out/sha256-file.sha256"
fi
for s in boot-chooser.sh start.sh device-install.sh; do /bin/ksh -n "$H/$s" || die "syntax error in $s"; done

# the tool builds: all four must exist before anything is sent to the phone
for t in $TOOLS; do
	b=$(src_of "$t")
	[ -f "$b" ] || die "no $t executable ($b): build it first"
done

MAN=$(mktemp "${TMPDIR:-/tmp}/boot-chooser-manifest.XXXXXX")
PART=$(mktemp "${TMPDIR:-/tmp}/boot-chooser-part.XXXXXX")
trap 'rm -f "$MAN" "$PART"' EXIT

"$RSSH" "umask 077; mkdir -p $STG && chown 0:0 /var/addons/bb2droid $STG && chmod 700 /var/addons/bb2droid $STG && rm -f $STG/*" < /dev/null || die "could not create the stage folder on the phone"

up() { # local file, name on the phone
	s=$(lsum "$1")
	"$RSSH" "umask 077; cat > $STG/$2" < "$1" || die "upload of $2 failed"
	r=$(rsum "$STG/$2")
	[ "$s" = "$r" ] || die "cksum of $2 differs after the transfer: host $s, phone $r"
	echo "$2=$(lsha "$1")" >> "$MAN"
	echo "CHOOSER host up $2 sha256:size=$(lsha "$1")"
}

up "$H/out/sha256-file" sha256-file
echo "sha256-file.cksum=$(lsum "$H/out/sha256-file")" >> "$MAN"
for f in boot-chooser.sh start.sh settings.example; do up "$H/$f" "$f"; done
for t in $TOOLS; do up "$(src_of "$t")" "$t"; done

if [ -n "$BUNDLE" ]; then
	[ -f "$BUNDLE" ] || die "$BUNDLE is missing"
	python3 -I "$ROOT/bb10/loader/pack-bundle.py" split "$BUNDLE" "$PART" || die "pack-bundle.py refused the bundle"
	python3 -I "$ROOT/bb10/payload/make-payload.py" show "$PART" > /dev/null || die "make-payload.py show refused the payload part"
	python3 -I "$ROOT/bb10/loader/pack-bundle.py" show "$BUNDLE" | grep -E '^(entry|segment)' || true
	up "$BUNDLE" boot.bundle
fi

# secret key of the card markers: the host copy is the reference (the Android side uses the same value). Created if missing
if [ ! -f "$KEYF" ]; then
	mkdir -p "$(dirname "$KEYF")"
	( umask 077; python3 -I -c 'import secrets; print(secrets.token_hex(32))' > "$KEYF" )
	echo "CHOOSER host made a new card marker key: $KEYF (0600; the Android side must use the same value)"
fi
chmod 600 "$KEYF"
grep -Eq '^[0-9a-f]{64}$' "$KEYF" || die "$KEYF is not one line of 64 hex digits"
"$RSSH" "umask 077; cat > $STG/marker.key" < "$KEYF" || die "upload of the key failed"
[ "$(lsum "$KEYF")" = "$(rsum "$STG/marker.key")" ] || die "cksum of the key differs after the transfer"
echo "marker.key=$(lsha "$KEYF")" >> "$MAN"
echo "CHOOSER host up marker.key (the value is not printed)"

"$RSSH" "umask 077; cat > $STG/manifest" < "$MAN" || die "upload of the manifest failed"
"$RSSH" 'sh -s install' < "$H/device-install.sh"
