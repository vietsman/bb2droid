#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Host test of the WebView changes (webview/patch-webview.py) and of the files that build them in.

    python3 -I devices/classic/android/device/webview/hosttest/test_patch_webview.py

Needs Python 3 only: no build, no phone, no WebView APK. The real APK is 99 MB and stays in the
Android source tree, so the script runs here on a made-up APK of the same shape (a page-aligned
stored library holding the real instruction bytes of every change, other stored and compressed
entries, an APK Signing Block), described the way WEBVIEW describes the real one. The expected
result is built independently (the same zip written again with the changed library and without
the signing block) and must come out byte for byte. Checked:
  - the result, its alignment (zipalign -c -p 4 rules), CRC-32s and kept entry offsets, and that
    only the bytes of the changes differ;
  - idempotence: the result given as input comes back unchanged, through main() as well;
  - refusals, each leaving no result file: another input (one byte changed), other bytes at any
    one change, a compressed or misaligned library, the result path equal to the input;
  - that a damaged result is caught by the read-back;
  - the description of the real changes: consistent and separate windows, and the Thumb-2
    encodings (the ES 2.0 fallback; WebGL and WebGL 2 always blocklisted, WebGPU always disabled);
  - Android.mk, device.mk and the provider overlay: the build runs the script, replaces the stock
    module, signs like it, and com.android.webview is the only provider, above LineageOS's list.
"""

import contextlib
import hashlib
import importlib.util
import io
import os
import re
import struct
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
WEBVIEW_DIR = os.path.dirname(HERE)
DEVICE = os.path.dirname(WEBVIEW_DIR)
sys.dont_write_bytecode = True

_spec = importlib.util.spec_from_file_location('patch_webview', os.path.join(WEBVIEW_DIR, 'patch-webview.py'))
pw = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(pw)

LIBRARY = 'lib/armeabi-v7a/libwebviewchromium.so'
REAL = pw.WEBVIEW['changes']
# Where the made-up library holds the window of each real change.
WINDOWS = [0x1ff0 + 0x100 * i for i in range(len(REAL))]
# GpuFeatureStatus (gpu/config/gpu_feature_info.h)
BLOCKLISTED, DISABLED = 1, 2


def noise(seed, size):
    out, block = bytearray(), seed.encode()
    while len(out) < size:
        block = hashlib.sha256(block).digest()
        out += block
    return bytes(out[:size])


def made_up_changes():
    return [dict(c, window=w, offset=w + c['offset'] - c['window']) for c, w in zip(REAL, WINDOWS)]


def library_bytes(befores=None, changed=False):
    data = bytearray(noise('library', 3 * pw.PAGE + 1234))
    data[0:4] = b'\x7fELF'
    for i, change in enumerate(made_up_changes()):
        window = bytearray.fromhex(befores[i] if befores else change['before'])
        if changed:
            window = pw.apply_change(window, change)
        data[change['window']:change['window'] + len(window)] = window
    return bytes(data)


def make_zip(entries, signing_block=False):
    """entries: (name, data, compress, align). A deterministic zip; alignment by an extra field
    0xd935 as zipalign writes it."""
    out, central = bytearray(), bytearray()
    for name, data, compress, align in entries:
        raw = name.encode()
        crc = zlib.crc32(data) & 0xffffffff
        if compress:
            packer = zlib.compressobj(9, zlib.DEFLATED, -15)
            stored, method = packer.compress(data) + packer.flush(), 8
        else:
            stored, method = data, 0
        extra = b''
        if align:
            base = len(out) + 30 + len(raw)
            size = (-base - 6) % align + 6
            extra = struct.pack('<HHH', 0xd935, size - 4, align) + b'\0' * (size - 6)
        offset = len(out)
        out += struct.pack('<IHHHHHIIIHH', 0x04034b50, 20, 0, method, 0, 0x21, crc, len(stored), len(data),
                           len(raw), len(extra)) + raw + extra + stored
        central += struct.pack('<IHHHHHHIIIHHHHHII', 0x02014b50, 20, 20, 0, method, 0, 0x21, crc, len(stored),
                               len(data), len(raw), 0, 0, 0, 0, 0, offset) + raw
    if signing_block:
        pairs = struct.pack('<QI', 4 + 32, 0x7109871a) + noise('signature', 32)
        size = len(pairs) + 8 + 16
        out += struct.pack('<Q', size) + pairs + struct.pack('<Q', size) + b'APK Sig Block 42'
    cd_offset = len(out)
    out += central
    out += struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, len(entries), len(entries), len(central), cd_offset, 0)
    return bytes(out)


def apk_entries(library, compress_library=False, align_library=pw.PAGE):
    return [
        ('AndroidManifest.xml', noise('manifest', 3000) + b'\0' * 2000, True, 0),
        ('classes.dex', noise('dex', 5001), False, 4),
        ('lib/armeabi-v7a/libcrashpad_handler_trampoline.so', noise('trampoline', 777), False, pw.PAGE),
        (LIBRARY, library, compress_library, align_library),
        ('res/a.png', noise('png', 99), False, 4),
        ('resources.arsc', noise('arsc', 1500), False, 4),
    ]


def describe(apk, expected=None, befores=None):
    """A WEBVIEW-style description of a made-up APK."""
    entry = [e for e in pw.layout(apk)['entries'] if e['name'] == LIBRARY][0]
    return {
        'name': 'made-up WebView', 'apk_sha256': pw.sha256(apk), 'apk_size': len(apk), 'library': LIBRARY,
        'library_offset': entry['start'], 'library_size': entry['usize'],
        'library_sha256': pw.sha256(library_bytes(befores)), 'changes': made_up_changes(),
        'result_library_sha256': pw.sha256(library_bytes(changed=True)),
        'result_apk_sha256': pw.sha256(expected) if expected is not None else '0' * 64,
    }


INPUT = make_zip(apk_entries(library_bytes()), signing_block=True)
EXPECTED = make_zip(apk_entries(library_bytes(changed=True)))
SPEC = describe(INPUT, EXPECTED)


@contextlib.contextmanager
def folder():
    with tempfile.TemporaryDirectory(prefix='patch-webview-test-') as path:
        yield path


def run_main(argv, spec=SPEC):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = pw.main(argv, spec)
    return code, out.getvalue(), err.getvalue()


def write(path, data):
    with open(path, 'wb') as handle:
        handle.write(data)
    return path


def halfwords(hex_bytes):
    data = bytes.fromhex(hex_bytes)
    return struct.unpack('<%dH' % (len(data) // 2), data)


class Patch(unittest.TestCase):
    def test_result_is_the_independently_built_zip(self):
        self.assertNotEqual(pw.layout(INPUT)['signing'], None)
        result, message = pw.patch(INPUT, SPEC)
        self.assertEqual(result, EXPECTED)
        self.assertIn('changed %d place' % len(REAL), message)

    def test_alignment_and_offsets_are_kept(self):
        result, _ = pw.patch(INPUT, SPEC)
        before, after = pw.layout(INPUT), pw.layout(result)
        self.assertEqual([(e['name'], e['local'], e['start'], e['method']) for e in before['entries']],
                         [(e['name'], e['local'], e['start'], e['method']) for e in after['entries']])
        self.assertIsNone(after['signing'])
        for e in after['entries']:
            if e['method'] == 0:
                self.assertEqual(e['start'] % (pw.PAGE if e['name'].endswith('.so') else 4), 0, e['name'])
        library = [e for e in after['entries'] if e['name'] == LIBRARY][0]
        self.assertEqual((library['method'], library['csize']), (0, library['usize']))
        self.assertEqual(library['crc'], zlib.crc32(library_bytes(changed=True)) & 0xffffffff)

    def test_only_the_changes_differ_in_the_library(self):
        result, _ = pw.patch(INPUT, SPEC)
        e = [x for x in pw.layout(result)['entries'] if x['name'] == LIBRARY][0]
        new, old = result[e['start']:e['start'] + e['usize']], library_bytes()
        allowed = set()
        for change in SPEC['changes']:
            size = len(bytes.fromhex(change['old']))
            allowed.update(range(change['offset'], change['offset'] + size))
            self.assertEqual(new[change['offset']:change['offset'] + size], bytes.fromhex(change['new']))
        differ = {i for i in range(len(old)) if old[i] != new[i]}
        self.assertTrue(differ and differ <= allowed, sorted(differ - allowed))

    def test_idempotent(self):
        result, message = pw.patch(EXPECTED, SPEC)
        self.assertEqual(result, EXPECTED)
        self.assertIn('already changed', message)
        with folder() as path:
            first, second = os.path.join(path, 'first.apk'), os.path.join(path, 'second.apk')
            self.assertEqual(run_main(['patch', write(os.path.join(path, 'in.apk'), INPUT), first])[0], 0)
            self.assertEqual(run_main(['patch', first, second])[0], 0)
            with open(first, 'rb') as a, open(second, 'rb') as b:
                self.assertEqual(a.read(), b.read())
            code, out, _ = run_main(['check', first])
            self.assertEqual(code, 0)
            self.assertIn('already changed', out)


class Refusals(unittest.TestCase):
    def assert_refused(self, apk, spec, words):
        with self.assertRaises(pw.Refused) as caught:
            pw.patch(apk, spec)
        self.assertIn(words, str(caught.exception))
        with folder() as path:
            result = os.path.join(path, 'result.apk')
            code, _, err = run_main(['patch', write(os.path.join(path, 'in.apk'), apk), result], spec)
            self.assertEqual(code, 1)
            self.assertIn('refused', err)
            self.assertEqual(sorted(os.listdir(path)), ['in.apk'])

    def test_another_input(self):
        other = bytearray(INPUT)
        other[200] ^= 1
        self.assert_refused(bytes(other), SPEC, 'SHA-256')

    def test_other_bytes_at_any_change(self):
        for i in range(len(REAL)):
            befores = [c['before'] for c in REAL]
            window = bytearray.fromhex(befores[i])
            window[-1] ^= 0xff
            befores[i] = window.hex()
            apk = make_zip(apk_entries(library_bytes(befores)), signing_block=True)
            with self.subTest(change=REAL[i]['what']):
                self.assert_refused(apk, describe(apk, befores=befores), 'unexpected bytes')

    def test_old_instruction_absent(self):
        for i in range(len(REAL)):
            spec = describe(INPUT, EXPECTED)
            change = spec['changes'][i]
            spec['changes'][i] = dict(change, old='00' * len(bytes.fromhex(change['old'])))
            with self.subTest(change=change['what']):
                self.assert_refused(INPUT, spec, 'inconsistent change')

    def test_compressed_library(self):
        apk = make_zip(apk_entries(library_bytes(), compress_library=True), signing_block=True)
        self.assert_refused(apk, describe(apk), 'not stored')

    def test_misaligned_library(self):
        apk = make_zip(apk_entries(library_bytes(), align_library=4), signing_block=True)
        self.assertNotEqual([e for e in pw.layout(apk)['entries'] if e['name'] == LIBRARY][0]['start'] % pw.PAGE, 0)
        self.assert_refused(apk, describe(apk), 'not aligned')

    def test_not_a_zip(self):
        self.assert_refused(noise('x', 5000), dict(SPEC, apk_sha256=pw.sha256(noise('x', 5000)), apk_size=5000),
                            'not a zip')

    def test_result_path_equal_to_input(self):
        with folder() as path:
            same = write(os.path.join(path, 'in.apk'), INPUT)
            self.assertEqual(run_main(['patch', same, same])[0], 1)
            with open(same, 'rb') as handle:
                self.assertEqual(handle.read(), INPUT)

    def test_usage(self):
        self.assertEqual(run_main(['patch', 'only-one'])[0], 64)

    def test_damaged_result_is_caught(self):
        damaged = bytearray(EXPECTED)
        manifest = pw.layout(EXPECTED)['entries'][0]
        damaged[manifest['start'] + 10] ^= 0x55
        with self.assertRaises(pw.Refused):
            pw.verify(bytes(damaged), dict(SPEC, result_apk_sha256=pw.sha256(bytes(damaged))))
        with self.assertRaises(pw.Refused):
            pw.verify(EXPECTED + b'', dict(SPEC, result_library_sha256='0' * 64))


class RealDescription(unittest.TestCase):
    def test_consistent(self):
        spec = pw.WEBVIEW
        hashes = [spec[k] for k in ('apk_sha256', 'library_sha256', 'result_library_sha256', 'result_apk_sha256')]
        self.assertTrue(all(re.fullmatch('[0-9a-f]{64}', h) for h in hashes), hashes)
        self.assertEqual(len(set(hashes)), 4)
        self.assertEqual(spec['library'], LIBRARY)
        self.assertEqual(spec['library_offset'] % pw.PAGE, 0)
        self.assertEqual(len(spec['changes']), 4)
        spans = []
        for change in spec['changes']:
            before = bytes.fromhex(change['before'])
            self.assertTrue(0 <= change['window'] and change['window'] + len(before) <= spec['library_size'])
            self.assertEqual(change['offset'] % 2, 0, 'a Thumb instruction is halfword-aligned')
            pw.apply_change(bytearray(before), change)
            spans.append((change['window'], change['window'] + len(before)))
        spans.sort()
        self.assertTrue(all(a[1] <= b[0] for a, b in zip(spans, spans[1:])), 'windows overlap: %s' % spans)

    def test_es2_fallback_encoding(self):
        # strb.w r0, [sp, #0x40] (T2: f88d 0040) becomes nop.w (f3af 8000).
        change = REAL[0]
        self.assertEqual(halfwords(change['old']), (0xf88d, 0x0040))
        self.assertEqual(halfwords(change['new']), (0xf3af, 0x8000))
        # The bytes in front: movs r0, #0 (2000), mov r1, r7 (4639), mov r2, r6 (4632); after: bl (f001 ff85).
        before = bytes.fromhex(change['before'])
        at = change['offset'] - change['window']
        self.assertEqual(struct.unpack('<HHH', before[at - 6:at]), (0x2000, 0x4639, 0x4632))
        self.assertEqual(struct.unpack('<HH', before[at + 4:at + 8]), (0xf001, 0xff85))

    def test_webgl_statuses_always_blocklisted(self):
        # it ne (bf18) -> nop (bf00); the instruction after it, 2001, is then movs r0, #1 every time.
        for change, store in ((REAL[1], (0xf8ca, 0x0004)), (REAL[2], None)):
            self.assertEqual(halfwords(change['old']), (0xbf18,))
            self.assertEqual(halfwords(change['new']), (0xbf00,))
            before = bytes.fromhex(change['before'])
            at = change['offset'] - change['window']
            self.assertEqual(struct.unpack('<H', before[at - 2:at]), (0x2800,))  # cmp r0, #0
            mov = struct.unpack('<H', before[at + 2:at + 4])[0]
            self.assertEqual(mov & 0xff00, 0x2000)  # mov r0, #imm8
            self.assertEqual(mov & 0xff, BLOCKLISTED)
            if store:  # str.w r0, [r10, #0x4]: status_values[ACCELERATED_WEBGL = 1]
                self.assertEqual(struct.unpack('<HH', before[at + 4:at + 8]), store)
        # WebGL 2: mov r2, r10 follows; the next window starts with str r0, [r2, #20]! (status_values[5]).
        self.assertEqual(halfwords(REAL[3]['before'])[:2], (0xf842, 0x0f14))
        self.assertEqual(REAL[3]['window'], REAL[2]['window'] + len(bytes.fromhex(REAL[2]['before'])))

    def test_webgpu_status_always_disabled(self):
        change = REAL[3]
        # it ne; movne r0, #3; lsls r1, r1, #31; str r2, [sp, #0x1c]; bne +16
        self.assertEqual(halfwords(change['old']), (0xbf18, 0x2003, 0x07c9, 0x9207, 0xd108))
        # nop; nop; (unchanged); (unchanged); b +16
        self.assertEqual(halfwords(change['new']), (0xbf00, 0xbf00, 0x07c9, 0x9207, 0xe008))
        # Same target: B<c> T1 imm8 = 8 and B T2 imm11 = 8, both PC + 4 + 16.
        self.assertEqual(0xd108 & 0xff, 0xe008 & 0x7ff)
        words = halfwords(change['before'])
        at = (change['offset'] - change['window']) // 2
        self.assertEqual(words[at - 2], 0xf04f)  # mov.w r0, #imm just before
        self.assertEqual(words[at - 1], DISABLED)
        self.assertEqual(words[-2:], (0xf8ca, 0x0020))  # str.w r0, [r10, #0x20]: status_values[8]
        # The branch target (window + offset of the change + 8 + 4 + 16) is the ldr just before that store.
        target = change['offset'] + 8 + 4 + 16
        self.assertEqual(halfwords(change['before'])[(target - change['window']) // 2:][:2], (0xf855, 0x1f28))


class BuildFiles(unittest.TestCase):
    def read(self, *parts):
        with open(os.path.join(*parts), encoding='utf-8') as handle:
            return handle.read()

    def test_android_mk(self):
        text = self.read(WEBVIEW_DIR, 'Android.mk')
        self.assertIn('LOCAL_MODULE := Q20WebView\n', text)
        self.assertIn('LOCAL_OVERRIDES_PACKAGES := webview\n', text)
        self.assertIn('LOCAL_CERTIFICATE := $(DEFAULT_SYSTEM_DEV_CERTIFICATE)\n', text)
        self.assertIn('LOCAL_PRODUCT_MODULE := true\n', text)
        self.assertIn('LOCAL_PREBUILT_JNI_LIBS_arm := @%s\n' % LIBRARY, text)
        self.assertIn('q20_webview_input := external/chromium-webview/prebuilt/arm/webview.apk\n', text)
        self.assertIn('LOCAL_PREBUILT_MODULE_FILE := $(q20_webview_result)\n', text)
        self.assertRegex(text, r'\n\t\$\(hide\) python3 -I \$\(PRIVATE_TOOL\) patch \$\(PRIVATE_INPUT\) \$@\n')
        self.assertIn('$(q20_webview_result): $(LOCAL_PATH)/patch-webview.py $(q20_webview_input)\n', text)

    def test_device_makefile_adds_both_modules_for_every_flavour(self):
        depth, found = 0, []
        for line in self.read(DEVICE, 'device.mk').split('\n'):
            word = line.split(' ', 1)[0]
            if word in ('ifeq', 'ifneq', 'ifdef', 'ifndef'):
                depth += 1
            elif word == 'endif':
                depth -= 1
            elif line.strip() in ('Q20WebView \\', 'Q20WebViewProviders'):
                found.append((line.strip(), depth))
        self.assertEqual(found, [('Q20WebView \\', 0), ('Q20WebViewProviders', 0)])

    def test_provider_list(self):
        root = ElementTree.parse(os.path.join(WEBVIEW_DIR, 'providers', 'res', 'xml',
                                              'config_webview_packages.xml')).getroot()
        self.assertEqual(root.tag, 'webviewproviders')
        providers = [(p.get('packageName'), p.get('availableByDefault')) for p in root]
        self.assertEqual(providers, [('com.android.webview', 'true')])

    def test_overlay_wins_over_the_lineageos_list(self):
        android = '{http://schemas.android.com/apk/res/android}'
        overlay = ElementTree.parse(os.path.join(WEBVIEW_DIR, 'providers', 'AndroidManifest.xml')).getroot().find('overlay')
        self.assertEqual(overlay.get(android + 'targetPackage'), 'android')
        self.assertEqual(overlay.get(android + 'isStatic'), 'true')
        # framework-res__auto_generated_rro_product (LineageOS's list) has priority 1.
        self.assertGreater(int(overlay.get(android + 'priority')), 1)
        bp = self.read(WEBVIEW_DIR, 'providers', 'Android.bp')
        self.assertIn('name: "Q20WebViewProviders"', bp)
        self.assertIn('runtime_resource_overlay {', bp)


if __name__ == '__main__':
    unittest.main(verbosity=2)
