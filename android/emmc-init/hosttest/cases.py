# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Maps for q20-emmc-init's reader, each with the verdict and the lines it must print."""
import os
import subprocess
import sys
import zlib

USER0, USER0_SIZE, MIB = 2883584, 27893760, 2048          # sectors (CLASSICROW; the reader has no board values)
FIRMWARE = 3145728


def build(files, extents, crc=None, first='BB2DROID-EMMC-MAP 1', device=(USER0, USER0_SIZE), pad=0):
    lines = [first, 'device /dev/emmc/user0 offset %d size %d' % device]
    lines += ['file %s bytes %d inplace 1' % item for item in files]
    lines += ['extent %s %d %d %d' % item for item in extents]
    text = ''.join(line + '\n' for line in lines)
    text += 'crc32 %08x\n' % (zlib.crc32(text.encode()) if crc is None else crc)
    return text.encode() + bytes(pad)


SYS, VEN, DATA = 1200 * MIB, 128 * MIB, 512 * MIB
BASE_FILES = [('system.img', SYS * 512), ('vendor.img', VEN * 512), ('userdata.img', DATA * 512)]
at = USER0 + 1000 * MIB
BASE_EXT = [('system.img', 0, at, 600 * MIB), ('system.img', 600 * MIB, at + 700 * MIB, 600 * MIB),
            ('vendor.img', 0, at + 1400 * MIB, VEN), ('userdata.img', 0, at + 1600 * MIB, DATA)]
FW_FILE = [('firmware.img', FIRMWARE)]
FW_EXT = [('firmware.img', 0, at + 2200 * MIB, FIRMWARE // 512)]

CASES = [
    ('three files', build(BASE_FILES, BASE_EXT), 0, ['map ok: 4 extents', 'firmware 0 bytes']),
    ('with the firmware area', build(BASE_FILES + FW_FILE, BASE_EXT + FW_EXT), 0,
     ['map ok: 5 extents', 'firmware %d bytes' % FIRMWARE]),
    ('padded with zero bytes, as in the slot', build(BASE_FILES + FW_FILE, BASE_EXT + FW_EXT, pad=12000), 0,
     ['map ok: 5 extents']),
    ('an empty slot', b'BB2DROID-EMMC-MAP-SLOT 1\n' + bytes(16000), -1, ['empty map slot']),
    ('a firmware file of another size', build(BASE_FILES + [('firmware.img', FIRMWARE + 512)],
                                              BASE_EXT + [('firmware.img', 0, at + 2200 * MIB, FIRMWARE // 512 + 1)]),
     -1, ['file line refused: file firmware.img']),
    ('a wrong crc32', build(BASE_FILES, BASE_EXT, crc=0x12345678), -1, ['crc32 wrong']),
    ('no vendor', build([BASE_FILES[0], BASE_FILES[2]], [e for e in BASE_EXT if e[0] != 'vendor.img']), -1,
     ['the map has no vendor']),
    ('overlapping extents', build(BASE_FILES, BASE_EXT[:3] + [('userdata.img', 0, at + 1400 * MIB, DATA)]), -1,
     ['overlap']),
    ('an extent past user0', build(BASE_FILES, BASE_EXT[:3] + [('userdata.img', 0, USER0 + USER0_SIZE - 10, DATA)]),
     -1, ['extent line refused']),
    ('a gap in a file', build(BASE_FILES, [BASE_EXT[0], ('system.img', 601 * MIB, at + 700 * MIB, 599 * MIB)]
                              + BASE_EXT[2:]), -1, ['system: extent at file sector']),
    ('another user0', build(BASE_FILES, BASE_EXT, device=(0, USER0_SIZE)), -1, ['user0 in the map is 0+']),
    ('the other eMMC geometry', build(BASE_FILES, BASE_EXT, device=(USER0, 27652096)), 0, ['map ok']),
    ('an unknown file', build(BASE_FILES + [('other.img', 512)], BASE_EXT), -1, ['file line refused']),
    ('a line after the crc32 line', build(BASE_FILES, BASE_EXT) + b'extent x 0 0 1\n', -1,
     ['a line after the crc32 line']),
]


def main():
    tool, work = sys.argv[1], sys.argv[2]
    failed = 0
    for n, (name, data, rc, wanted) in enumerate(CASES):
        path = os.path.join(work, 'map%d' % n)
        with open(path, 'wb') as out:
            out.write(data)
        done = subprocess.run([tool, path], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        text = done.stdout.decode() + done.stderr.decode()
        good = done.returncode == 0 and ('rc=%d ' % rc) in text and all(w in text for w in wanted)
        print('%s %s' % ('PASS' if good else 'FAIL', name))
        if not good:
            failed += 1
            print('  ' + text.replace('\n', '\n  '))
    print('emmc-init map reader: %d cases, %d failed' % (len(CASES), failed))
    sys.exit(1 if failed else 0)


main()
