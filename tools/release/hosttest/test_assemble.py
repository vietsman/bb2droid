#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Host test of tools/release/assemble.py with tiny made-up inputs. Run by run.sh.

Nothing here is a real build output and nothing runs on a phone. The inputs are a few kilobytes
each: ELF headers for the BB10 programs, a zip for the app package, a 4 KiB "zImage" that has
only the header words the bundle tools read, a kernel build record that names the patch series
of this repository, a small cpio ramdisk, 64 KiB "ext4 images" that hold the ext4 magic number,
a few build.prop lines and the lines of the SELinux policy file that name the platform signer,
and Android build records (bb2droid-build.json) that describe those images. For the installation
on the internal storage: a stand-in emmc-map and q20-emmc-init (ELF headers), a ramdisk with the
eMMC fstab of the Android 11 tree, 1 MiB images (the internal storage takes whole MiB) of which
the eMMC vendor images hold the bytes of that fstab, and build records of the eMMC images.

The bundle is made by the real bb10/loader/make-boot-bundle.sh, which needs the payload template
(bb10/payload/out/payload.bin, from bb10/payload/build.sh). Without it the test stops with a
message and exit status 1.

No sleeps, no timeouts, nothing from the clock.
"""
import gzip
import hashlib
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
RELEASE = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(RELEASE))
sys.dont_write_bytecode = True
sys.path.insert(0, RELEASE)
import assemble  # noqa: E402  (puts installer/ and android/build on the path)
import flavour  # noqa: E402
from lib import emmc as emmclib  # noqa: E402
from lib import release as releaselib  # noqa: E402
from lib.transport import Refusal  # noqa: E402

PACKAGE_ID = 'testDev_bootchooserfixture0'
OWN_CERT = b'\x30\x82\x01\x00' + hashlib.shake_256(b'a certificate of our own').digest(256)
OWN_CERT_SHA256 = hashlib.sha256(OWN_CERT).hexdigest()
FILES = {'system.img': ['/system/app/OsuLogin/OsuLogin.apk', '/system/app/Prebuilt/Prebuilt.apk',
                        '/system/app/Settings/Settings.apk', '/system/app/Shell/Shell.apk', '/system/bin/sh'],
         'vendor.img': ['/vendor/bin/q20-boot.sh', '/vendor/etc/init/hw/init.classic.rc'],
         'ramdisk.img': ['/ramdisk/fstab.classic', '/ramdisk/init']}
W = {}
TREE_11 = 'devices/classic/android/device'
CARD_FSTAB = os.path.join(ROOT, 'devices', 'classic', 'android', 'device', 'rootdir', 'etc', 'fstab.classic')
EMMC_FSTAB = os.path.join(ROOT, TREE_11, 'rootdir', 'etc', 'fstab.classic.emmc')
MIB = 1 << 20


def contents(path):
    with open(path, 'rb') as source:
        return source.read()


def noise(label, size):
    return hashlib.shake_256(label.encode()).digest(size)


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as target:
        target.write(data)
    return path


def with_record(path, data):
    write(path, data)
    write(path + '.sha256', ('%s  %s\n' % (hashlib.sha256(data).hexdigest(), os.path.basename(path))).encode())
    return path


def arm_elf(label):
    head = bytearray(52)
    head[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHI', head, 16, 2, 40, 1)
    return bytes(head) + noise(label, 400)


def bar():
    data = io.BytesIO()
    with zipfile.ZipFile(data, 'w') as package:
        package.writestr(zipfile.ZipInfo('META-INF/MANIFEST.MF', (2000, 1, 1, 0, 0, 0)),
                         'Archive-Manifest-Version: 1.2\nPackage-Name: org.bb2droid.bootchooser\nPackage-Id: %s\n'
                         % PACKAGE_ID)
        package.writestr(zipfile.ZipInfo('native/boot-chooser', (2000, 1, 1, 0, 0, 0)), noise('app', 3000))
    return data.getvalue()


def zimage():
    """What kernel/msm8960/patch-crumb-addr.py and make-atags.py read of a zImage: the magic, the breadcrumb
    address block and the two constants of the trace window in the decompressor."""
    size, block, low, high = 0x1000, 0x220, 0xBFEFB000, 0xBFFF7000
    image = bytearray(noise('zImage', size))
    struct.pack_into('<5I', image, 0x24, 0x016F2818, 0, size, 0x42303251, block)
    for at in range(0x1A0, 0x220, 4):
        struct.pack_into('<I', image, at, 0xE1A00000)
    for index, value in enumerate((low & 0xFFFF, low >> 16, high & 0xFFFF, high >> 16)):
        struct.pack_into('<I', image, 0x1E4 + 4 * index,
                         (0xE3403000 if index % 2 else 0xE3003000) | ((value & 0xF000) << 4) | (value & 0xFFF))
    struct.pack_into('<4I', image, block, 0x50303251, 0xBFEFC000, 0xBFEFC000 ^ 0xFFFFFFFF, 0xBFEFC000)
    return bytes(image)


def kernel(folder, devmem=True, state=None, sha256=None, defconfig='q20_android_test_defconfig', more=(),
           firmware='a225_pm4.fw a225_pfp.fw'):
    image = zimage()
    write(os.path.join(folder, 'zImage'), image)
    write(os.path.join(folder, 'build-info.txt'), '\n'.join([
        'base_commit=%s' % assemble.pinned_base(ROOT), 'tree_state=%s' % (state or assemble.series_state(ROOT)),
        'phys_offset=0x90000000', 'kernelrelease=3.4.113-q20+', 'defconfig=%s' % defconfig, 'fragment=', 'gcc=4.9.3',
        'zImage_size=%d' % len(image), 'zImage_sha256=%s' % (sha256 or hashlib.sha256(image).hexdigest()),
        'sym__end=0xc0100000', 'zsym__end=0x00001400'] + list(more) + ['']).encode())
    write(os.path.join(folder, 'kernel.config'), '\n'.join([
        'CONFIG_PHYS_OFFSET=0x90000000', 'CONFIG_Q20_RAM_CONSOLE_PHYS=0xBFF3B000', 'CONFIG_Q20_RAM_CONSOLE_SIZE=0x40000',
        'CONFIG_Q20_BREADCRUMB=y', 'CONFIG_Q20_BREADCRUMB_PHYS=0xBFEFC000', 'CONFIG_Q20_TZ_WDT=y',
        # the options the switches of devices/classic/boot/*.json need (make-atags.py --kernel-config)
        ] + ['CONFIG_%s=y' % o for o in (
            'Q20_USB', 'Q20_STAY_AWAKE', 'Q20_TFT_WDT', 'Q20_WIFI', 'Q20_SD', 'Q20_FB', 'Q20_INPUT', 'Q20_SMP', 'Q20_GPU',
            'MSM_KGSL', 'KGSL_PER_PROCESS_PAGE_TABLE', 'Q20_CLK_MEASURE', 'Q20_USB_WATCH', 'Q20_BATT', 'Q20_VIB',
            'Q20_SENSORS', 'Q20_BT', 'Q20_EMMC')] + [
        # the test aids of the test configuration, and what the release configuration has instead
        'CONFIG_Q20_INPUT_LOG=y' if devmem else '# CONFIG_Q20_INPUT_LOG is not set',
        'CONFIG_Q20_TMPFS_USER_XATTR=y' if devmem else '# CONFIG_Q20_TMPFS_USER_XATTR is not set',
        '# CONFIG_SECURITY_DMESG_RESTRICT is not set' if devmem else 'CONFIG_SECURITY_DMESG_RESTRICT=y',
        'CONFIG_DEVMEM=y' if devmem else '# CONFIG_DEVMEM is not set',
        # the speaker card of the test configuration (q20_audio= and q20_audio_amp= of development.json)
        'CONFIG_Q20_AUDIO_PROBE=y' if devmem else '# CONFIG_Q20_AUDIO_PROBE is not set',
        'CONFIG_Q20_AUDIO_PLAY=y' if devmem else '# CONFIG_Q20_AUDIO_PLAY is not set',
        # the voice front end of the test configuration (q20_audio_voice=on of development.json)
        'CONFIG_SND_SOC_VOICE=y' if devmem else '# CONFIG_SND_SOC_VOICE is not set',
        # the other test aids development.json switches on (q20_idle=, q20_torch=, q20_cam=v4l2, q20_cpufreq=,
        # q20_dvfs=, q20_screenoff=, q20_charge=, q20_standby=, q20_modem=)
        'CONFIG_Q20_IDLE=y' if devmem else '# CONFIG_Q20_IDLE is not set',
        'CONFIG_Q20_TORCH=y' if devmem else '# CONFIG_Q20_TORCH is not set',
        'CONFIG_Q20_CAMERA_PROBE=y' if devmem else '# CONFIG_Q20_CAMERA_PROBE is not set',
        'CONFIG_Q20_CAMERA_CAPTURE=y' if devmem else '# CONFIG_Q20_CAMERA_CAPTURE is not set',
        'CONFIG_Q20_CPUFREQ_MUX=y' if devmem else '# CONFIG_Q20_CPUFREQ_MUX is not set',
        'CONFIG_Q20_DVFS=y' if devmem else '# CONFIG_Q20_DVFS is not set',
        'CONFIG_Q20_SCREENOFF=y' if devmem else '# CONFIG_Q20_SCREENOFF is not set',
        'CONFIG_Q20_CHARGE=y' if devmem else '# CONFIG_Q20_CHARGE is not set',
        'CONFIG_Q20_STANDBY=y' if devmem else '# CONFIG_Q20_STANDBY is not set',
        'CONFIG_Q20_MODEM=y' if devmem else '# CONFIG_Q20_MODEM is not set',
        'CONFIG_INITRAMFS_SOURCE="%s"' % ('/src/initramfs.list' if devmem else ''),
        # the GPU microcode both Android configurations build in
        'CONFIG_EXTRA_FIRMWARE="%s"' % firmware, '']).encode())
    return folder


def ramdisk(path, more=(), fstab=CARD_FSTAB):
    entries = [('debug_ramdisk', 0o040755, b''), ('dev', 0o040755, b''), ('fstab.classic', 0o100644, contents(fstab)),
               ('init', 0o100755, noise('init', 900)), ('proc', 0o040755, b''), ('sys', 0o040755, b'')]
    entries += [(name, 0o100644, b'') for name in more]
    archive = b''
    for number, (name, mode, body) in enumerate(entries + [('TRAILER!!!', 0, b'')]):
        encoded = name.encode() + b'\0'
        head = '070701' + ''.join('%08X' % value for value in (
            300 + number, mode, 0, 0, 1, 0, len(body), 0, 0, 0, 0, len(encoded), 0))
        archive += head.encode() + encoded
        archive += bytes(-len(archive) % 4) + body
        archive += bytes(-len(archive) % 4)
    packed = io.BytesIO()
    with gzip.GzipFile(fileobj=packed, mode='wb', mtime=0, filename='') as target:
        target.write(archive + bytes(-len(archive) % 512))
    return write(path, packed.getvalue())


def image(path, label, certificate=None, hwtest=False, properties=(), ext4=True, audio_hal=False, size=1 << 16, content=b''):
    """A stand-in image of size bytes; content (e.g. the bytes of a file of the image) is placed at 0x8000."""
    data = bytearray(noise(label, size))
    data[0x8000:0x8000 + len(content)] = content
    data[0x438:0x43A] = b'\x53\xef' if ext4 else b'\x3a\xff'
    text = b'\nro.build.type=userdebug\n' + b''.join(b'%s\n' % line.encode() for line in properties)
    if certificate:
        text += b'<policy>\n    <signer signature="' + certificate.hex().encode() + \
                b'" >\n      <seinfo value="platform" />\n    </signer>\n</policy>\n'
    if hwtest:
        text += b'\0Q20HwTest\0'
    if audio_hal:
        text += b'\0audio.primary.msm8960.so\0'
    data[0x2000:0x2000 + len(text)] = text
    return write(path, bytes(data))


def standard_boot_config(path, extra=(), source_name='default.json'):
    """default.json (or default-emmc.json) with the switches the standard flavour refuses taken out (as a release
    configuration would)."""
    with open(os.path.join(ROOT, 'devices', 'classic', 'boot', source_name), encoding='utf-8') as source:
        data = json.load(source)
    words = []
    for word in data['cmdline'].split():
        if word == 'androidboot.q20.logkmsg=1':
            continue
        if word.startswith('q20_touch=') or word.startswith('q20_tpad='):
            word = word.split('=')[0] + '=on'
        words.append('q20_wdt_max=7200' if word == 'q20_wdt_max=0' else word)
    data['cmdline'] = ' '.join(words + list(extra))
    return write(path, json.dumps(data, indent=2).encode())


def dev_boot_config(path, change, source_name='development.json'):
    """development.json (or another configuration) with its command line words passed through change(words) -> words."""
    with open(os.path.join(ROOT, 'devices', 'classic', 'boot', source_name), encoding='utf-8') as source:
        data = json.load(source)
    data['cmdline'] = ' '.join(change(data['cmdline'].split()))
    return write(path, json.dumps(data, indent=2).encode())


def build_record(path, flavour_name='standard', system='system-std.img', vendor='vendor-std.img',
                 ramdisk_name='ramdisk.img', change=None, tree=flavour.DEVICE_TREE):
    """A bb2droid-build.json for the named fixture images, as android/build/build.sh writes it from the device tree
    tree of the repository."""
    images = {}
    for role, name in (('system.img', system), ('vendor.img', vendor), ('ramdisk.img', ramdisk_name)):
        with open(os.path.join(W['in'], name), 'rb') as source:
            data = source.read()
        images[role] = {'sha256': hashlib.sha256(data).hexdigest(), 'size': len(data), 'files': list(FILES[role])}
    keys = 'vendor/bb2droid-keys'
    record = {
        'schema': 1, 'flavour': flavour_name, 'lunch': 'lineage_classic-userdebug',
        'targets': ['systemimage', 'vendorimage', 'ramdisk'],
        'switches': {'BB2DROID_FLAVOUR': flavour_name, 'BB2DROID_SIGNING_KEYS': keys},
        'signing': {'kind': 'folder', 'folder': keys, 'certificates': {'platform': OWN_CERT_SHA256},
                    'platform_cert_sha256': OWN_CERT_SHA256, 'aosp_test': False},
        'properties': {'ro.build.type': 'userdebug', 'ro.build.tags': 'dev-keys', 'ro.vendor.q20.flavour': flavour_name},
        'device_tree_sha256': flavour.tree_state(flavour.repository_tree_entries(ROOT, tree)),
        'images': images,
        'apk_certificates': {'Settings.apk': keys + '/platform.x509.pem', 'Shell.apk': keys + '/releasekey.x509.pem',
                             'OsuLogin.apk': 'packages/modules/Wifi/OsuLogin/certs/com.android.hotspot2.osulogin.x509.pem',
                             'Prebuilt.apk': 'PRESIGNED',
                             'CtsNotInstalled.apk': 'build/make/target/product/security/testkey.x509.pem'},
    }
    if change:
        change(record)
    return write(path, json.dumps(record, indent=1).encode())


def emmc_record(path, change=None, **arguments):
    """The build record of the Q20_STORAGE=emmc build of the Android 11 tree (standard fixtures)."""
    def changed(record):
        record['switches']['Q20_STORAGE'] = 'emmc'
        if change:
            change(record)
    values = dict(system='system-std-mib.img', vendor='vendor-emmc-std.img', ramdisk_name='ramdisk-emmc.img',
                  tree=TREE_11)
    values.update(arguments)
    return build_record(path, change=changed, **values)


def setUpModule():
    if not os.path.isfile(os.path.join(ROOT, 'bb10', 'payload', 'out', 'payload.bin')):
        sys.exit('release host test: bb10/payload/out/payload.bin is missing; run bb10/payload/build.sh first')
    W['work'] = work = tempfile.mkdtemp(prefix='b2d-release-')
    inputs = os.path.join(work, 'in')
    for role in assemble.TOOLS:
        with_record(os.path.join(inputs, role), arm_elf(role))
    with_record(os.path.join(inputs, 'libslog2.so.1'), arm_elf('hook'))
    with_record(os.path.join(inputs, 'boot-chooser.bar'), bar())
    write(os.path.join(inputs, 'boot-chooser.sh'), b'#!/bin/sh\n# stand-in\nexit 0\n')
    write(os.path.join(inputs, 'start.sh'), b'#!/bin/sh\n# stand-in\nexit 0\n')
    write(os.path.join(inputs, 'settings.example'), b'default=android\nauto=0\narmed=0\npmem=bfefb000\npark=bff7b000\n')
    kernel(os.path.join(inputs, 'kernel-test'))
    kernel(os.path.join(inputs, 'kernel-plain'), devmem=False, defconfig='q20_android_daily_defconfig')
    ramdisk(os.path.join(inputs, 'ramdisk.img'))
    ramdisk(os.path.join(inputs, 'ramdisk-debug.img'), more=('force_debuggable',))
    image(os.path.join(inputs, 'system.img'), 'system', certificate=OWN_CERT)
    image(os.path.join(inputs, 'system-nocert.img'), 'system')
    image(os.path.join(inputs, 'vendor.img'), 'vendor')
    image(os.path.join(inputs, 'vendor-hwtest.img'), 'vendor', hwtest=True,
          properties=['ro.vendor.q20.flavour=standard'])
    image(os.path.join(inputs, 'vendor-sparse.img'), 'vendor-std', properties=['ro.vendor.q20.flavour=standard'],
          ext4=False)
    image(os.path.join(inputs, 'system-std.img'), 'system-std', certificate=OWN_CERT, properties=['ro.build.tags=dev-keys'])
    image(os.path.join(inputs, 'system-test-keys.img'), 'system-std', certificate=OWN_CERT,
          properties=['ro.build.tags=test-keys'])
    image(os.path.join(inputs, 'vendor-std.img'), 'vendor-std', properties=['ro.vendor.q20.flavour=standard'])
    image(os.path.join(inputs, 'vendor-dev.img'), 'vendor-dev', properties=['ro.vendor.q20.flavour=dev'])
    image(os.path.join(inputs, 'vendor-bt.img'), 'vendor-bt', properties=['ro.vendor.q20.bluetooth=1'])
    dev_boot_config(os.path.join(inputs, 'dev-no-bt.json'), lambda words: [w for w in words if not w.startswith('q20_bt=')])
    # The development line is close to the kernel's 1024 bytes with q20_park=: a variant that adds a word or lengthens one
    # makes room by leaving out ignore_loglevel, which no rule looks at, so that what is tested is not the length.
    dev_boot_config(os.path.join(inputs, 'dev-bt-off-last.json'),
                    lambda words: [w for w in words if w != 'ignore_loglevel'] + ['q20_bt=off'])
    dev_boot_config(os.path.join(inputs, 'dev-bt-options.json'),
                    lambda words: [w for w in words if not w.startswith('q20_bt=') and w != 'ignore_loglevel']
                    + ['q20_bt=on,wake=high'])
    image(os.path.join(inputs, 'vendor-audio.img'), 'vendor-audio', audio_hal=True)
    image(os.path.join(inputs, 'vendor-std-audio.img'), 'vendor-std-audio', audio_hal=True,
          properties=['ro.vendor.q20.flavour=standard'])
    # q20_audio_voice=on goes with q20_audio=play (make-atags.py refuses it otherwise), so the variants without
    # the speaker card leave it out too.
    dev_boot_config(os.path.join(inputs, 'dev-no-audio.json'),
                    lambda words: [w for w in words if not w.startswith('q20_audio=') and not w.startswith('q20_audio_amp=')
                                   and not w.startswith('q20_audio_voice=')])
    dev_boot_config(os.path.join(inputs, 'dev-audio-dsp-last.json'),
                    lambda words: [w for w in words if w != 'ignore_loglevel' and not w.startswith('q20_audio_voice=')]
                    + ['q20_audio=dsp'])
    dev_boot_config(os.path.join(inputs, 'dev-no-audio-amp.json'),
                    lambda words: [w for w in words if not w.startswith('q20_audio_amp=')])
    dev_boot_config(os.path.join(inputs, 'dev-audio-plain.json'),
                    lambda words: [w for w in words if not w.startswith('q20_audio=') and not w.startswith('q20_audio_amp=')]
                    + ['q20_audio=play', 'q20_audio_amp=pm:18,low'])
    write(os.path.join(inputs, 'own.der'), OWN_CERT)
    write(os.path.join(inputs, 'other.der'), b'\x30\x82\x01\x00' + noise('another certificate', 256))
    W['in'] = inputs
    W['count'] = 0
    standard_boot_config(os.path.join(inputs, 'standard-boot.json'))
    build_record(os.path.join(inputs, 'record-standard.json'))
    # the installation on the internal storage
    with_record(os.path.join(inputs, 'emmc-map'), arm_elf('emmc-map'))
    with_record(os.path.join(inputs, 'q20-emmc-init'), arm_elf('emmc-init'))
    ramdisk(os.path.join(inputs, 'ramdisk-emmc.img'), fstab=EMMC_FSTAB)
    fstab = contents(EMMC_FSTAB)
    image(os.path.join(inputs, 'system-mib.img'), 'system', certificate=OWN_CERT, size=MIB)
    image(os.path.join(inputs, 'system-std-mib.img'), 'system-std', certificate=OWN_CERT,
          properties=['ro.build.tags=dev-keys'], size=MIB)
    image(os.path.join(inputs, 'vendor-emmc.img'), 'vendor-emmc', size=MIB, content=fstab)
    image(os.path.join(inputs, 'vendor-emmc-std.img'), 'vendor-emmc-std', properties=['ro.vendor.q20.flavour=standard'],
          size=MIB, content=fstab)
    image(os.path.join(inputs, 'vendor-emmc-dev.img'), 'vendor-emmc-dev', properties=['ro.vendor.q20.flavour=dev'],
          size=MIB, content=fstab)
    image(os.path.join(inputs, 'vendor-emmc-bt.img'), 'vendor-emmc-bt', properties=['ro.vendor.q20.bluetooth=1'],
          size=MIB, content=fstab)
    image(os.path.join(inputs, 'vendor-emmc-nofstab.img'), 'vendor-emmc-nofstab', size=MIB)
    image(os.path.join(inputs, 'vendor-emmc-odd.img'), 'vendor-emmc-odd', size=MIB + 4096, content=fstab)
    image(os.path.join(inputs, 'vendor-emmc-sparse.img'), 'vendor-emmc-sparse', size=MIB, content=fstab, ext4=False)
    image(os.path.join(inputs, 'vendor-card-emmc-fstab.img'), 'vendor-card', content=fstab)
    standard_boot_config(os.path.join(inputs, 'standard-emmc-boot.json'), source_name='default-emmc.json')
    build_record(os.path.join(inputs, 'record-standard-11.json'), system='system-std-mib.img', tree=TREE_11)
    emmc_record(os.path.join(inputs, 'record-emmc-standard.json'))


def tearDownModule():
    shutil.rmtree(W['work'], ignore_errors=True)


def run(flavour, version='0.1.0-test', out=None, replace=None, more=(), environment=None, program=None,
        record='default', boot='default', emmc=False, emmc_record='default', emmc_boot='default', tree='default'):
    """Runs assemble.py. Returns (exit status, output, folder).

    A standard run gets the standard fixtures (images, boot configuration, build record) unless
    record or boot say otherwise (None leaves the option out). With emmc the run also gets the
    files of the installation on the internal storage, the Android 11 tree, 1 MiB system images and,
    for standard, the eMMC boot configuration and build record (emmc_record, emmc_boot and tree
    say otherwise)."""
    inputs = W['in']
    W['count'] += 1
    out = out or os.path.join(W['work'], 'out-%d' % W['count'])
    standard = flavour == 'standard'
    values = {'kernel': 'kernel-plain' if standard else 'kernel-test', 'ramdisk': 'ramdisk.img',
              'system': 'system-std.img' if standard else 'system.img',
              'vendor': 'vendor-std.img' if standard else 'vendor.img'}
    roles = {'sha256-file': 'sha256-file', 'handoff-loader': 'handoff-loader', 'pmem-object': 'pmem-object',
             'tzwdt-state': 'tzwdt-state', 'physmem-read': 'physmem-read', 'boot-chooser.bar': 'boot-chooser.bar',
             'autostart-hook': 'libslog2.so.1', 'boot-chooser.sh': 'boot-chooser.sh', 'start.sh': 'start.sh',
             'settings.example': 'settings.example'}
    if emmc:
        values.update({'system': 'system-std-mib.img' if standard else 'system-mib.img',
                       'emmc-ramdisk': 'ramdisk-emmc.img',
                       'emmc-vendor': 'vendor-emmc-std.img' if standard else 'vendor-emmc.img'})
        roles.update({'emmc-map': 'emmc-map', 'emmc-init': 'q20-emmc-init'})
    if record == 'default':
        record = os.path.join(inputs, 'record-standard-11.json' if emmc else 'record-standard.json') \
            if standard else None
    if boot == 'default':
        boot = os.path.join(inputs, 'standard-boot.json') if standard else None
    if emmc_record == 'default':
        emmc_record = os.path.join(inputs, 'record-emmc-standard.json') if standard and emmc else None
    if emmc_boot == 'default':
        emmc_boot = os.path.join(inputs, 'standard-emmc-boot.json') if standard and emmc else None
    if tree == 'default':
        tree = 'android' if emmc else None
    more = list(more) + (['--build-record', record] if record else []) + (['--boot-config', boot] if boot else [])
    more += (['--emmc-build-record', emmc_record] if emmc_record else []) + \
        (['--emmc-boot-config', emmc_boot] if emmc_boot else []) + (['--device-tree', tree] if tree else [])
    for key, value in (replace or {}).items():
        (values if key in values else roles)[key] = value
    arguments = [sys.executable, '-B'] + (program or [os.path.join(RELEASE, 'assemble.py')])
    arguments += ['--flavour', flavour, '--version', version, '--out', out,
                  '--work', os.path.join(W['work'], 'work-%d' % W['count'])]
    for key, value in values.items():
        arguments += ['--' + key, os.path.join(inputs, value)]
    for role, value in roles.items():
        arguments += ['--input', '%s=%s' % (role, os.path.join(inputs, value))]
    done = subprocess.run(arguments + list(more), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          env=dict(os.environ, **(environment or {})))
    return done.returncode, done.stdout.decode('utf-8', 'replace'), out


def folder_bytes(folder):
    content = {}
    for name in sorted(os.listdir(folder)):
        with open(os.path.join(folder, name), 'rb') as data:
            content[name] = data.read()
    return content


class Accepted(unittest.TestCase):
    def test_dev(self):
        status, output, out = run('dev')
        self.assertEqual(status, 0, output)
        chosen = releaselib.Release(out, 'dev')
        self.assertEqual(chosen.verify(lambda text: None), 13)
        self.assertFalse(chosen.has_emmc())
        self.assertEqual(chosen.cert, hashlib.sha256(OWN_CERT).hexdigest())
        self.assertEqual(chosen.assets['boot-chooser.bar']['package_id'], PACKAGE_ID)
        with self.assertRaises(Refusal):
            releaselib.Release(out, 'standard')
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('usb_root_shell=1', 'ramdisk_debug=1', 'kernel_devmem=1', 'android_build_type=userdebug',
                     'platform_cert_is_aosp_test=0', 'source_date_epoch=not set', 'build_record=none',
                     'image_ro.vendor.q20.flavour=not found', 'bluetooth_hal=0', 'command_line_q20_bt=on',
                     'audio_hal_caf=0', 'command_line_q20_audio=play,pll4vote,rebootbus,adoptsat',
                     'command_line_q20_audio_amp=pm:18'):
            self.assertIn(line + '\n', info)
        self.assertIn('NOTE: no build record', output)
        self.assertNotIn(W['work'], info)
        self.assertNotIn(W['work'].encode(), folder_bytes(out)['release.json'])
        self.assertIn('LICENSE.qcom', os.listdir(out))
        self.assertIn('open to anyone with a USB cable', output)

    def test_standard(self):
        status, output, out = run('standard', version='1.2.3')
        self.assertEqual(status, 0, output)
        self.assertEqual(releaselib.Release(out, 'standard').verify(lambda text: None), 13)
        with self.assertRaises(Refusal):
            releaselib.Release(out, 'dev')
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('usb_root_shell=0', 'ramdisk_debug=0', 'kernel_devmem=0', 'hwtest_app_in_images=0',
                     'image_ro.vendor.q20.flavour=standard', 'android_build_tags=dev-keys',
                     'build_record_signing=folder vendor/bb2droid-keys', 'device_tree_matches_repository=1',
                     'apps=4', 'apps_signed_with_aosp_test_keys=0',
                     'apps_signed_with_keys_of_their_own_source=OsuLogin.apk', 'not_for_publication=none',
                     'kernel_builtin_firmware=a225_pm4.fw a225_pfp.fw'):
            self.assertIn(line + '\n', info)
        # The release kernel has the two linux-firmware microcode files built in: their licence texts go along.
        self.assertIn('LICENSE.qcom', os.listdir(out))
        self.assertIn('NOTICE.qcom', os.listdir(out))
        self.assertNotIn('a225p5_pm4.fw', output)
        self.assertIn('NOTE: 1 app(s) are signed with keys kept in their own source folder', output)
        # The bundle carries the ramdisk unchanged apart from file times: no debug file.
        with open(os.path.join(W['in'], 'ramdisk.img'), 'rb') as source:
            self.assertEqual(sorted(assemble.cpio_names(source.read())),
                             sorted(assemble.cpio_names(open(os.path.join(W['work'], 'work-%d' % W['count'],
                                                                        'ramdisk.img'), 'rb').read())))

    def test_standard_with_the_hardware_test_app(self):
        """Every image carries the hardware test app, signed with the build's default key."""
        app = '/vendor/app/Q20HwTest/Q20HwTest.apk'
        record = build_record(os.path.join(W['in'], 'record-standard-hwtest.json'), vendor='vendor-hwtest.img',
                              change=lambda r: (r['images']['vendor.img']['files'].append(app),
                                                r['apk_certificates'].update(
                                                    {'Q20HwTest.apk': 'vendor/bb2droid-keys/releasekey.x509.pem'})))
        status, output, out = run('standard', replace={'vendor': 'vendor-hwtest.img'}, record=record)
        self.assertEqual(status, 0, output)
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('hwtest_app_in_images=1', 'apps=5', 'apps_signed_with_aosp_test_keys=0'):
            self.assertIn(line + '\n', info)

    def test_dev_with_a_build_record(self):
        record = build_record(os.path.join(W['in'], 'record-dev.json'), 'dev', system='system.img', vendor='vendor-dev.img',
                              change=lambda r: (r['signing'].update(kind='aosp-test', aosp_test=True,
                                                                    folder='vendor/bb2droid-aosp-test-keys'),
                                                r['images']['vendor.img']['files'].append('/vendor/etc/wifi/nvram_net.txt')))
        status, output, out = run('dev', replace={'vendor': 'vendor-dev.img'}, record=record)
        self.assertEqual(status, 0, output)
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('image_ro.vendor.q20.flavour=dev', 'build_record_signing=aosp-test vendor/bb2droid-aosp-test-keys',
                     'not_for_publication=Wi-Fi calibration file taken from a BB10 image'):
            self.assertIn(line + '\n', info)
        self.assertIn('must not be published', output)

    def test_dev_kernel_microcode(self):
        """A dev kernel built with a fragment may hold a225p5_pm4.fw (a NOTE: not for publication) or no microcode
        (then no licence texts go along)."""
        kernel(os.path.join(W['in'], 'kernel-p5'), firmware='a225_pm4.fw a225_pfp.fw a225p5_pm4.fw')
        status, output, out = run('dev', replace={'kernel': 'kernel-p5'})
        self.assertEqual(status, 0, output)
        self.assertIn('NOTE: the kernel holds a225p5_pm4.fw', output)
        self.assertIn('Do not publish this folder', output)
        self.assertIn('kernel_builtin_firmware=a225_pm4.fw a225_pfp.fw a225p5_pm4.fw\n',
                      folder_bytes(out)['release-info.txt'].decode())
        kernel(os.path.join(W['in'], 'kernel-no-fw'), firmware='')
        status, output, out = run('dev', replace={'kernel': 'kernel-no-fw'})
        self.assertEqual(status, 0, output)
        self.assertNotIn('LICENSE.qcom', os.listdir(out))
        self.assertNotIn('NOTICE.qcom', os.listdir(out))
        self.assertIn('kernel_builtin_firmware=none\n', folder_bytes(out)['release-info.txt'].decode())
        self.assertNotIn('a225p5_pm4.fw', output)

    def test_bluetooth_hal_with_its_kernel_switch(self):
        for boot, switch in ((None, 'on'), (os.path.join(W['in'], 'dev-bt-options.json'), 'on,wake=high')):
            status, output, out = run('dev', replace={'vendor': 'vendor-bt.img'}, boot=boot)
            self.assertEqual(status, 0, output)
            info = folder_bytes(out)['release-info.txt'].decode()
            for line in ('bluetooth_hal=1', 'command_line_q20_bt=' + switch):
                self.assertIn(line + '\n', info)
        # Without the HAL the switch is not required.
        status, output, out = run('dev', boot=os.path.join(W['in'], 'dev-no-bt.json'))
        self.assertEqual(status, 0, output)
        self.assertIn('command_line_q20_bt=off\n', folder_bytes(out)['release-info.txt'].decode())

    def test_audio_hal_with_its_kernel_switches(self):
        for boot, switch, amp in ((None, 'play,pll4vote,rebootbus,adoptsat', 'pm:18'),
                                  (os.path.join(W['in'], 'dev-audio-plain.json'), 'play', 'pm:18,low')):
            status, output, out = run('dev', replace={'vendor': 'vendor-audio.img'}, boot=boot)
            self.assertEqual(status, 0, output)
            info = folder_bytes(out)['release-info.txt'].decode()
            for line in ('audio_hal_caf=1', 'command_line_q20_audio=' + switch, 'command_line_q20_audio_amp=' + amp):
                self.assertIn(line + '\n', info)
        # Without the CAF HAL (the stub) the switches are not required.
        status, output, out = run('dev', boot=os.path.join(W['in'], 'dev-no-audio.json'))
        self.assertEqual(status, 0, output)
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('audio_hal_caf=0', 'command_line_q20_audio=off', 'command_line_q20_audio_amp=none'):
            self.assertIn(line + '\n', info)

    def test_same_inputs_same_bytes(self):
        first = run('dev', environment={'SOURCE_DATE_EPOCH': '1700000000'})
        second = run('dev', environment={'SOURCE_DATE_EPOCH': '1700000000'})
        self.assertEqual((first[0], second[0]), (0, 0), first[1] + second[1])
        self.assertEqual(folder_bytes(first[2]), folder_bytes(second[2]))
        self.assertEqual({int(os.path.getmtime(os.path.join(first[2], name))) for name in os.listdir(first[2])},
                         {1700000000})
        third = run('dev', version='0.1.1-test')
        self.assertNotEqual(folder_bytes(first[2])['boot.bundle'], folder_bytes(third[2])['boot.bundle'])

    def test_packed_images_and_options(self):
        status, output, out = run('dev', more=['--xz', '--without-autostart-hook',
                                               '--platform-cert', os.path.join(W['in'], 'own.der')])
        self.assertEqual(status, 0, output)
        chosen = releaselib.Release(out, 'dev')
        self.assertEqual(chosen.verify(lambda text: None), 12)
        self.assertNotIn('autostart-hook', chosen.assets)
        with open(os.path.join(W['in'], 'system.img'), 'rb') as source:
            raw = source.read()
        self.assertEqual(chosen.assets['system.img']['unpacked_sha256'], hashlib.sha256(raw).hexdigest())
        with open(chosen.image('system.img', os.path.join(W['work'], 'cache'), lambda text: None), 'rb') as unpacked:
            self.assertEqual(unpacked.read(), raw)

    def test_certificate_from_option_when_the_image_names_none(self):
        status, output, out = run('dev', replace={'system': 'system-nocert.img'},
                                  more=['--platform-cert', os.path.join(W['in'], 'own.der')])
        self.assertEqual(status, 0, output)
        self.assertEqual(releaselib.Release(out, 'dev').cert, hashlib.sha256(OWN_CERT).hexdigest())

    # ---- the Android 11 tree and the installation on the internal storage
    def emmc_ramdisk(self, number):
        """The entries of the eMMC ramdisk run number made (work-<number>/emmc/ramdisk.img)."""
        made = contents(os.path.join(W['work'], 'work-%d' % number, 'emmc', 'ramdisk.img'))
        return made, assemble.emmc_ramdisk_entries(made)

    def test_android_11(self):
        status, output, out = run('standard', tree='android', replace={'system': 'system-std-mib.img'},
                                  record=os.path.join(W['in'], 'record-standard-11.json'))
        self.assertEqual(status, 0, output)
        chosen = releaselib.Release(out, 'standard')
        self.assertEqual(chosen.verify(lambda text: None), 13)
        self.assertFalse(chosen.has_emmc())
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('device_tree_matches_repository=1', 'build_record_switches='
                     'BB2DROID_FLAVOUR=standard BB2DROID_SIGNING_KEYS=vendor/bb2droid-keys'):
            self.assertIn(line + '\n', info)
        self.assertNotIn('emmc', info)

    def test_dev_emmc(self):
        status, output, out = run('dev', emmc=True)
        self.assertEqual(status, 0, output)
        number = W['count']
        chosen = releaselib.Release(out, 'dev')
        self.assertEqual(chosen.verify(lambda text: None), 16)
        self.assertTrue(chosen.has_emmc())
        self.assertEqual(chosen.data('emmc-map'), contents(os.path.join(W['in'], 'emmc-map')))
        self.assertEqual(chosen.data('vendor-emmc.img'), contents(os.path.join(W['in'], 'vendor-emmc.img')))
        # The eMMC ramdisk: the build's files in the gzip archive with emmc-init as /init, then the empty map slot.
        made, (files, second) = self.emmc_ramdisk(number)
        self.assertEqual(files['init'], contents(os.path.join(W['in'], 'q20-emmc-init')))
        self.assertEqual(files['init.android'], noise('init', 900))
        self.assertEqual(files['fstab.classic'], contents(EMMC_FSTAB))
        self.assertIn('force_debuggable', files)
        self.assertEqual(second, [('emmc.map', emmclib.MAP_SLOT_LINE +
                                   bytes(emmclib.MAP_SLOT_BYTES - len(emmclib.MAP_SLOT_LINE)))])
        # The installer can put a phone's map into the bundle; only the slot and the checksums change.
        bundle = chosen.data('boot-emmc.bundle')
        self.assertIn(made, bundle)
        text = b'BB2DROID-EMMC-MAP 1\ndevice /dev/emmc/user0 offset 2883584 size 27652096\ncrc32 00000000\n'
        filled = emmclib.fill_slot(bundle, text)
        self.assertEqual(len(filled), len(bundle))
        self.assertLess(sum(1 for a, b in zip(filled, bundle) if a != b), len(text) + 8)
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('emmc_usb_root_shell=1', 'emmc_ramdisk_debug=1', 'emmc_build_record=none',
                     'emmc_bluetooth_hal=0', 'emmc_command_line_q20_bt=on',
                     'emmc_init_sha256=%s' % hashlib.sha256(files['init']).hexdigest(),
                     'emmc_ramdisk_sha256=%s size=%d' % (hashlib.sha256(made).hexdigest(), len(made)),
                     'emmc_boot_config=development-emmc.json sha256=%s' % hashlib.sha256(contents(os.path.join(
                         ROOT, 'devices', 'classic', 'boot', 'development-emmc.json'))).hexdigest()):
            self.assertIn(line + '\n', info)
        words = [line for line in info.splitlines() if line.startswith('emmc_command_line=')][0].split()
        for word in ('q20_emmc=rw', 'q20_sd=off', 'androidboot.q20.usb=acm', 'q20_park=0xbff7b000'):
            self.assertIn(word, words)
        self.assertIn('NOTE: no build record of the eMMC images', output)
        self.assertIn('open to anyone with a USB cable', output)

    def test_emmc_files_leave_the_others_as_they_are(self):
        """The same inputs without the eMMC options give the same files, less the three of the internal storage."""
        status, output, with_emmc = run('dev', emmc=True)
        self.assertEqual(status, 0, output)
        status, output, without = run('dev', tree='android', replace={'system': 'system-mib.img'})
        self.assertEqual(status, 0, output)
        self.assertFalse(releaselib.Release(without, 'dev').has_emmc())
        first, second = folder_bytes(with_emmc), folder_bytes(without)
        self.assertEqual(sorted(set(first) - set(second)), ['boot-emmc.bundle', 'emmc-map', 'vendor-emmc.img'])
        for name in second:
            if name not in ('release.json', 'release-info.txt'):
                self.assertEqual(first[name], second[name], name)
        assets = json.loads(first['release.json'])['assets']
        self.assertEqual(assets[:-3], json.loads(second['release.json'])['assets'])
        self.assertEqual([asset['role'] for asset in assets[-3:]], ['emmc-map', 'boot-emmc.bundle', 'vendor-emmc.img'])
        self.assertTrue(first['release-info.txt'].startswith(second['release-info.txt']))

    def test_emmc_same_inputs_same_bytes(self):
        first = run('dev', emmc=True, environment={'SOURCE_DATE_EPOCH': '1700000000'})
        second = run('dev', emmc=True, environment={'SOURCE_DATE_EPOCH': '1700000000'})
        self.assertEqual((first[0], second[0]), (0, 0), first[1] + second[1])
        self.assertEqual(folder_bytes(first[2]), folder_bytes(second[2]))

    def test_standard_emmc(self):
        status, output, out = run('standard', emmc=True, version='1.2.3', more=['--xz'])
        self.assertEqual(status, 0, output)
        number = W['count']
        chosen = releaselib.Release(out, 'standard')
        self.assertEqual(chosen.verify(lambda text: None), 16)
        self.assertTrue(chosen.has_emmc())
        with self.assertRaises(Refusal):
            releaselib.Release(out, 'dev')
        self.assertEqual(chosen.assets['vendor-emmc.img']['packed'], 'xz')
        with open(chosen.image('vendor-emmc.img', os.path.join(W['work'], 'cache'), lambda text: None), 'rb') as raw:
            self.assertEqual(raw.read(), contents(os.path.join(W['in'], 'vendor-emmc-std.img')))
        made, (files, second) = self.emmc_ramdisk(number)
        self.assertFalse(set(files) & set(assemble.DEBUG_RAMDISK_FILES))
        self.assertEqual(files['init'], contents(os.path.join(W['in'], 'q20-emmc-init')))
        self.assertEqual([name for name, _body in second], ['emmc.map'])
        self.assertIn(made, chosen.data('boot-emmc.bundle'))
        emmclib.fill_slot(chosen.data('boot-emmc.bundle'), assemble.SAMPLE_MAP)
        info = folder_bytes(out)['release-info.txt'].decode()
        for line in ('emmc_usb_root_shell=0', 'emmc_ramdisk_debug=0', 'device_tree_matches_repository=1',
                     'emmc_device_tree_matches_repository=1', 'emmc_apps=4', 'emmc_not_for_publication=none',
                     'emmc_build_record_switches=BB2DROID_FLAVOUR=standard BB2DROID_SIGNING_KEYS=vendor/bb2droid-keys '
                     'Q20_STORAGE=emmc', 'image_ro.vendor.q20.flavour=standard'):
            self.assertIn(line + '\n', info)
        self.assertNotIn('open to anyone with a USB cable', output)

    def test_standard_emmc_record_of_vendor_and_ramdisk_only(self):
        """The eMMC build may make only vendor.img and the ramdisk; then its record installs no app."""
        record = emmc_record(os.path.join(W['in'], 'records', 'emmc-two-images.json'),
                             change=lambda r: r['images'].pop('system.img'))
        status, output, out = run('standard', emmc=True, emmc_record=record)
        self.assertEqual(status, 0, output)
        self.assertIn('emmc_apps=0\n', folder_bytes(out)['release-info.txt'].decode())


class Refused(unittest.TestCase):
    def refused(self, why, flavour, **arguments):
        status, output, out = run(flavour, **arguments)
        self.assertEqual(status, 3, output)
        self.assertIn(why, output)
        self.assertFalse(os.path.lexists(out), 'a refused release left a folder')
        self.assertFalse(os.path.lexists(out + '.part'), 'a refused release left a partial folder')

    # ---- the device tree and the installation on the internal storage
    def test_emmc_options_go_together(self):
        inputs = W['in']
        self.refused('needs both --emmc-ramdisk and --emmc-vendor', 'dev', tree='android',
                     more=['--emmc-ramdisk', os.path.join(inputs, 'ramdisk-emmc.img')])
        self.refused('needs both --emmc-ramdisk and --emmc-vendor', 'dev', tree='android',
                     more=['--emmc-vendor', os.path.join(inputs, 'vendor-emmc.img')])
        self.refused('go with --emmc-ramdisk', 'standard', more=['--emmc-build-record',
                                                                 os.path.join(inputs, 'record-emmc-standard.json')])
        self.refused('go with --emmc-ramdisk', 'dev', more=['--emmc-boot-config', os.path.join(
            ROOT, 'devices', 'classic', 'boot', 'development-emmc.json')])
        self.refused('--input emmc-map goes with', 'dev', more=['--input', 'emmc-map=' + os.path.join(inputs, 'emmc-map')])

    def test_emmc_ramdisk_fstab(self):
        self.refused('/fstab.classic in the ramdisk differs from', 'dev', emmc=True,
                     replace={'emmc-ramdisk': 'ramdisk.img'})
        self.refused('/fstab.classic in the ramdisk differs from', 'dev', emmc=True,
                     replace={'ramdisk': 'ramdisk-emmc.img'})

    def test_emmc_images(self):
        self.refused('vendor-emmc.img does not hold %s/rootdir/etc/fstab.classic.emmc' % TREE_11, 'dev', emmc=True,
                     replace={'emmc-vendor': 'vendor-emmc-nofstab.img'})
        self.refused('vendor.img holds the eMMC fstab', 'dev', emmc=True,
                     replace={'vendor': 'vendor-card-emmc-fstab.img'})
        self.refused('vendor-emmc.img is %d bytes, not a whole number of MiB' % (MIB + 4096), 'dev', emmc=True,
                     replace={'emmc-vendor': 'vendor-emmc-odd.img'})
        self.refused('system.img is 65536 bytes, not a whole number of MiB', 'dev', emmc=True,
                     replace={'system': 'system.img'})
        self.refused('vendor-emmc.img is not a raw ext4 image: the installer', 'dev', emmc=True,
                     replace={'emmc-vendor': 'vendor-emmc-sparse.img'})
        self.refused('vendor-emmc.img is not a raw ext4 image, so its bytes', 'standard', emmc=True,
                     replace={'emmc-vendor': 'vendor-emmc-sparse.img'})
        self.refused('built as another flavour', 'standard', emmc=True, replace={'emmc-vendor': 'vendor-emmc-dev.img'})
        self.refused('is missing', 'dev', emmc=True, replace={'emmc-vendor': 'no-such-file'})

    def test_emmc_boot_configuration(self):
        boot = os.path.join(ROOT, 'devices', 'classic', 'boot')
        self.refused('has q20_emmc=off instead of q20_emmc=rw', 'dev', emmc=True, emmc_boot=dev_boot_config(
            os.path.join(W['in'], 'boot', 'emmc-off.json'), lambda words: ['q20_emmc=off' if w == 'q20_emmc=rw' else w for w in words], 'development-emmc.json'))
        self.refused('has no q20_emmc= instead of q20_emmc=rw', 'dev', emmc=True,
                     emmc_boot=os.path.join(boot, 'development.json'))
        self.refused('has q20_sd=rw: an eMMC boot configuration has q20_sd=off', 'dev', emmc=True,
                     emmc_boot=dev_boot_config(os.path.join(W['in'], 'boot', 'emmc-sd.json'),
                                               lambda words: ['q20_sd=rw' if w == 'q20_sd=off' else w for w in words], 'development-emmc.json'))
        self.refused('androidboot.q20.logkmsg=1', 'standard', emmc=True, emmc_boot=os.path.join(boot, 'default-emmc.json'))
        self.refused('androidboot.q20.usb=acm', 'standard', emmc=True,
                     emmc_boot=os.path.join(boot, 'development-emmc.json'))
        self.refused('the command line in the eMMC bundle has no q20_bt= instead of q20_bt=on', 'dev', emmc=True,
                     replace={'emmc-vendor': 'vendor-emmc-bt.img'}, emmc_boot=dev_boot_config(
                         os.path.join(W['in'], 'boot', 'emmc-no-bt.json'),
                         lambda words: [w for w in words if not w.startswith('q20_bt=')], 'development-emmc.json'))

    def test_emmc_programs(self):
        changed = os.path.join(W['in'], 'changed', 'emmc-map')
        write(changed, arm_elf('emmc-map') + b'x')
        shutil.copyfile(os.path.join(W['in'], 'emmc-map.sha256'), changed + '.sha256')
        self.refused('emmc-map differs from the record', 'dev', emmc=True, replace={'emmc-map': 'changed/emmc-map'})
        with_record(os.path.join(W['in'], 'host', 'emmc-map'), b'\xcf\xfa\xed\xfe' + noise('host', 300))
        self.refused('emmc-map is not a 32-bit little-endian ARM ELF', 'dev', emmc=True,
                     replace={'emmc-map': 'host/emmc-map'})
        changed = os.path.join(W['in'], 'changed', 'q20-emmc-init')
        write(changed, arm_elf('emmc-init') + b'x')
        shutil.copyfile(os.path.join(W['in'], 'q20-emmc-init.sha256'), changed + '.sha256')
        self.refused('emmc-init differs from the record', 'dev', emmc=True, replace={'emmc-init': 'changed/q20-emmc-init'})
        self.refused('the input for emmc-map is missing', 'dev', emmc=True, replace={'emmc-map': 'no-such-file'})

    def test_standard_emmc_build_record(self):
        def record(name, change=None, **arguments):
            return emmc_record(os.path.join(W['in'], 'records', 'emmc-%s.json' % name), change, **arguments)
        self.refused('give the build record of the eMMC images', 'standard', emmc=True, emmc_record=None)
        self.refused('the eMMC build record says Q20_STORAGE=(not set), not emmc', 'standard', emmc=True,
                     emmc_record=record('no-storage', lambda r: r['switches'].pop('Q20_STORAGE')))
        self.refused('says Q20_STORAGE=sd, not emmc', 'dev', emmc=True, emmc_record=record(
            'dev-sd', lambda r: r['switches'].update(Q20_STORAGE='sd'), flavour_name='dev', system='system-mib.img',
            vendor='vendor-emmc.img'))
        self.refused('vendor-emmc.img is not the image the eMMC build record names', 'standard', emmc=True,
                     emmc_record=record('other-vendor', vendor='vendor-std.img'))
        self.refused('system.img is not the image the eMMC build record names', 'standard', emmc=True,
                     emmc_record=record('other-system', system='system-std.img'))
        self.refused('the eMMC ramdisk given is not the ramdisk.img the eMMC build record names', 'standard', emmc=True,
                     emmc_record=record('other-ramdisk', ramdisk_name='ramdisk.img'))
        self.refused('the eMMC build record is for the dev flavour', 'standard', emmc=True,
                     emmc_record=record('dev', flavour_name='dev'))
        self.refused('/vendor/etc/wifi/bcmdhd_sta.bin', 'standard', emmc=True, emmc_record=record(
            'radio', lambda r: r['images']['vendor.img']['files'].append('/vendor/etc/wifi/bcmdhd_sta.bin')))
        self.refused('the eMMC build record says the images were signed with the AOSP test keys', 'standard', emmc=True,
                     emmc_record=record('aosp-test', lambda r: r['signing'].update(kind='aosp-test', aosp_test=True)))
        self.refused('the eMMC build record has no list of app certificates', 'standard', emmc=True,
                     emmc_record=record('no-apps', lambda r: r.update(apk_certificates=None)))
        self.refused('the eMMC build record says the platform certificate', 'standard', emmc=True, emmc_record=record(
            'cert', lambda r: r['signing'].update(platform_cert_sha256='0' * 64)))

    # ---- rules of the standard flavour
    def test_standard_development_boot_configuration(self):
        self.refused('androidboot.q20.usb=acm', 'standard',
                     boot=os.path.join(ROOT, 'devices', 'classic', 'boot', 'development.json'))

    def test_standard_command_line_rules(self):
        self.refused('androidboot.q20.logkmsg=1', 'standard',
                     boot=os.path.join(ROOT, 'devices', 'classic', 'boot', 'default.json'))
        for word, why in (('q20_touch=on,debug', 'touch and trackpad'), ('q20_wdt_max=0', 'watchdog deadline'),
                          ('androidboot.q20.logkmsg=1', 'kernel log'), ('androidboot.q20.usb=acm', 'USB port')):
            boot = standard_boot_config(os.path.join(W['in'], 'boot', word.replace('=', '-') + '.json'), [word])
            self.refused(why, 'standard', boot=boot)

    def test_standard_debug_ramdisk(self):
        self.refused('a debug file', 'standard', replace={'ramdisk': 'ramdisk-debug.img'})

    def test_standard_images_not_raw_ext4(self):
        self.refused('vendor.img is not a raw ext4 image', 'standard', replace={'vendor': 'vendor-sparse.img'})

    def test_standard_images_of_another_flavour(self):
        self.refused('do not say ro.vendor.q20.flavour=standard', 'standard', replace={'vendor': 'vendor.img'})
        self.refused('built as another flavour', 'standard', replace={'vendor': 'vendor-dev.img'})
        self.refused('built as another flavour', 'dev', replace={'vendor': 'vendor-std.img'})

    def test_standard_test_keys_tag(self):
        self.refused('ro.build.tags=test-keys', 'standard', replace={'system': 'system-test-keys.img'})

    def test_standard_stale_init_waiver(self):
        self.refused('only for flavours without a release kernel', 'standard', more=['--accept-stale-builtin-init'])

    # ---- both flavours
    def test_bluetooth_hal_without_its_kernel_switch(self):
        self.refused('has no q20_bt= instead of q20_bt=on', 'dev', replace={'vendor': 'vendor-bt.img'},
                     boot=os.path.join(W['in'], 'dev-no-bt.json'))
        self.refused('has q20_bt=off instead of q20_bt=on', 'dev', replace={'vendor': 'vendor-bt.img'},
                     boot=os.path.join(W['in'], 'dev-bt-off-last.json'))
        # The build record's file list alone is enough to know that the HAL is there.
        record = self.record('dev-bt', flavour_name='dev', system='system.img', vendor='vendor.img',
                             change=lambda r: r['images']['vendor.img']['files'].append(assemble.BLUETOOTH_HAL_FILES[0]))
        self.refused('the images have the Bluetooth HAL', 'dev', record=record,
                     boot=os.path.join(W['in'], 'dev-no-bt.json'))
        self.refused('the images have the Bluetooth HAL', 'standard', boot=standard_boot_config(
            os.path.join(W['in'], 'boot', 'std-bt-off.json'), ['q20_bt=off']), record=self.record(
            'std-bt', change=lambda r: r['images']['vendor.img']['files'].append(assemble.BLUETOOTH_HAL_FILES[0])))

    def test_audio_hal_without_its_kernel_switches(self):
        self.refused('has no q20_audio= instead of q20_audio=play', 'dev', replace={'vendor': 'vendor-audio.img'},
                     boot=os.path.join(W['in'], 'dev-no-audio.json'))
        self.refused('has q20_audio=dsp instead of q20_audio=play', 'dev', replace={'vendor': 'vendor-audio.img'},
                     boot=os.path.join(W['in'], 'dev-audio-dsp-last.json'))
        self.refused('has no q20_audio_amp= instead of q20_audio_amp=', 'dev', replace={'vendor': 'vendor-audio.img'},
                     boot=os.path.join(W['in'], 'dev-no-audio-amp.json'))
        # The build record's file list alone is enough to know that the HAL is there.
        record = self.record('dev-audio', flavour_name='dev', system='system.img', vendor='vendor.img',
                             change=lambda r: r['images']['vendor.img']['files'].append(assemble.AUDIO_HAL_FILE))
        self.refused('the vendor image has the CAF audio HAL', 'dev', record=record,
                     boot=os.path.join(W['in'], 'dev-no-audio.json'))
        # A standard image never has it (the flavour fixes Q20_AUDIO_HAL=stub); found in the record or in the bytes.
        self.refused('the vendor image has the CAF audio HAL', 'standard', record=self.record(
            'std-audio', change=lambda r: r['images']['vendor.img']['files'].append(assemble.AUDIO_HAL_FILE)))
        self.refused('the vendor image has the CAF audio HAL', 'standard', replace={'vendor': 'vendor-std-audio.img'},
                     record=self.record('std-audio-bytes', vendor='vendor-std-audio.img'))

    # ---- the build record
    def record(self, name, change=None, **arguments):
        return build_record(os.path.join(W['in'], 'records', name + '.json'), change=change, **arguments)

    def test_standard_needs_a_build_record(self):
        self.refused('give the build record', 'standard', record=None)

    def test_build_record_of_another_flavour(self):
        self.refused('is for the dev flavour', 'standard', record=self.record('dev', flavour_name='dev'))

    def test_build_record_of_other_images(self):
        self.refused('vendor.img is not the image the build record names', 'standard',
                     record=self.record('other-vendor', vendor='vendor-hwtest.img'))
        self.refused('the ramdisk given is not', 'standard', record=self.record('other-ramdisk', ramdisk_name='ramdisk-debug.img'))
        self.refused('names no system.img', 'standard',
                     record=self.record('no-system', change=lambda r: r['images'].pop('system.img')))

    def test_build_record_with_test_keys(self):
        self.refused('signed with the AOSP test keys', 'standard', record=self.record(
            'aosp-test', change=lambda r: r['signing'].update(kind='aosp-test', aosp_test=True)))
        self.refused('signed with a key of build/make/target/product/security/', 'standard', record=self.record(
            'app-on-test-key', change=lambda r: r['apk_certificates'].update(
                {'Shell.apk': 'build/make/target/product/security/testkey.x509.pem'})))

    def test_build_record_with_another_certificate(self):
        self.refused('the build record says the platform certificate', 'standard', record=self.record(
            'cert', change=lambda r: r['signing'].update(platform_cert_sha256='0' * 64)))

    def test_build_record_with_another_device_tree(self):
        self.refused('another device tree', 'standard', record=self.record(
            'tree', change=lambda r: r.update(device_tree_sha256='1' * 64)))

    def test_build_record_with_a_forbidden_file_or_switch(self):
        for path in ('/vendor/etc/wifi/bcmdhd_sta.bin', '/vendor/etc/wifi/bcmdhd_apsta.bin',
                     '/vendor/etc/wifi/nvram_net.txt', '/vendor/firmware/BCM4334B0.hcd',
                     '/vendor/firmware/a225p5_pm4.fw'):
            self.refused(path, 'standard', record=self.record(
                'radio-%s' % os.path.basename(path), change=lambda r, path=path: r['images']['vendor.img']['files'].append(path)))
        self.refused('Q20_FIRMWARE_IN_IMAGE=true', 'standard', record=self.record(
            'radio-switch', change=lambda r: r['switches'].update(Q20_FIRMWARE_IN_IMAGE='true')))
        self.refused('Q20_AUDIO_HAL=caf', 'standard', record=self.record(
            'audio-switch', change=lambda r: r['switches'].update(Q20_AUDIO_HAL='caf')))
        self.refused('no file list', 'standard', record=self.record(
            'nolist', change=lambda r: r['images']['vendor.img'].update(files=None)))

    def test_malformed_build_record(self):
        self.refused('is not a build record', 'standard', record=write(os.path.join(W['in'], 'records', 'bad.json'), b'{}'))

    def test_hardware_test_app_is_no_release_file(self):
        # The app is in every image; a release carries no separate APK of it.
        for flavour_name in ('dev', 'standard'):
            self.refused('--input takes ROLE=PATH', flavour_name,
                         more=['--input', 'hwtest-app=' + os.path.join(W['in'], 'own.der')])

    def test_standard_test_kernel(self):
        self.refused('/dev/mem', 'standard', replace={'kernel': 'kernel-test'})

    def test_standard_kernel_configuration_rules(self):
        for line, why in (('CONFIG_Q20_INPUT_LOG=y', 'CONFIG_Q20_INPUT_LOG=y'),
                          ('CONFIG_Q20_TMPFS_USER_XATTR=y', 'CONFIG_Q20_TMPFS_USER_XATTR=y'),
                          ('CONFIG_Q20_AUDIO_PROBE=y', 'CONFIG_Q20_AUDIO_PROBE=y'),
                          ('# CONFIG_SECURITY_DMESG_RESTRICT is not set', 'CONFIG_SECURITY_DMESG_RESTRICT=off')):
            folder = kernel(os.path.join(W['in'], 'kernel-rule-%d' % len(why)), devmem=False,
                            defconfig='q20_android_defconfig')
            path = os.path.join(folder, 'kernel.config')
            with open(path) as config:
                text = config.read()
            if 'DMESG' in line:
                text = text.replace('CONFIG_SECURITY_DMESG_RESTRICT=y\n', '')
            with open(path, 'w') as config:
                config.write(text + line + '\n')
            self.refused(why, 'standard', replace={'kernel': os.path.basename(folder)})

    def test_standard_kernel_gpu_microcode(self):
        """Exactly the two linux-firmware files: not a225p5_pm4.fw as well, and not none."""
        for name, firmware in (('p5', 'a225_pm4.fw a225_pfp.fw a225p5_pm4.fw'), ('none', ''),
                               ('p5-only', 'a225p5_pm4.fw a225_pfp.fw')):
            folder = kernel(os.path.join(W['in'], 'kernel-fw-%s' % name), devmem=False, defconfig='q20_android_defconfig',
                            firmware=firmware)
            self.refused('CONFIG_EXTRA_FIRMWARE=%s, wanted a225_pm4.fw a225_pfp.fw' % (firmware or 'off'), 'standard',
                         replace={'kernel': os.path.basename(folder)})

    def test_standard_public_test_certificate(self):
        # The public certificate itself is not in this repository: the rule is tried with a definition
        # that lists the fixture's certificate as an AOSP test certificate.
        definition = flavour.load()
        definition['signing']['aosp_test_certificates']['platform'] = OWN_CERT_SHA256
        path = write(os.path.join(W['in'], 'definition-own-cert-public.json'), json.dumps(definition).encode())
        code = ('import sys; sys.argv[0] = "assemble.py"; sys.path.insert(0, %r); import assemble; '
                'assemble.DEFINITION_PATH = %r; sys.exit(assemble.main())' % (RELEASE, path))
        self.refused('public AOSP test certificate', 'standard', program=['-c', code])

    # ---- rules of both flavours
    def test_missing_input(self):
        self.refused('is missing', 'dev', replace={'handoff-loader': 'no-such-file'})
        self.refused('is missing', 'dev', replace={'vendor': 'no-such-file'})
        self.refused('is missing', 'dev', replace={'kernel': 'no-such-folder'})

    def test_program_differs_from_its_record(self):
        changed = os.path.join(W['in'], 'changed', 'pmem-object')
        write(changed, arm_elf('pmem-object') + b'x')
        shutil.copyfile(os.path.join(W['in'], 'pmem-object.sha256'), changed + '.sha256')
        self.refused('differs from the record', 'dev', replace={'pmem-object': 'changed/pmem-object'})

    def test_program_built_for_the_computer(self):
        with_record(os.path.join(W['in'], 'host', 'sha256-file'), b'\xcf\xfa\xed\xfe' + noise('host', 300))
        self.refused('not a 32-bit little-endian ARM ELF', 'dev', replace={'sha256-file': 'host/sha256-file'})

    def test_kernel_of_another_series(self):
        kernel(os.path.join(W['in'], 'kernel-old'), state='patched-0123456789abcdef')
        self.refused('another patch series', 'dev', replace={'kernel': 'kernel-old'})

    def test_kernel_image_differs_from_its_record(self):
        kernel(os.path.join(W['in'], 'kernel-bad'), sha256='0' * 64)
        self.refused('not the one build-info.txt records', 'dev', replace={'kernel': 'kernel-bad'})

    def test_kernel_that_does_not_start_android(self):
        kernel(os.path.join(W['in'], 'kernel-min'), defconfig='q20_defconfig')
        self.refused('not one that starts Android', 'dev', replace={'kernel': 'kernel-min'})

    def test_kernel_with_another_builtin_init(self):
        kernel(os.path.join(W['in'], 'kernel-init'), more=['test_initramfs_init_sha256=' + '0' * 64])
        self.refused('built-in test ramdisk', 'dev', replace={'kernel': 'kernel-init'})
        status, output, out = run('dev', replace={'kernel': 'kernel-init'}, more=['--accept-stale-builtin-init'])
        self.assertEqual(status, 0, output)
        self.assertIn(b'kernel_builtin_ramdisk_differs_from_repository=/init\n', folder_bytes(out)['release-info.txt'])
        kernel(os.path.join(W['in'], 'kernel-busybox'), more=['test_initramfs_busybox_sha256=' + '0' * 64])
        self.refused('busybox', 'dev', replace={'kernel': 'kernel-busybox'}, more=['--accept-stale-builtin-init'])

    def test_armed_settings(self):
        write(os.path.join(W['in'], 'armed', 'settings.example'), b'armed=1\npmem=bfefb000\npark=bff7b000\n')
        self.refused('armed=0', 'dev', replace={'settings.example': 'armed/settings.example'})

    def test_app_package_of_something_else(self):
        with_record(os.path.join(W['in'], 'other', 'boot-chooser.bar'), noise('not a zip', 500))
        self.refused('not a BAR', 'dev', replace={'boot-chooser.bar': 'other/boot-chooser.bar'})

    def test_no_certificate(self):
        self.refused('--platform-cert', 'dev', replace={'system': 'system-nocert.img'})

    def test_certificate_that_disagrees_with_the_image(self):
        self.refused('is not the certificate', 'dev', more=['--platform-cert', os.path.join(W['in'], 'other.der')])

    def test_version_form(self):
        self.refused('does not have the form', 'dev', version='v1')

    def test_folder_exists(self):
        out = os.path.join(W['work'], 'exists')
        os.makedirs(out)
        status, output, _ = run('dev', out=out)
        self.assertEqual(status, 3, output)
        self.assertIn('exists already', output)
        self.assertEqual(os.listdir(out), [])

    def test_release_json_form(self):
        status, output, out = run('dev')
        self.assertEqual(status, 0, output)
        description = json.loads(folder_bytes(out)['release.json'])
        self.assertEqual(sorted(description), ['assets', 'device', 'platform_cert_sha256', 'release', 'schema'])
        self.assertEqual([asset['flavours'] for asset in description['assets']], [['dev']] * 13)
        for asset in description['assets']:
            data = folder_bytes(out)[asset['file']]
            self.assertEqual((asset['size'], asset['sha256']), (len(data), hashlib.sha256(data).hexdigest()))


class EmmcPieces(unittest.TestCase):
    """The read-back of the eMMC ramdisk and bundle, given pieces that the real tools never make."""

    def test_map_slot(self):
        status, output, out = run('dev', emmc=True)
        self.assertEqual(status, 0, output)
        bundle = releaselib.Release(out, 'dev').data('boot-emmc.bundle')
        assemble.check_map_slot(bundle)
        with self.assertRaisesRegex(assemble.Refused, 'no map slot'):
            assemble.check_map_slot(emmclib.fill_slot(bundle, assemble.SAMPLE_MAP))
        with self.assertRaisesRegex(assemble.Refused, 'no map slot'):
            assemble.check_map_slot(releaselib.Release(out, 'dev').data('boot.bundle'))
        at = bundle.index(emmclib.MAP_SLOT_LINE) + 100
        with self.assertRaisesRegex(assemble.Refused, 'not empty'):
            assemble.check_map_slot(bundle[:at] + b'x' + bundle[at + 1:])

    def test_emmc_ramdisk(self):
        plain = contents(os.path.join(W['in'], 'ramdisk.img'))
        with self.assertRaisesRegex(assemble.Refused, 'no second archive'):
            assemble.emmc_ramdisk_entries(plain)
        with self.assertRaisesRegex(assemble.Refused, 'does not start with a gzip file'):
            assemble.emmc_ramdisk_entries(b'070701' + bytes(200))
        status, output, out = run('dev', emmc=True)
        self.assertEqual(status, 0, output)
        made = contents(os.path.join(W['work'], 'work-%d' % W['count'], 'emmc', 'ramdisk.img'))
        pieces = {'init': contents(os.path.join(W['in'], 'q20-emmc-init')), 'fstab': contents(EMMC_FSTAB),
                  'fstab_name': 'the eMMC fstab'}
        self.assertIn('init.android', assemble.check_emmc_ramdisk(made, pieces))
        with self.assertRaisesRegex(assemble.Refused, 'is not the emmc-init given'):
            assemble.check_emmc_ramdisk(made, dict(pieces, init=b'other'))
        with self.assertRaisesRegex(assemble.Refused, 'is not the eMMC fstab'):
            assemble.check_emmc_ramdisk(made, dict(pieces, fstab=contents(CARD_FSTAB)))
        with self.assertRaisesRegex(assemble.Refused, 'bytes after its second archive'):
            assemble.emmc_ramdisk_entries(made + b'\0\0\0x')
        at = made.index(emmclib.MAP_SLOT_LINE) + 100
        with self.assertRaisesRegex(assemble.Refused, 'not the empty map slot'):
            assemble.check_emmc_ramdisk(made[:at] + b'x' + made[at + 1:], pieces)


if __name__ == '__main__':
    unittest.main(verbosity=1)
