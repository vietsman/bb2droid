#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Makes a release folder for the installer's host tests. For tests only: nothing in it runs on a phone.

    make_fixture_release.py --out FOLDER --sha256-file PATH [--release ID] [--generation N]

The folder has the form installer/lib/release.py describes: release.json and the files it names,
for both flavours. The files are stand-ins:
  - sha256-file is the program at PATH (bb10/boot-chooser/sha256-file.c built for this computer),
    because the phone-side scripts run it;
  - the four other tools, start.sh and the boot chooser are short shell scripts; the boot chooser
    stand-in implements `enable`, `disable` and `set` the way the real one changes the files,
    `serve` and `status` as far as the installer uses them, and appends every call to
    state/chooser-calls;
  - the app package is a zip with the manifest lines the stock installer reads;
  - the images are a few MiB of fixed pseudo-random bytes (not file systems; the card writer then
    sends them whole), the vendor images xz-packed;
  - the dev flavour has its own bundle and images;
  - with --emmc, the files of the internal storage too: emmc-map is a stand-in program (EMMC_MAP) that
    makes and maps files the way bb10/emmc-map does, with made-up sectors; boot-emmc.bundle is a boot
    bundle with a valid header and segments whose ramdisk ends in the empty map slot; vendor-emmc.img
    is a few MiB like the other images.
The same arguments always give the same bytes. --generation changes the boot bundle and the
vendor image (for update tests) and nothing else.
"""
import argparse
import hashlib
import io
import json
import lzma
import os
import shutil
import struct
import sys
import zipfile

MIB = 1 << 20
PACKAGE_ID = 'testDev_bootchooserfixture0'
DNAME = 'org.bb2droid.bootchooser.' + PACKAGE_ID

CHOOSER = '''#!/bin/sh
# Stand-in for boot-chooser.sh in the installer's host tests. It keeps to what the phone's shell has.
D=${0%/*}
S=$D/../state
R=$D/../../../..	# the phone's root folder, from the place of this file in the add-on's data folder
print -r - "$*" >> "$S/chooser-calls"
BOOT=$(pidin info 2> /dev/null | awk '{ for (i = 1; i <= NF; i++) if ($i ~ /^BootTime:/) { s = $(i + 1); for (j = i + 2; j <= NF; j++) s = s "_" $j; print s; exit } }')
# The real service is a resident process and "running" is a pid file of this boot whose process is alive. Here no
# process stays behind: the pid file names a process number that no computer gives out, and "running" is a pid file
# of this boot.
serving() { [ -s "$S/serve.pid" ] && [ "$(awk 'NR == 1 { print $2 }' "$S/serve.pid")" = "$BOOT" ]; }
case ${1:-} in
enable) rm -f "$S/disable"; [ -f "$D/trusted.full" ] && cp "$D/trusted.full" "$D/trusted" ;;
disable) : > "$S/disable"; : > "$S/cancel"; print -r - boot-chooser.sh > "$D/trusted"; rm -f "$S/serve.pid" ;;
set) awk -v k="$2" 'index($0, k "=") != 1' "$S/settings" > "$S/settings.new"; print -r - "$2=$3" >> "$S/settings.new"; mv "$S/settings.new" "$S/settings" ;;
serve)
	[ -f "$S/disable" ] && { print -r - "serve: disable file present, not starting"; exit 0; }
	serving && { print -r - "serve: already running"; exit 0; }
	[ -f "$S/app" ] || { print -r - "serve: no app record -> the app channel is not opened"; exit 0; }
	[ -f "$R/.fake/serve-fails" ] && { print -r - "serve: could not open the app channel"; exit 1; }
	print -r - "2147483646 $BOOT" > "$S/serve.pid"
	mkdir -p "$R/pps/services/bb2droid"
	print -r - "==== boot-chooser serve"
	;;
serve-restart) rm -f "$S/serve.pid"; sh "$0" serve >> "$S/boot.log" 2>&1 ;;
status)
	# the two lines the installer reads, with the conditions the real chooser has for them
	p=$(ls -ldn "$R/var/rootdata/bb2droid" 2> /dev/null | awk 'NR == 1 { print $1 " " $3 " " $4 }')
	q=$(ls -ldn "$R/var/rootdata" 2> /dev/null | awk 'NR == 1 { print $1 " " $3 " " $4 }')
	r=bad
	case $p in d????[!w]??[!w]?" 0 "*) case $q in d????????[tT]" 0 "* | d????[!w]??[!w]?" 0 "*) r=OK ;; esac ;; esac
	print -r - "2000-01-01 00:00:00 run folder (tzwdt state): $r"
	if serving; then print -r - "2000-01-01 00:00:00 serve: pid 2147483646"; else print -r - "2000-01-01 00:00:00 serve: not running"; fi
	;;
esac
exit 0
'''


# Stand-in for bb10/emmc-map in the installer's host tests. Its output has the form of the real tool's; where a file
# lies is made up: the files follow each other from a fixed sector, in pieces of 124 MiB with a gap after each, so
# that a map has several extents per file. Knobs in <root>/.fake: emmc-map-shift (a number of sectors added to every
# position, as if the file system had moved the files), emmc-verify-fails (verify finds a difference).
EMMC_MAP = r'''#!@PYTHON@
import os, sys, zlib
USER0, SIZE, PIECE = 2883584, 27652096, 253952
ORDER = ('system.img', 'vendor.img', 'userdata.img', 'firmware.img')
fake = os.path.join(os.environ.get('B2D_FAKE_ROOT', '/nonexistent'), '.fake')
def knob(name):
    try:
        with open(os.path.join(fake, name)) as data:
            return data.read().strip() or '1'
    except OSError:
        return None
args = sys.argv[1:]
offset = sample = None
while args and args[0].startswith('-'):
    if args[0] == '--offset': offset, args = int(args[1]), args[2:]
    elif args[0] == '--sample': sample, args = int(args[1]), args[2:]
    elif args[0] == '-l': args = args[2:]
    else: break
def result(rc, verdict):
    print('EMMCMAP RESULT rc=%d %s' % (rc, verdict)); sys.exit(rc)
print('EMMCMAP begin stand-in args=%s' % ' '.join(sys.argv[1:]))
if offset != USER0: result(6, 'unknown partition offset')
command, files = args[0], args[1:]
if command == 'prepare':
    path, size = files[0], int(files[1])
    if os.path.exists(path) or size % 512: result(6, 'refused')
    with open(path, 'wb') as made: made.truncate(size)
    result(0, 'prepared')
if command not in ('map', 'verify') or not files: result(1, 'usage')
lines = ['BB2DROID-EMMC-MAP 1', 'device /dev/emmc/user0 offset %d size %d' % (USER0, SIZE)]
extents = []
at = USER0 + 400000 + int(knob('emmc-map-shift') or 0)
for name in ORDER:
    path = [f for f in files if os.path.basename(f) == name]
    if not path: continue
    size = os.path.getsize(path[0])
    lines.append('file %s bytes %d inplace 1' % (name, size))
    first = 0
    while first < size // 512:
        count = min(PIECE, size // 512 - first)
        extents.append('extent %s %d %d %d' % (name, first, at, count))
        first += count; at += count + 4096
if command == 'verify' and knob('emmc-verify-fails'):
    print('EMMCMAP verify differing=1'); result(3, 'map differs')
text = ''.join(line + '\n' for line in lines + extents)
print('MAP BEGIN'); sys.stdout.write(text); print('crc32 %08x' % (zlib.crc32(text.encode()) & 0xffffffff)); print('MAP END')
result(0, 'map' if command == 'map' else 'map sampled' if sample else 'map verified')
'''


def emmc_bundle(label):
    """A boot bundle as bb10/loader/make-boot-bundle.sh makes one for the internal storage: the blob's header with
    three segments (kernel, boot parameters, ramdisk) and their checksums; the ramdisk is made-up bytes followed by
    the uncompressed archive that holds the empty map slot (android/ramdisk/mk-q20-ramdisk.py --emmc-map-slot)."""
    def u32(data, at):
        return struct.unpack_from('<I', data, at)[0]

    def rol1(value):
        return ((value << 1) | (value >> 31)) & 0xFFFFFFFF

    def seg_sum(data):
        data = bytes(data) + bytes(-len(data) % 4)
        h = 0
        for at in range(0, len(data), 4):
            h = (rol1(h) + u32(data, at)) & 0xFFFFFFFF
        return h

    def blob_sum(blob):
        h = 0
        for at in range(0, len(blob), 4):
            if 0x180 <= at < 0x200:
                continue
            h = (rol1(h) + (0 if at == 0x1C else u32(blob, at))) & 0xFFFFFFFF
        return h

    slot = b'BB2DROID-EMMC-MAP-SLOT 1\n' + bytes(16384 - 25)
    name = b'emmc.map\0'

    def entry(filename, body, mode):
        head = '070701' + ''.join('%08X' % value for value in (1, mode, 0, 0, 1, 0, len(body), 0, 0, 0, 0,
                                                               len(filename), 0))
        data = head.encode() + filename
        data += bytes(-len(data) % 4) + body
        return data + bytes(-len(data) % 4)
    archive = entry(name, slot, 0o100640) + entry(b'TRAILER!!!\0', b'', 0)
    archive += bytes(-len(archive) % 512)
    ramdisk = noise('ramdisk ' + label, 3001)
    ramdisk += bytes(-len(ramdisk) % 4) + archive
    segments = [(0x92000000, noise('kernel ' + label, 8192)), (0x90000100, noise('atags ' + label, 256)),
                (0x93000000, ramdisk)]
    blob = bytearray(0x240)
    struct.pack_into('<II', blob, 0x004, 0x48443242, 0x424F4C42)
    struct.pack_into('<II', blob, 0x014, len(blob), 0x1000)
    struct.pack_into('<IIIII', blob, 0x074, 0x92000000, 0, 4960, 0x90000100, len(segments))
    for index, (dst, body) in enumerate(segments):
        struct.pack_into('<III', blob, 0x0C0 + 16 * index, dst, len(body), seg_sum(body))
    struct.pack_into('<I', blob, 0x01C, blob_sum(blob))
    return bytes(blob) + b''.join(body + bytes(-len(body) % 4) for _dst, body in segments)


def noise(label, size):
    return hashlib.shake_256(label.encode()).digest(size)


def bar():
    """A zip like a BAR, with fixed times so that the bytes are always the same."""
    data = io.BytesIO()
    with zipfile.ZipFile(data, 'w') as package:
        head = ('Archive-Manifest-Version: 1.2\nPackage-Name: org.bb2droid.bootchooser\nPackage-Id: %s\n'
                'Application-Development-Mode: true\n' % PACKAGE_ID)
        package.writestr(zipfile.ZipInfo('META-INF/MANIFEST.MF', (2000, 1, 1, 0, 0, 0)), head)
        package.writestr(zipfile.ZipInfo('native/boot-chooser', (2000, 1, 1, 0, 0, 0)), noise('app', 3000))
    return data.getvalue()


def make(out, sha256_file, release='0.1.0-test', generation=1, flavours=('standard', 'dev'), info=False, emmc=False):
    """flavours: the flavours the folder has. info: also write release-info.txt with the lines
    tools/release/package.py reads, as a release for publication has them (dev: as a dev release)."""
    os.makedirs(out, exist_ok=True)
    assets = []

    def add(name, role, flavours, data, **more):
        with open(os.path.join(out, name), 'wb') as target:
            target.write(data)
        entry = {'file': name, 'role': role, 'flavours': flavours, 'size': len(data),
                 'sha256': hashlib.sha256(data).hexdigest()}
        entry.update(more)
        assets.append(entry)

    both = list(flavours)
    with open(sha256_file, 'rb') as tool:
        add('sha256-file', 'sha256-file', both, tool.read())
    for tool in ('handoff-loader', 'pmem-object', 'tzwdt-state', 'physmem-read'):
        add(tool, tool, both, ('#!/bin/sh\n# stand-in for %s in the host tests\necho "%s stand-in"\n' % (tool, tool)).encode())
    add('boot-chooser.sh', 'boot-chooser.sh', both, CHOOSER.encode())
    add('start.sh', 'start.sh', both, b'#!/bin/sh\n# stand-in for start.sh in the host tests\nexit 0\n')
    add('settings.example', 'settings.example', both, b'default=android\nauto=0\narmed=0\npmem=bfefb000\npark=bff7b000\n')
    add('boot-chooser.bar', 'boot-chooser.bar', both, bar(), dname=DNAME, package_id=PACKAGE_ID)
    add('libslog2.so.1', 'autostart-hook', both, noise('hook', 5000))
    for flavour in both:
        add('boot-%s.bundle' % flavour, 'boot.bundle', [flavour], noise('bundle %s %d' % (flavour, generation), 4096))
        add('system-%s.img' % flavour, 'system.img', [flavour], noise('system ' + flavour, 4 * MIB))
        vendor = noise('vendor %s %d' % (flavour, generation), 4 * MIB)
        add('vendor-%s.img.xz' % flavour, 'vendor.img', [flavour], lzma.compress(vendor, preset=0), packed='xz',
            unpacked_size=len(vendor), unpacked_sha256=hashlib.sha256(vendor).hexdigest())
        if emmc:
            add('boot-emmc-%s.bundle' % flavour, 'boot-emmc.bundle', [flavour],
                emmc_bundle('%s %d' % (flavour, generation)))
            vendor = noise('vendor emmc %s %d' % (flavour, generation), 3 * MIB)
            add('vendor-emmc-%s.img.xz' % flavour, 'vendor-emmc.img', [flavour], lzma.compress(vendor, preset=0),
                packed='xz', unpacked_size=len(vendor), unpacked_sha256=hashlib.sha256(vendor).hexdigest())
    if emmc:
        add('emmc-map', 'emmc-map', both, EMMC_MAP.replace('@PYTHON@', sys.executable).encode())
    description = {'schema': 1, 'release': release, 'device': 'classic',
                   'platform_cert_sha256': {flavour: hashlib.sha256(('cert ' + flavour).encode()).hexdigest()
                                            for flavour in both},
                   'assets': assets}
    with open(os.path.join(out, 'release.json'), 'w') as target:
        json.dump(description, target, indent=1)
        target.write('\n')
    if info:
        dev = int('dev' in both)
        with open(os.path.join(out, 'release-info.txt'), 'w') as target:
            target.write('release=%s\nflavour=%s\nusb_root_shell=%d\nramdisk_debug=%d\nplatform_cert_is_aosp_test=%d\n'
                         'kernel_devmem=%d\nkernel_builtin_firmware=none\nnot_for_publication=none\n'
                         % (release, both[0], dev, dev, dev, dev))
    return description


def main():
    parser = argparse.ArgumentParser(description='Make a release folder for the installer host tests.')
    parser.add_argument('--out', required=True)
    parser.add_argument('--sha256-file', required=True, help='sha256-file built for this computer')
    parser.add_argument('--release', default='0.1.0-test')
    parser.add_argument('--generation', type=int, default=1)
    parser.add_argument('--emmc', action='store_true', help='also the files of the internal storage')
    options = parser.parse_args()
    if os.path.exists(options.out):
        shutil.rmtree(options.out)
    make(options.out, options.sha256_file, options.release, options.generation, options.emmc)
    print('fixture release: %s' % options.out)


if __name__ == '__main__':
    main()
