#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Let the system WebView draw on an OpenGL ES 2.0 GPU, with WebGL and WebGPU kept off.

    patch-webview.py check <webview.apk>
    patch-webview.py patch <webview.apk> <result.apk>

The input is LineageOS's prebuilt system WebView, external/chromium-webview/prebuilt/arm/webview.apk
(Chromium 158.0.8127.92). webview/Android.mk runs `patch` during the Android build; the build then
signs the result with the key it signs the stock WebView with ($(DEFAULT_SYSTEM_DEV_CERTIFICATE)).

Why: since Chromium 151, gpu/config/gpu_info_collector.cc (InitializeGLContext) asks for an
OpenGL ES 3.0 context with GLContextAttribs::allow_es_version_fallback = false. The Adreno 225
driver offers ES 2.0 only, so ui/gl/gl_context_egl.cc refuses the context ("GLES3 is unsupported
and ES version fallback is disabled"), the GPU information stays empty and
can_support_threaded_texture_mailbox stays false. WebView then draws every page in software and
cannot show video at all.

The changes, in lib/armeabi-v7a/libwebviewchromium.so (Thumb-2):
  1. GPU information context (gpu_info_collector.cc, InitializeGLContext):
       0x2df95fa  f88d 0040  strb.w r0, [sp, #0x40]   attribs.allow_es_version_fallback = false
               -> f3af 8000  nop.w
     The GLContextAttribs constructor called just before it (0x2dfb4dc) has already stored true
     there, so the context may fall back to ES 2.0 as in Chromium 145. Only this context is
     affected: other contexts of WebView's (validating) decoder keep the fallback anyway, and the
     flag is read only when the surface's config has no ES 3 bit or eglCreateContext fails, so a
     GPU with ES 3 takes the same path as before.
  2-4. WebGL, WebGL 2 and WebGPU off for web pages (gpu_util.cc, ComputeGpuFeatureInfo, the
     only place that sets these statuses for a GPU; the software-GL branch at 0x2e03414 needs a
     command-line switch that selects SwiftShader, which Android builds of Chromium lack):
       0x2e035b0  bf18 2001  it ne; movne r0, #1      status ACCELERATED_WEBGL  = blocklisted ? 1 : 0
               -> bf00 2001  nop;   movs r0, #1       always 1 (kGpuFeatureStatusBlocklisted)
       0x2e035cc  bf18 2001  the same for ACCELERATED_WEBGL2
       0x2e035e0  bf18 2003 07c9 9207 d108            ACCELERATED_WEBGPU: 2 or 3, else from the list
               -> bf00 bf00 07c9 9207 e008            always 2 (kGpuFeatureStatusDisabled)
     The GPU service then refuses every WebGL context (gpu/command_buffer/service/context_group.cc,
     "WebGL1 blocklisted", "WebGL2 blocklisted"), so getContext('webgl') returns null. The
     compositor, video and hwui do not read these three statuses. WebGPU cannot start on this GPU
     anyway (its decoder needs an ES 3.1 context without fallback); the status is set for
     completeness.

What the script does, and refuses otherwise:
  - the input must have the SHA-256 of the WebView named in WEBVIEW below, or be this script's
    own result (then the result is the input unchanged: the change is not applied twice);
  - the library must be stored uncompressed at the recorded offset, page-aligned, with the
    recorded SHA-256; the bytes around each change must be the recorded ones;
  - the result is the input with the changed bytes, the library's CRC-32 corrected in both zip
    headers, and the APK Signing Block removed (the signature no longer matches; the build signs
    again). Every entry keeps its offset, so the library stays stored and page-aligned;
  - the result is read back and checked (entries, alignment, CRC-32 of every entry, the changed
    bytes, the library's and the whole file's SHA-256) before it replaces <result.apk>.
A WebView update changes the SHA-256 and the build stops here. The changes have to be found again
in the new library and WEBVIEW updated: the strings "gpu_info_collector::InitializeGLContext" and
"gl::init::CreateGLContext failed" mark the first function, "gpu_util::ComputeGpuFeatureInfo" and
"gpu_blocklist" the second (status_values[1], [5] and [8] of GpuFeatureInfo are stored at +0x4,
+0x14 and +0x20).
"""

import binascii
import hashlib
import io
import os
import struct
import sys
import tempfile
import zipfile

PAGE = 4096

# The input and the change. Offsets are file offsets in the library (equal to its virtual
# addresses: the first LOAD segment maps file offset 0 at address 0).
WEBVIEW = {
    'name': 'LineageOS prebuilt WebView 158.0.8127.92 (android_external_chromium-webview_prebuilt_arm 1ff4f09)',
    'apk_sha256': 'e41069f9a959f2a79f2a5bbcf8db3a38b6d4dfd98f9b6df4990715fcc38fffba',
    'apk_size': 98976335,
    'library': 'lib/armeabi-v7a/libwebviewchromium.so',
    'library_offset': 0xd3c000,
    'library_size': 84301620,
    'library_sha256': '53f59144636db2f94170ff865951998ac66f19be121792e7f6541e7fb5902975',
    'changes': [
        {
            'what': 'gpu_info_collector.cc InitializeGLContext: allow_es_version_fallback = false -> keep true',
            # add r6, sp, #0x2c; mov r0, r6; bl GLContextAttribs(); movs r0, #0; mov r1, r7; mov r2, r6;
            # strb.w r0, [sp, #0x40]; bl gl::init::CreateGLContext
            'window': 0x2df95ec,
            'before': '0bae304601f074ff0020394632468df8400001f085ff',
            'offset': 0x2df95fa,
            'old': '8df84000',
            'new': 'aff30080',
        },
        {
            'what': 'gpu_util.cc ComputeGpuFeatureInfo: ACCELERATED_WEBGL status -> always blocklisted',
            # movs r0, #1; add r1, sp, #0x94; str r0, [sp, #0x94]; mov r0, r4; bl std::set::count;
            # cmp r0, #0; it ne; movne r0, #1; str.w r0, [r10, #0x4]
            'window': 0x2e035a2,
            'before': '012025a92590204607f04ff8002818bf0120caf80400',
            'offset': 0x2e035b0,
            'old': '18bf',
            'new': '00bf',
        },
        {
            'what': 'gpu_util.cc ComputeGpuFeatureInfo: ACCELERATED_WEBGL2 status -> always blocklisted',
            # movs r0, #5; add r1, sp, #0x94; str r0, [sp, #0x94]; mov r0, r4; ldr r5, [sp, #0x28];
            # bl std::set::count; ldrb.w r1, [r5, #0x61]; cmp r0, #0; it ne; movne r0, #1; mov r2, r10;
            # cmp r1, #0; orn r1, r9, r1  (then str r0, [r2, #20]!)
            'window': 0x2e035b8,
            'before': '052025a9259020460a9d07f043f895f86110002818bf01205246002969ea0101',
            'offset': 0x2e035cc,
            'old': '18bf',
            'new': '00bf',
        },
        {
            'what': 'gpu_util.cc ComputeGpuFeatureInfo: ACCELERATED_WEBGPU status -> always disabled',
            # str r0, [r2, #20]!; mov.w r0, #2; it ne; movne r0, #3; lsls r1, r1, #31; str r2, [sp, #0x1c];
            # bne 0x2e035fc; movs r0, #8; ... bl std::set::count; ...; ldr r1, [r5, #40]!; str.w r0, [r10, #0x20]
            'window': 0x2e035d8,
            'before': '42f8140f4ff0020018bf0320c907079208d1082025a925901fa807f02bf8002818bf032055f8281fcaf82000',
            'offset': 0x2e035e0,
            'old': '18bf0320c907079208d1',
            'new': '00bf00bfc907079208e0',
        },
    ],
    'result_library_sha256': '8587fe9fb02383782a3f7f59e319d062774cf95313e8f73c9b54918602eb8449',
    'result_apk_sha256': '11cfeda8c77af0b1391296662e671e8c660d3997a5c5a69bbda41c0ad339a81e',
}


class Refused(Exception):
    pass


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def u16(data, at):
    return struct.unpack_from('<H', data, at)[0]


def u32(data, at):
    return struct.unpack_from('<I', data, at)[0]


def layout(data):
    """The zip structure of an APK: entries in central-directory order and where they lie."""
    eocd = data.rfind(b'PK\x05\x06', max(0, len(data) - 22 - 0xffff))
    if eocd < 0 or eocd + 22 > len(data):
        raise Refused('no end of central directory record: not a zip file')
    disk, cd_disk, count_here, count, cd_size, cd_offset, comment = struct.unpack_from('<HHHHIIH', data, eocd + 4)
    if disk or cd_disk or count_here != count or eocd + 22 + comment != len(data):
        raise Refused('a split, zip64 or trailing-data zip file is not handled')
    if cd_offset + cd_size != eocd:
        raise Refused('the central directory does not end at the end record')
    entries, at = [], cd_offset
    for _ in range(count):
        if data[at:at + 4] != b'PK\x01\x02':
            raise Refused('damaged central directory at 0x%x' % at)
        flags, method = u16(data, at + 8), u16(data, at + 10)
        crc, csize, usize = u32(data, at + 16), u32(data, at + 20), u32(data, at + 24)
        name_len, extra_len, comment_len = u16(data, at + 28), u16(data, at + 30), u16(data, at + 32)
        local = u32(data, at + 42)
        name = data[at + 46:at + 46 + name_len].decode('utf-8', 'surrogateescape')
        if data[local:local + 4] != b'PK\x03\x04':
            raise Refused('%s: no local header at 0x%x' % (name, local))
        if data[local + 30:local + 30 + u16(data, local + 26)] != data[at + 46:at + 46 + name_len]:
            raise Refused('%s: local and central names differ' % name)
        start = local + 30 + u16(data, local + 26) + u16(data, local + 28)
        entries.append({'name': name, 'flags': flags, 'method': method, 'crc': crc, 'csize': csize,
                        'usize': usize, 'local': local, 'central': at, 'start': start})
        at += 46 + name_len + extra_len + comment_len
    if at != eocd:
        raise Refused('the central directory has trailing bytes')
    end = max([e['start'] + e['csize'] + (16 if e['flags'] & 8 else 0) for e in entries] + [0])
    signing = None
    if cd_offset - end >= 32 and data[cd_offset - 16:cd_offset] == b'APK Sig Block 42':
        size = struct.unpack_from('<Q', data, cd_offset - 24)[0]
        if cd_offset - size - 8 != end or struct.unpack_from('<Q', data, end)[0] != size:
            raise Refused('damaged APK Signing Block')
        signing = (end, cd_offset)
    elif cd_offset != end:
        raise Refused('%d unknown bytes between the last entry and the central directory' % (cd_offset - end))
    return {'entries': entries, 'eocd': eocd, 'cd_offset': cd_offset, 'signing': signing}


def check_alignment(zip_layout):
    """What zipalign -c -p 4 checks: stored entries on 4 bytes, stored .so files on a page."""
    for e in zip_layout['entries']:
        if e['method'] != 0:
            continue
        need = PAGE if e['name'].endswith('.so') else 4
        if e['start'] % need:
            raise Refused('%s: stored data at 0x%x is not aligned to %d' % (e['name'], e['start'], need))


def library_entry(zip_layout, spec):
    found = [e for e in zip_layout['entries'] if e['name'] == spec['library']]
    if len(found) != 1:
        raise Refused('%s: present %d times, expected once' % (spec['library'], len(found)))
    e = found[0]
    if e['method'] != 0 or e['csize'] != e['usize']:
        raise Refused('%s: not stored uncompressed' % e['name'])
    if e['flags'] & 8:
        raise Refused('%s: has a data descriptor' % e['name'])
    if e['start'] != spec['library_offset'] or e['usize'] != spec['library_size']:
        raise Refused('%s: at 0x%x, %d bytes; expected 0x%x, %d bytes'
                      % (e['name'], e['start'], e['usize'], spec['library_offset'], spec['library_size']))
    if e['start'] % PAGE:
        raise Refused('%s: not page-aligned' % e['name'])
    return e


def verify(data, spec, original=None):
    """Checks a result. original: the layout of the input, whose entry offsets must be kept."""
    zip_layout = layout(data)
    if zip_layout['signing'] is not None:
        raise Refused('the result still has an APK Signing Block')
    check_alignment(zip_layout)
    e = library_entry(zip_layout, spec)
    library = data[e['start']:e['start'] + e['usize']]
    if binascii.crc32(library) & 0xffffffff != e['crc']:
        raise Refused('%s: CRC-32 does not match' % e['name'])
    for change in spec['changes']:
        expect = apply_change(bytearray.fromhex(change['before']), change)
        if library[change['window']:change['window'] + len(expect)] != expect:
            raise Refused('%s: the bytes at 0x%x are not the changed ones' % (e['name'], change['window']))
    if sha256(library) != spec['result_library_sha256']:
        raise Refused('%s: SHA-256 %s, expected %s' % (e['name'], sha256(library), spec['result_library_sha256']))
    if original is not None:
        def keys(entries):
            return [(x['name'], x['method'], x['csize'], x['usize'], x['local'], x['start']) for x in entries]
        if keys(zip_layout['entries']) != keys(original['entries']):
            raise Refused('the entries of the result differ from those of the input')
    try:
        broken = zipfile.ZipFile(io.BytesIO(bytes(data))).testzip()
    except Exception as error:  # zlib.error, EOFError, BadZipFile...: any of them is a damaged result
        raise Refused('the result does not read back as a zip file: %s' % error)
    if broken is not None:
        raise Refused('%s: CRC-32 or data damaged in the result' % broken)
    if sha256(data) != spec['result_apk_sha256']:
        raise Refused('result SHA-256 %s, expected %s' % (sha256(data), spec['result_apk_sha256']))


def apply_change(buffer, change):
    """buffer holds the window; returns it with the change applied."""
    old, new = bytes.fromhex(change['old']), bytes.fromhex(change['new'])
    at = change['offset'] - change['window']
    if len(old) != len(new) or at < 0 or at + len(old) > len(buffer) or bytes(buffer[at:at + len(old)]) != old:
        raise Refused('inconsistent change description: %s' % change['what'])
    buffer[at:at + len(new)] = new
    return bytes(buffer)


def patch(data, spec):
    """Returns (result bytes, message). Raises Refused."""
    digest = sha256(data)
    if digest == spec['result_apk_sha256']:
        verify(data, spec)
        return bytes(data), 'already changed: the input is this script\'s result; copied unchanged'
    if digest != spec['apk_sha256'] or len(data) != spec['apk_size']:
        raise Refused('the input is not %s.\n  SHA-256 %s (%d bytes)\n  expected %s (%d bytes)\n'
                      'A WebView update needs the change found again; see the head of this script.'
                      % (spec['name'], digest, len(data), spec['apk_sha256'], spec['apk_size']))
    original = layout(data)
    check_alignment(original)
    e = library_entry(original, spec)
    library = bytearray(data[e['start']:e['start'] + e['usize']])
    if sha256(library) != spec['library_sha256']:
        raise Refused('%s: SHA-256 %s, expected %s' % (e['name'], sha256(library), spec['library_sha256']))
    for change in spec['changes']:
        before = bytes.fromhex(change['before'])
        if bytes(library[change['window']:change['window'] + len(before)]) != before:
            raise Refused('%s: unexpected bytes at 0x%x (%s)' % (e['name'], change['window'], change['what']))
        library[change['window']:change['window'] + len(before)] = apply_change(bytearray(before), change)
    crc = struct.pack('<I', binascii.crc32(library) & 0xffffffff)
    out = bytearray(data)
    out[e['start']:e['start'] + e['usize']] = library
    out[e['local'] + 14:e['local'] + 18] = crc
    out[e['central'] + 16:e['central'] + 20] = crc
    if original['signing'] is not None:
        start, end = original['signing']
        removed = end - start
        eocd = original['eocd']
        out[eocd + 16:eocd + 20] = struct.pack('<I', original['cd_offset'] - removed)
        del out[start:end]
    out = bytes(out)
    verify(out, spec, original)
    return out, 'changed %d place(s) in %s' % (len(spec['changes']), e['name'])


def write_atomically(path, data):
    folder = os.path.dirname(os.path.abspath(path))
    handle, temporary = tempfile.mkstemp(prefix='.patch-webview-', dir=folder)
    try:
        with os.fdopen(handle, 'wb') as out:
            out.write(data)
        os.replace(temporary, path)
    except BaseException:
        if os.path.exists(temporary):
            os.unlink(temporary)
        raise


def main(argv, spec=WEBVIEW):
    if len(argv) == 2 and argv[0] == 'check':
        command, source, target = 'check', argv[1], None
    elif len(argv) == 3 and argv[0] == 'patch':
        command, source, target = 'patch', argv[1], argv[2]
    else:
        sys.stderr.write(__doc__.split('\n\n')[1] + '\n')
        return 64
    try:
        with open(source, 'rb') as handle:
            data = handle.read()
        result, message = patch(data, spec)
    except (OSError, Refused) as error:
        sys.stderr.write('patch-webview.py: refused: %s\n' % error)
        return 1
    if target is not None:
        if os.path.abspath(target) == os.path.abspath(source):
            sys.stderr.write('patch-webview.py: the result must not replace the input\n')
            return 1
        write_atomically(target, result)
    print('patch-webview.py: %s: %s' % (command, message))
    print('  input  %s' % sha256(data))
    print('  result %s%s' % (sha256(result), '' if target is None else ' -> ' + target))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
