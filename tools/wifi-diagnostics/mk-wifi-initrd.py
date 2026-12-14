#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Builds the diagnostic Wi-Fi ramdisk (gzip cpio) that is loaded on top of the diagnostic kernel.

    python3 -I tools/wifi-diagnostics/mk-wifi-initrd.py [--fw stock|alt] [--auto] [-o OUTPUT]
                                                        [--firmware-dir DIR] [--tools-dir DIR]

Does not touch the phone.

Why a separate ramdisk: the stock firmware and NVRAM cannot be redistributed, so they are neither in
the repository nor in the diagnostic initramfs that is built into the kernel from a committed list.
The kernel unpacks its built-in initramfs and then unpacks the ramdisk named by ATAG_INITRD2 over the
same rootfs (init/initramfs.c, populate_rootfs). /init and busybox therefore stay those of the
built-in initramfs and this file only adds what is listed below. Both steps are rootfs_initcalls, so
they are done before bcmdhd (a late_initcall) looks for its files.

    /vendor/etc/wifi/bcmdhd_sta.bin   CONFIG_BCMDHD_FW_PATH. --fw stock: stock firmware_bcm4334.bin (6.20.177.32)
                                      --fw alt: linux-firmware brcmfmac4334-sdio.bin (6.10.0.0, for comparison)
    /vendor/etc/wifi/nvram_net.txt    CONFIG_BCMDHD_NVRAM_PATH. Stock bcm_cfg_bcm4334_classicna_7.ini unchanged
                                      (its macaddr line is the placeholder of the stock image, not the
                                      address of a phone)
    /bin/iw                           static iw from build-iw.sh (libnl with --disable-pthreads; with
                                      pthread locks iw never ends)
    /bin/wpa_supplicant               static wpa_supplicant 2.10 from build-wpa.sh (WPA/WPA2-PSK only)
    /bin/wscan, /bin/wjoin, /bin/wifi-udhcpc    shell scripts from initrd/ (scan verdict; join, DHCP, ping)
  only with --auto:
    /bin/mdev, /bin/wifi-auto         initrd/mdev-hook, initrd/wifi-auto. They take the place of the
                                      /bin/mdev that /init registers as the kernel's uevent helper; with
                                      q20wifi.auto on the command line, wscan runs once, 10 s after the
                                      first uevent. The "busybox --install -s /bin" of /init does not
                                      replace a /bin/mdev that is already there. The shell of /init runs
                                      applets directly without going through /bin (also "mdev -s"), so the
                                      uevent helper is the only place a ramdisk can hook into.

/bin/wifiinfo, /bin/wifiscan and the other commands that /init writes while it runs cannot be replaced
from this ramdisk (/init overwrites them), which is why the commands added here have other names.

Inputs (all git-ignored):
    local/firmware/stock/...                               from stage-wifi-firmware.sh (--firmware-dir)
    local/firmware/alt/linux-firmware/brcmfmac4334-sdio.bin   only for --fw alt; download it yourself
    tools/wifi-diagnostics/out/iw                          from build-iw.sh (--tools-dir)
    tools/wifi-diagnostics/out/wpa_supplicant              from build-wpa.sh
    tools/wifi-diagnostics/initrd/                         in the repository
Output (default): tools/wifi-diagnostics/out/wifi-initrd.cpio.gz and a .txt beside it (contents and
    sha256). With --fw alt the name is wifi-initrd-alt.cpio.gz; --auto appends -auto.

The same inputs give the same bytes (mtime 0, uid 0, zero time in the gzip header).
Use: name the output as "initrd_file" (with an "initrd" load address) in the boot-parameter JSON given
to kernel/msm8960/make-atags.py, and build the boot bundle from that. The result contains the stock
firmware: it is for your own phone and must not be committed or published.
"""
import argparse
import gzip
import hashlib
import io
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FIRMWARE_DIR = os.path.join(ROOT, 'local', 'firmware')
TOOLS_DIR = os.path.join(HERE, 'out')
STOCK_FW = ('stock/firmware_bcm4334.bin', '88b544951be2bbea9c50177ef8cb86480235301d1015e1e63ac14ddd4360b48a')
ALT_FW = ('alt/linux-firmware/brcmfmac4334-sdio.bin', '7b4eebe4d3bbc9a8bf3c2d55d9404cf0ed9cce3388b3d5708d2352d0af89eeb3')
# No checksum for the NVRAM: it is board calibration text, and stage-wifi-firmware.sh already compares it.
NVRAM = 'stock/bcm_cfg_bcm4334_classicna_7.ini'
IW = 'iw'
WPA = 'wpa_supplicant'
SCRIPTS = os.path.join(HERE, 'initrd')
# The boot bundle may be 12 MiB; this leaves room for the kernel (about 4 MiB) and a margin.
# A larger result means something that does not belong here got in.
MAX_BYTES = 4 << 20


def die(msg):
    sys.stderr.write('mk-wifi-initrd FAIL %s\n' % msg)
    sys.exit(1)


def read(base, rel, want=None):
    p = os.path.join(base, rel)
    if not os.path.isfile(p):
        die('%s not found' % p)
    with open(p, 'rb') as f:
        d = f.read()
    got = hashlib.sha256(d).hexdigest()
    if want and got != want:
        die('%s has an unexpected sha256 (%s)' % (p, got))
    return d, got


def entry(out, ino, name, mode, data=b''):
    """One newc entry. Every header field is eight hex digits."""
    n = name.encode() + b'\0'
    hdr = '070701' + ''.join('%08X' % v for v in (
        ino, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(n), 0))
    out.write(hdr.encode())
    out.write(n)
    out.write(b'\0' * (-(110 + len(n)) % 4))
    out.write(data)
    out.write(b'\0' * (-len(data) % 4))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--fw', choices=('stock', 'alt'), default='stock')
    ap.add_argument('--auto', action='store_true', help='add the /bin/mdev hook that runs wscan at boot (q20wifi.auto)')
    ap.add_argument('-o', '--output')
    ap.add_argument('--firmware-dir', default=FIRMWARE_DIR,
                    help='folder written by stage-wifi-firmware.sh (default: local/firmware)')
    ap.add_argument('--tools-dir', default=TOOLS_DIR,
                    help='folder with iw and wpa_supplicant (default: out/ beside this script)')
    a = ap.parse_args()
    if not os.path.isdir(a.firmware_dir):
        die('%s not found: run stage-wifi-firmware.sh first' % a.firmware_dir)
    out_path = a.output or os.path.join(TOOLS_DIR, 'wifi-initrd%s%s.cpio.gz' % (
        '' if a.fw == 'stock' else '-alt', '-auto' if a.auto else ''))
    if not out_path.endswith('.cpio.gz'):
        die('the output name must end in .cpio.gz')
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)

    fw_rel, fw_want = STOCK_FW if a.fw == 'stock' else ALT_FW
    fw, fw_sha = read(a.firmware_dir, fw_rel, fw_want)
    nv, nv_sha = read(a.firmware_dir, NVRAM)
    iw, iw_sha = read(a.tools_dir, IW)
    wpa, wpa_sha = read(a.tools_dir, WPA)
    for rel, d in ((IW, iw), (WPA, wpa)):
        if d[:4] != b'\x7fELF' or d[4] != 1 or d[18:20] != b'\x28\x00':
            die('%s is not a 32-bit ARM ELF' % os.path.join(a.tools_dir, rel))
    scripts = []
    names = [('wscan', 'wscan'), ('wjoin', 'wjoin'), ('wifi-udhcpc', 'wifi-udhcpc')]
    if a.auto:
        names += [('mdev', 'mdev-hook'), ('wifi-auto', 'wifi-auto')]
    for dst, src in names:
        sp = os.path.join(SCRIPTS, src)
        if not os.path.isfile(sp):
            die('%s not found' % sp)
        with open(sp, 'rb') as f:
            d = f.read()
        if not d.startswith(b'#!/bin/sh\n') or b'\r' in d:
            die('%s is not a /bin/sh script' % sp)
        scripts.append((dst, src, d, hashlib.sha256(d).hexdigest()))
    # The NVRAM must carry exactly one macaddr line, as the stock file does. The value is not looked at
    # or printed; the address a phone really uses comes from the kernel command line.
    macs = [l for l in nv.decode('latin-1').splitlines() if l.lower().startswith('macaddr=')]
    if len(macs) != 1:
        die('the NVRAM has %d macaddr lines, expected 1' % len(macs))

    files = [
        ('vendor', 0o040755, b''),
        ('vendor/etc', 0o040755, b''),
        ('vendor/etc/wifi', 0o040755, b''),
        ('vendor/etc/wifi/bcmdhd_sta.bin', 0o100644, fw),
        ('vendor/etc/wifi/nvram_net.txt', 0o100644, nv),
        ('bin', 0o040755, b''),
        ('bin/iw', 0o100755, iw),
        ('bin/wpa_supplicant', 0o100755, wpa),
    ] + [('bin/' + dst, 0o100755, d) for dst, _, d, _ in scripts]
    raw = io.BytesIO()
    for i, (name, mode, data) in enumerate(files):
        entry(raw, 300 + i, name, mode, data)
    entry(raw, 0, 'TRAILER!!!', 0)
    raw.write(b'\0' * (-raw.tell() % 512))
    buf = io.BytesIO()
    with gzip.GzipFile(filename='', mode='wb', fileobj=buf, compresslevel=9, mtime=0) as g:
        g.write(raw.getvalue())
    blob = buf.getvalue()
    if len(blob) > MAX_BYTES:
        die('the result is %d bytes (limit %d)' % (len(blob), MAX_BYTES))
    with open(out_path, 'wb') as f:
        f.write(blob)
    sha = hashlib.sha256(blob).hexdigest()
    lines = [
        'output=%s' % out_path,
        'size=%d' % len(blob),
        'sha256=%s' % sha,
        'cpio_size=%d' % raw.tell(),
        'fw=%s (%s, %d B, sha256 %s)' % (a.fw, fw_rel, len(fw), fw_sha),
        'nvram=%s (%d B, sha256 %s)' % (NVRAM, len(nv), nv_sha),
        'iw=%s (%d B, sha256 %s)' % (IW, len(iw), iw_sha),
        'wpa_supplicant=%s (%d B, sha256 %s)' % (WPA, len(wpa), wpa_sha),
    ] + ['/bin/%s=initrd/%s (%d B, sha256 %s)' % (dst, src, len(d), h) for dst, src, d, h in scripts]
    with open(out_path[:-len('.cpio.gz')] + '.txt', 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    print('mk-wifi-initrd OK')


if __name__ == '__main__':
    main()
