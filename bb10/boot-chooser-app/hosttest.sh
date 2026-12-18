#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Host tests of the boot chooser app (no phone needed).
#   1. Does make-bar.py rebuild, byte for byte, BAR packages made by the SDK packager ("BlackBerry Elf BAR Packager
#      1.11" -devMode)? Those packages cannot be part of this repository: point BB2DROID_APP_SDK_BARS at a folder holding
#      some (*.bar). Each one is unpacked and rebuilt from its own bar-descriptor.xml, files and time stamp, then
#      compared with cmp. Without the variable this part is skipped with a notice.
#   2. out/boot-chooser.bar (if built): manifest fields, permissions, SHA-512 of the assets.
#   3. The screens (ui.c, gfx.c, chan.c + font_data.c generated from DejaVu Sans) are built for the host and run
#      through the scenarios of hosttest/uitest.c (merging PPS deltas, request format, screen changes, the default
#      button of the confirmation, progress, failure, end of a rehearsal, settings requests, boot choice, notices,
#      key focus). The screens are rendered into a temporary folder that is deleted afterwards; set
#      BB2DROID_APP_SHOT_DIR to a folder outside the repository to keep them as PNG files plus a contact sheet.
#      main.c (window, BPS) is phone-only and is only compiled, by build.sh.
#      Before that: make-font.py must refuse a font file that is not the one of the recorded DejaVu release.
# Variables: BB2DROID_APP_SDK_BARS, BB2DROID_APP_SHOT_DIR, BB2DROID_FONT_DIR (default local/dejavu at the repository root).
# Success: the last line is "app-test PASS=<n> FAIL=0".
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
W=$(mktemp -d "${TMPDIR:-/tmp}/boot-chooser-app-test.XXXXXX")
trap 'rm -rf "$W"' EXIT
P=0; F=0
ok() { P=$((P + 1)); echo "  PASS $*"; }
bad() { F=$((F + 1)); echo "  FAIL $*"; }

echo "== 1. make-bar.py rebuilds BAR packages made by the SDK packager byte for byte"
n=0
for b in "${BB2DROID_APP_SDK_BARS:-}"/*.bar; do
	[ -n "${BB2DROID_APP_SDK_BARS:-}" ] || break
	[ -f "$b" ] || continue
	n=$((n + 1))
	rm -rf "$W/x"; mkdir "$W/x"; (cd "$W/x" && unzip -q "$b")
	dt=$(zipinfo -T "$b" | awk 'NR == 3 { print $7 }')
	d="$(echo "$dt" | cut -c1-4)-$(echo "$dt" | cut -c5-6)-$(echo "$dt" | cut -c7-8)T$(echo "$dt" | cut -c10-11):$(echo "$dt" | cut -c12-13):$(echo "$dt" | cut -c14-15)"
	python3 -I "$HERE/make-bar.py" "$W/x/native/bar-descriptor.xml" "$W/x/native" "$W/re.bar" --date "$d" > /dev/null
	if cmp -s "$W/re.bar" "$b"; then ok "$(basename "$b") identical"; else bad "$(basename "$b") differs"; fi
done
if [ -z "${BB2DROID_APP_SDK_BARS:-}" ]; then echo "  SKIPPED: BB2DROID_APP_SDK_BARS is not set (folder with BAR packages made by the SDK packager)"
elif [ $n -eq 0 ]; then echo "  SKIPPED: no *.bar in $BB2DROID_APP_SDK_BARS"; fi

echo "== 2. out/boot-chooser.bar"
B=$HERE/out/boot-chooser.bar
if [ -f "$B" ]; then
	unzip -tq "$B" > /dev/null && ok "zip check" || bad "zip check"
	MF=$(unzip -p "$B" META-INF/MANIFEST.MF)
	for l in "Package-Name: org.bb2droid.bootchooser" "Package-Id: testDev_bootchooser0e27d4af" "Application-Development-Mode: true" \
		"Entry-Point: app/native/boot-chooser-app" "Entry-Point-Icon: native/icon.png" "Entry-Point-System-Actions: run_native" \
		"Package-Version: 1.2.0.3" "Application-Name: Android Switcher" \
		"Application-Description: Switch from BB10 to Android, follow every step, and choose what starts at boot."; do
		echo "$MF" | grep -qx "$l" && ok "$l" || bad "not in the manifest: $l"
	done
	echo "$MF" | grep -q '^Entry-Point-User-Actions' && bad "the manifest has User-Actions" || ok "no user permissions (run_native only)"
	unzip -l "$B" | awk 'NR > 3 && $4 ~ /^(META|native)/ { print $4 }' > "$W/names"
	[ "$(cat "$W/names" | tr '\n' ' ')" = "META-INF/MANIFEST.MF native/bar-descriptor.xml native/boot-chooser-app native/icon.png native/FONT-LICENSE.txt " ] && ok "entry order" || bad "entries: $(cat "$W/names" | tr '\n' ' ')"
	for a in bar-descriptor.xml boot-chooser-app icon.png FONT-LICENSE.txt; do
		want=$(echo "$MF" | awk -v n="Archive-Asset-Name: native/$a" '$0 == n { f = 1; next } f && /^Archive-Asset-SHA-512-Digest: / { print substr($0, 31); exit }')
		have=$(unzip -p "$B" "native/$a" | python3 -I -c 'import sys, hashlib, base64; print(base64.urlsafe_b64encode(hashlib.sha512(sys.stdin.buffer.read()).digest()).decode().rstrip("="))')
		[ -n "$want" ] && [ "$want" = "$have" ] && ok "SHA-512 $a" || bad "SHA-512 $a"
	done
	unzip -p "$B" native/icon.png > "$W/icon.png"; file "$W/icon.png" | grep -q '90 x 90' && ok "icon is 90x90" || bad "icon size"
	echo "$MF" | LC_ALL=C grep -q '[^ -~]' && bad "non-ASCII character in the manifest" || ok "the manifest is ASCII"
else
	echo "  SKIPPED: out/boot-chooser.bar is not built (run $HERE/build.sh first)"
fi

echo "== 3. screens, input, channel (host build)"
FONTS=${BB2DROID_FONT_DIR:-$ROOT/local/dejavu}
mkdir "$W/otherfont"
cp "$FONTS/DejaVuSans-Bold.ttf" "$W/otherfont/" 2> /dev/null
{ cat "$FONTS/DejaVuSans.ttf"; echo; } > "$W/otherfont/DejaVuSans.ttf" 2> /dev/null
if python3 -I "$HERE/make-font.py" "$W/otherfont" "$W/font_other.c" > /dev/null 2> "$W/font.err"; then
	bad "make-font.py accepted a font file that differs from the recorded release"
elif grep -q 'DejaVu Fonts 2.33' "$W/font.err" && [ ! -e "$W/font_other.c" ]; then
	ok "make-font.py refuses a font file that differs from the recorded release and names the release"
else
	bad "make-font.py failed without naming the expected release: $(cat "$W/font.err")"
fi
# GCC's -Wformat-truncation reports every snprintf whose text may be cut to the size of its buffer. ui.c cuts long
# status lines that way on purpose, and the compiler the app is built with (clang) does not report it. Only GCC gets
# the option, so the set of diagnostics under clang stays what it was.
NOTRUNC=""
case $(cc --version 2> /dev/null) in *"Free Software Foundation"*) NOTRUNC=-Wno-format-truncation ;; esac
if python3 -I "$HERE/make-font.py" "$FONTS" "$W/font_data.c" > /dev/null &&
	cc -std=c17 -O2 -Wall -Wextra -Werror $NOTRUNC -I"$HERE" -o "$W/uitest" "$HERE/hosttest/uitest.c" "$HERE/ui.c" "$HERE/gfx.c" "$HERE/chan.c" "$W/font_data.c"; then
	ok "host build (-Wall -Wextra -Werror)"
	SH=$W/shots
	mkdir -p "$SH" "$W/ch"
	"$W/uitest" "$SH" "$W/ch" > "$W/ui.out" 2>&1
	cat "$W/ui.out"
	P=$((P + $(grep -c '^  PASS' "$W/ui.out")))
	F=$((F + $(grep -c '^  FAIL' "$W/ui.out")))
	grep -q '^ui-test PASS=[0-9]* FAIL=0$' "$W/ui.out" && ok "uitest ran to the end" || bad "uitest did not finish or failed"
	ns=$(ls "$SH" | grep -c '^[0-9].*\.ppm$')
	[ "$ns" -ge 14 ] && ok "$ns screens rendered" || bad "only $ns screens rendered (14 expected)"
	if [ -n "${BB2DROID_APP_SHOT_DIR:-}" ]; then
		case $(cd "$BB2DROID_APP_SHOT_DIR" 2> /dev/null && pwd -P)/ in
		/) echo "  not kept: BB2DROID_APP_SHOT_DIR is not an existing folder" ;;
		"$(cd "$ROOT" && pwd -P)"/*) echo "  not kept: BB2DROID_APP_SHOT_DIR is inside the repository" ;;
		*) python3 -I - "$SH" "$BB2DROID_APP_SHOT_DIR" <<'PYEOF' || echo "  could not write the PNG files"
import glob, os, sys
from PIL import Image
src, d = sys.argv[1], sys.argv[2]
pngs = []
for f in sorted(glob.glob(os.path.join(src, '[0-9]*.ppm'))):
    pngs.append(os.path.join(d, os.path.basename(f)[:-4] + '.png'))
    Image.open(f).save(pngs[-1])
cols, s = 4, 360
rows = (len(pngs) + cols - 1) // cols
sheet = Image.new('RGB', (cols * s + (cols - 1) * 8, rows * s + (rows - 1) * 8), (90, 90, 90))
for i, f in enumerate(pngs):
    sheet.paste(Image.open(f).resize((s, s), Image.LANCZOS), ((i % cols) * (s + 8), (i // cols) * (s + 8)))
sheet.save(os.path.join(d, 'sheet.png'))
print('  %d screens -> %s' % (len(pngs), os.path.join(d, 'sheet.png')))
PYEOF
		;;
		esac
	fi
else
	bad "host build"
fi
LC_ALL=C grep -n '[^ -~	]' "$HERE/ui.c" > /dev/null && bad "non-ASCII character in ui.c (screen text is English, symbols as escapes)" || ok "ui.c is ASCII (symbols as \\x escapes)"
echo "app-test PASS=$P FAIL=$F"
[ "$F" = 0 ]
