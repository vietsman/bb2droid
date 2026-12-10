#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Make the ramdisk for the boot bundle of the BlackBerry Classic from the ramdisk the Android
# build produced. Standard library only; runs on the host.
#
# By default the output is the build's ramdisk repacked unchanged (same names, modes and contents;
# file times set to 0 so that the same input gives the same bytes): a PLAIN ramdisk, the one the
# standard flavour uses. With --debug it is a DEBUG ramdisk, for the dev flavour only
# (devices/classic/android/flavours.json says which flavour uses which).
#
# ============================================================================
# WHAT --debug WEAKENS
#
# Booting with a debug ramdisk lowers the security of the running system in the following ways.
# The plain ramdisk has none of these effects; the system and vendor images are not touched
# either way.
#
#   ro.adb.secure=0
#       adb accepts any USB host without the RSA key confirmation. Whoever can
#       plug a cable into the phone gets an adb shell, also while the screen is
#       locked.
#   persist.sys.usb.config=adb
#       adb is switched on from the first boot, without the user enabling
#       "USB debugging".
#   ro.debuggable=1, ro.force.debuggable=1, and the file /force_debuggable
#       The system is treated as a debuggable build: `adb root` is allowed and
#       every app can be debugged and inspected regardless of its manifest.
#       (/force_debuggable is what makes init read /adb_debug.prop at all; it
#       only does so when the kernel command line carries
#       androidboot.verifiedbootstate=orange, i.e. the device counts as
#       unlocked.)
#   init.svc_debug.no_fatal.<service>=true for servicemanager,
#   hwservicemanager, vndservicemanager, lmkd, apexd, ueventd, keystore2, zygote
#       init no longer reboots the phone when one of these critical services
#       crashes four times before boot completes. The safety net that takes a
#       broken system down is gone: the phone stays up in a half-working state
#       (kept so that a failing service can be examined from a shell).
#   --prop k=v
#       Adds or replaces any property; whatever it sets overrides every
#       build.prop.
#
# Not a weakening, but a change in what is logged:
#   ro.logd.auditd.dmesg=false
#       logd no longer repeats SELinux audit lines (avc: denied) in the kernel
#       log. They remain in logcat (-b all).
#   --headless adds ro.zygote.disable_gl_preload=true
#       zygote does not preload the EGL driver.
#
# Use a debug ramdisk only on a phone you are developing on. Do not put it into anything that is
# handed to other people.
# ============================================================================
#
# How --debug works: two files are added to the build's ramdisk.img (a gzip-compressed newc cpio
# holding /init, /fstab.classic and empty mount points).
#
#   /force_debuggable   empty. When first-stage init sees it, it copies /adb_debug.prop to
#                       /debug_ramdisk/ and passes INIT_FORCE_DEBUGGABLE=true to the second
#                       stage (system/core/init/first_stage_init.cpp).
#   /adb_debug.prop     properties that second-stage init reads after every build.prop, so
#                       they override them (property_service.cpp PropertyLoadBootDefaults).
#
# Why it exists: a LineageOS userdebug build comes up with persist.sys.usb.config=none and
# ro.adb.secure=1, i.e. with adb off. During bring-up, before the display and the input
# devices work, there is no way to switch adb on or to confirm the RSA prompt. Nothing in these
# properties is needed for a normal boot: the plain ramdisk boots the same images, with adb off
# until the user turns it on and then asking for each computer's key.
#
# /userdebug_plat_sepolicy.cil is deliberately not added. With it, init compiles the policy
# on the device with secilc instead of using the precompiled one, which is slow and adds
# ways to fail. (SELinux is set to permissive separately, on the kernel command line.)
#
# Usage
#   mk-q20-ramdisk.py <ramdisk.img> -o <output.img> [--debug [--headless] [--prop k=v ...]]
#   mk-q20-ramdisk.py <ramdisk.img> --list
#     --debug      make a debug ramdisk (dev flavour only; see above)
#     --headless   with --debug: add the properties for booting without a display
#     --prop k=v   with --debug: add or replace a property in /adb_debug.prop
#     --no-debug   the default (a plain ramdisk); accepted for older command lines
#     --list       print the contents of the input and stop
#     --expect-fstab FILE   fail unless /fstab.classic in the ramdisk equals FILE
#   A plain ramdisk is refused when the input already holds a debug file (/force_debuggable,
#   /adb_debug.prop, /userdebug_plat_sepolicy.cil).
#   A listing with the mode, the properties and sha256 values is written to <output>.txt.
import argparse
import gzip
import hashlib
import io
import os
import sys

# The boot bundle may be at most 12 MiB and the kernel takes about 3.9 MiB of it, which
# leaves roughly 8.28 MiB for the ramdisk. Checked against 8 MiB to keep a margin.
INITRD_LIMIT = 8 * 1024 * 1024
# Fork, installation on the internal storage: with --emmc-map-slot the eMMC map travels in a second,
# uncompressed newc archive after the gzip one (the kernel unpacks concatenated archives; an uncompressed
# one must start at a multiple of 4 bytes, zero bytes before it are skipped). It holds one file, /emmc.map,
# of MAP_SLOT_BYTES: this first line and zero bytes. The installer finds the line in the boot bundle, puts
# the phone's verified map there, pads it with zero bytes to the same length (q20-emmc-init stops reading
# at the first zero byte) and recomputes the bundle's checksums; nothing else of the bundle changes.
MAP_SLOT_LINE = b'BB2DROID-EMMC-MAP-SLOT 1\n'
MAP_SLOT_BYTES = 16384

BASE_PROPS = [
    ('ro.adb.secure', '0'),
    ('ro.debuggable', '1'),
    ('ro.force.debuggable', '1'),
    ('persist.sys.usb.config', 'adb'),
    # When a critical service dies four times before boot completes, init reboots with
    # LOG(FATAL); the phone then returns to BB10 and the shell is lost. During bring-up the
    # dying service has to be examined from the shell, so the reboot is suppressed.
    ('init.svc_debug.no_fatal.servicemanager', 'true'),
    ('init.svc_debug.no_fatal.hwservicemanager', 'true'),
    ('init.svc_debug.no_fatal.vndservicemanager', 'true'),
    ('init.svc_debug.no_fatal.lmkd', 'true'),
    ('init.svc_debug.no_fatal.apexd', 'true'),
    ('init.svc_debug.no_fatal.ueventd', 'true'),
    ('init.svc_debug.no_fatal.keystore2', 'true'),
    ('init.svc_debug.no_fatal.zygote', 'true'),
]
DIAG_PROPS = [
    # Stops logd from writing SELinux audit lines (avc: denied) back to /dev/kmsg. A
    # permissive boot produces so many that they quickly overwrite the 256 KiB ram_console.
    # They remain in logcat (-b all).
    ('ro.logd.auditd.dmesg', 'false'),
]
# Files that make a ramdisk a debug ramdisk (first_stage_init.cpp reads the first; the third
# makes init compile the userdebug policy).
DEBUG_FILES = ('force_debuggable', 'adb_debug.prop', 'userdebug_plat_sepolicy.cil')
HEADLESS_PROPS = [
    # zygote does not preload the EGL driver (no display, no KGSL).
    ('ro.zygote.disable_gl_preload', 'true'),
]


def die(msg):
    sys.stderr.write('mk-q20-ramdisk: ' + msg + '\n')
    sys.exit(1)


def read_cpio(data):
    """newc cpio -> [(name, mode, uid, gid, nlink, mtime, rdevmajor, rdevminor, bytes)]"""
    out = []
    off = 0
    while True:
        if data[off:off + 6] not in (b'070701', b'070702'):
            die('not a cpio magic at offset %d: %r' % (off, data[off:off + 6]))
        f = [int(data[off + 6 + 8 * i:off + 14 + 8 * i], 16) for i in range(13)]
        _ino, mode, uid, gid, nlink, mtime, fsize, _dmaj, _dmin, rmaj, rmin, nsize, _chk = f
        name = data[off + 110:off + 110 + nsize - 1].decode()
        off = (off + 110 + nsize + 3) & ~3
        body = data[off:off + fsize]
        off = (off + fsize + 3) & ~3
        if name == 'TRAILER!!!':
            break
        out.append((name, mode, uid, gid, nlink, mtime, rmaj, rmin, body))
    return out


def write_cpio(entries):
    b = io.BytesIO()
    ino = 300000

    def put(name, mode, uid, gid, nlink, mtime, rmaj, rmin, body):
        nonlocal ino
        n = name.encode() + b'\0'
        hdr = '070701' + ''.join('%08X' % v for v in (ino, mode, uid, gid, nlink, mtime, len(body), 0, 0, rmaj, rmin,
                                                      len(n), 0))
        ino += 1
        b.write(hdr.encode())
        b.write(n)
        b.write(b'\0' * (-b.tell() % 4))
        b.write(body)
        b.write(b'\0' * (-b.tell() % 4))
    for e in entries:
        put(*e)
    put('TRAILER!!!', 0, 0, 0, 1, 0, 0, 0, b'')
    b.write(b'\0' * (-b.tell() % 512))
    return b.getvalue()


def main():
    ap = argparse.ArgumentParser(
        description='Make the ramdisk for the boot bundle: the build\'s ramdisk repacked (default) or, with '
                    '--debug, a debug ramdisk (unauthenticated adb and more; see the comment block at the top of '
                    'this file for what it weakens).')
    ap.add_argument('ramdisk')
    ap.add_argument('-o', '--output')
    ap.add_argument('--debug', action='store_true', help='make a debug ramdisk (dev flavour only)')
    ap.add_argument('--headless', action='store_true', help='with --debug: properties for booting without a display')
    ap.add_argument('--prop', action='append', default=[], metavar='k=v', help='with --debug: add a property')
    ap.add_argument('--no-debug', action='store_true', help='the default; accepted for older command lines')
    ap.add_argument('--list', action='store_true', help='only print the contents of the input')
    ap.add_argument('--expect-fstab', help='/fstab.classic in the ramdisk must equal this file')
    ap.add_argument('--emmc-init', help='(fork) installation on the internal storage: this executable becomes /init and the '
                    "build's init /init.android (android/emmc-init)")
    ap.add_argument('--emmc-map', help='(fork) with --emmc-init: the verified extent map of bb10/emmc-map, as /emmc.map')
    ap.add_argument('--emmc-map-slot', action='store_true',
                    help='(fork) with --emmc-init, for a release: an empty /emmc.map of %d bytes in an uncompressed '
                         'archive of its own, which the installer fills with the phone\'s map' % MAP_SLOT_BYTES)
    a = ap.parse_args()
    if a.debug and a.no_debug:
        die('--debug and --no-debug contradict each other')
    if not a.debug and (a.headless or a.prop):
        die('--headless and --prop only apply to a debug ramdisk (--debug)')
    raw = open(a.ramdisk, 'rb').read()
    if raw[:2] != b'\x1f\x8b':
        die('%s is not gzip (the kernel configuration enables only RD_GZIP and RD_LZ4, and this tool '
            'handles only gzip)' % a.ramdisk)
    entries = read_cpio(gzip.decompress(raw))
    names = [e[0] for e in entries]
    if a.list:
        for e in entries:
            print('%06o %5d %5d %8d %s' % (e[1], e[2], e[3], len(e[8]), e[0]))
        return
    if not a.output:
        die('-o is required')
    for need in ('init', 'fstab.classic', 'debug_ramdisk', 'dev', 'proc', 'sys'):
        if need not in names:
            die('the input has no /%s' % need)
    fstab = [e for e in entries if e[0] == 'fstab.classic'][0][8]
    if a.expect_fstab and open(a.expect_fstab, 'rb').read() != fstab:
        die('/fstab.classic in the ramdisk differs from %s (rebuild the ramdisk)' % a.expect_fstab)
    for n in DEBUG_FILES:
        if n in names:
            die('the input already has /%s (a debug file); give the ramdisk.img the build made' % n)
    if bool(a.emmc_init) != (bool(a.emmc_map) or a.emmc_map_slot) or (a.emmc_map and a.emmc_map_slot):
        die('--emmc-init goes with one of --emmc-map and --emmc-map-slot')
    if a.emmc_init:
        # Fork: the first step of the ramdisk for the eMMC runs as /init and then runs the build's init.
        if 'init.android' in names or 'emmc.map' in names:
            die('the input already has /init.android or /emmc.map')
        if b'/dev/block/dm-0' not in fstab:
            die('/fstab.classic is not the eMMC fstab (build with Q20_STORAGE=emmc)')
        exe = open(a.emmc_init, 'rb').read()
        if exe[:4] != b'\x7fELF':
            die('%s is not an executable' % a.emmc_init)
        entries = [(('init.android',) + e[1:]) if e[0] == 'init' else e for e in entries]
        entries.append(('init', 0o100750, 0, 0, 1, 0, 0, 0, exe))
        if a.emmc_map:
            text = open(a.emmc_map, 'rb').read()
            if not text.startswith(b'BB2DROID-EMMC-MAP 1\n') or b'\ncrc32 ' not in text:
                die('%s is not an extent map of bb10/emmc-map (only the lines between MAP BEGIN and MAP END)'
                    % a.emmc_map)
            entries.append(('emmc.map', 0o100640, 0, 0, 1, 0, 0, 0, text))
    props = []
    if a.debug:
        props = list(BASE_PROPS) + DIAG_PROPS
        if a.headless:
            props += HEADLESS_PROPS
        for kv in a.prop:
            if '=' not in kv:
                die('--prop takes k=v: %s' % kv)
            k, v = kv.split('=', 1)
            props = [p for p in props if p[0] != k] + [(k, v)]
        # The property file is kept ASCII.
        text = '# Debug overrides added by mk-q20-ramdisk.py --debug. They weaken security; not for general use.\n'
        text += ''.join('%s=%s\n' % kv for kv in props)
        entries.append(('force_debuggable', 0o100644, 0, 0, 1, 0, 0, 0, b''))
        entries.append(('adb_debug.prop', 0o100644, 0, 0, 1, 0, 0, 0, text.encode()))
    # Sorted by name, so that a directory precedes its files (a parent precedes its
    # children). mtime is fixed at 0 so that the same input gives the same bytes.
    entries = sorted(((n, m, u, g, nl, 0, rj, rn, body) for (n, m, u, g, nl, _t, rj, rn, body) in entries),
                     key=lambda e: e[0])
    cpio = write_cpio(entries)
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode='wb', compresslevel=9, mtime=0, filename='') as z:
        z.write(cpio)
    out = buf.getvalue()
    # Round trip: unpack again and compare names, modes and contents.
    back = read_cpio(gzip.decompress(out))
    if [(e[0], e[1], e[8]) for e in back] != [(e[0], e[1], e[8]) for e in entries]:
        die('round-trip check failed')
    if a.emmc_map_slot:
        out += b'\0' * (-len(out) % 4)
        at = len(out)
        slot = MAP_SLOT_LINE + bytes(MAP_SLOT_BYTES - len(MAP_SLOT_LINE))
        out += write_cpio([('emmc.map', 0o100640, 0, 0, 1, 0, 0, 0, slot)])
        tail = read_cpio(out[at:])
        if [(e[0], e[8]) for e in tail] != [('emmc.map', slot)] or out.count(MAP_SLOT_LINE) != 1:
            die('round-trip check of the map slot failed')
    if not a.debug and any(e[0] in DEBUG_FILES for e in back):
        die('internal error: a debug file in a plain ramdisk')
    if len(out) > INITRD_LIMIT:
        die('the output of %d bytes exceeds the initrd limit of %d' % (len(out), INITRD_LIMIT))
    with open(a.output, 'wb') as f:
        f.write(out)
    sha = hashlib.sha256(out).hexdigest()
    mode = 'debug' if a.debug else 'plain'
    with open(a.output + '.txt', 'w') as f:
        f.write('mode   %s\n' % mode)
        f.write('input  %s  %d bytes  sha256 %s\n' % (os.path.basename(a.ramdisk), len(raw), hashlib.sha256(raw).hexdigest()))
        f.write('output %s  %d bytes  sha256 %s\n' % (os.path.basename(a.output), len(out), sha))
        f.write('cpio   %d bytes (uncompressed), initrd limit check %d\n' % (len(cpio), INITRD_LIMIT))
        f.write('fstab.classic sha256 %s\n\n' % hashlib.sha256(fstab).hexdigest())
        for e in entries:
            f.write('%06o %5d %5d %8d /%s\n' % (e[1], e[2], e[3], len(e[8]), e[0]))
        if a.emmc_map_slot:
            f.write('%06o %5d %5d %8d /emmc.map (map slot, second archive, uncompressed)\n' % (0o100640, 0, 0,
                                                                                            MAP_SLOT_BYTES))
        if props:
            f.write('\n/adb_debug.prop:\n' + ''.join('  %s=%s\n' % kv for kv in props))
    print('%s  %d bytes  sha256 %s' % (a.output, len(out), sha))
    print('  %d bytes uncompressed, %.0f%% of the limit of %d bytes' % (len(cpio), 100.0 * len(out) / INITRD_LIMIT, INITRD_LIMIT))
    if a.debug:
        print('  DEBUG ramdisk: unauthenticated adb, debuggable system, no reboot on critical service '
              'crashes. dev flavour only; do not distribute.')
    else:
        print('  plain ramdisk: the build\'s ramdisk without debug additions.')


if __name__ == '__main__':
    main()
