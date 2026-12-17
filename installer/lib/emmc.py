# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""The installation on the internal storage (fork; docs/emmc-install.md), the parts that run on the computer.

Android's images are four files in BB10's data partition, /var/bb2droid/emmc/{system,vendor,userdata,firmware}.img,
written through the phone by installer/phone/emmc.sh. bb10/emmc-map on the phone says which eMMC sectors hold them
and proves it by reading them back. The kernel finds the files through that map, which travels in the boot bundle's
ramdisk: a release's eMMC bundle carries an empty slot for it (android/ramdisk/mk-q20-ramdisk.py --emmc-map-slot),
and fill_slot() puts the phone's map there.

The map reaches the computer as records (emmc.sh map): every line in its one allowed form, rebuilt here in emmc-map's
own format and accepted only when its CRC-32 and its SHA-256 are the ones the phone computed of the map it wrote.
"""
import hashlib
import struct
import zlib

MIB = 1 << 20
FILES = ('system', 'vendor', 'userdata', 'firmware')
FIRMWARE_BYTES = 3 * MIB
# user0, BB10's data partition: first sector and size, only for a map that reports none (an old
# emmc-map). The phone's own values are used when it reports them (docs/research/emmc.md).
USER0_DEFAULT = (2883584, 27652096)
MAP_HEADER = 'BB2DROID-EMMC-MAP 1'
MAP_SLOT_LINE = b'BB2DROID-EMMC-MAP-SLOT 1\n'
MAP_SLOT_BYTES = 16384
# writes go in runs of this many MiB; each is read back on the phone, and a run already there is not sent again
RUN_MIB = 64
DEFAULT_USERDATA_GIB = 4
MIN_USERDATA_GIB = 1
MAX_USERDATA_GIB = 12
# what is left free in BB10's data partition after the files: BB10 needs room of its own
KEEP_FREE_KIB = 1024 * 1024

# the payload blob of a boot bundle (bb10/loader/pack-bundle.py, bb10/payload/make-payload.py)
_HDR, _O_MAGIC0, _O_MAGIC1, _O_FILE, _O_SUM = 0x200, 0x004, 0x008, 0x014, 0x01C
_O_ENTRY, _O_R2, _O_NSEG, _O_SEG, _O_RT = 0x074, 0x080, 0x084, 0x0C0, 0x180
_MAGIC0, _MAGIC1, _MAX_SEG = 0x48443242, 0x424F4C42, 8
_M32 = 0xFFFFFFFF
# a newc cpio header is 110 bytes; "emmc.map" and its zero byte, padded to 4, end where the slot's data begins
_CPIO_NAME = b'emmc.map\0'
_CPIO_BEFORE = 110 + len(_CPIO_NAME) + (-(110 + len(_CPIO_NAME)) % 4)


class MapError(Exception):
    pass


def file_bytes(sizes):
    """The size of each file: {name: bytes} for system, vendor and userdata, and the firmware area."""
    out = dict(sizes)
    out['firmware'] = FIRMWARE_BYTES
    return out


def map_from_records(records):
    """The map text (bytes) rebuilt from the records of `emmc.sh map`, checked against the CRC-32 and SHA-256 the
    phone gave. Raises MapError when they differ or a record is missing."""
    lines = [MAP_HEADER]
    names = []
    extents = 0
    crc = digest = None
    for step, fields in records.all:
        if step == 'emmc-device':
            if len(lines) != 1:
                raise MapError('a second device line')
            offset = int(fields['offset'] or USER0_DEFAULT[0])
            size = int(fields['size'] or USER0_DEFAULT[1])
            if offset <= 0 or size <= 0:
                raise MapError('the map has no valid partition geometry')
            lines.append('device /dev/emmc/user0 offset %d size %d' % (offset, size))
        elif step == 'emmc-mfile':
            if fields['name'] not in FILES or fields['name'] in names or extents:
                raise MapError('a file line out of place')
            names.append(fields['name'])
            lines.append('file %s.img bytes %s inplace %s' % (fields['name'], fields['bytes'], fields['inplace']))
        elif step == 'emmc-extent':
            if fields['name'] not in names:
                raise MapError('an extent of a file the map does not list')
            extents += 1
            lines.append('extent %s.img %s %s %s' % (fields['name'], fields['first'], fields['sector'],
                                                     fields['sectors']))
        elif step == 'emmc-map-crc':
            crc = (fields['crc32'], int(fields['extents']))
        elif step == 'emmc-map' and 'sha256' in fields:
            digest = fields['sha256']
    if len(lines) < 2 or tuple(names) != FILES or crc is None or digest is None:
        raise MapError('the map is incomplete')
    text = ''.join(line + '\n' for line in lines)
    computed = '%08x' % (zlib.crc32(text.encode('ascii')) & _M32)
    text += 'crc32 %s\n' % computed
    data = text.encode('ascii')
    if crc != (computed, extents) or hashlib.sha256(data).hexdigest() != digest:
        raise MapError('the map rebuilt here is not the one the phone wrote')
    if len(data) >= MAP_SLOT_BYTES:
        raise MapError('the map is longer than the slot of the boot bundle')
    return data


def map_sizes(text):
    """{name: bytes} of the file lines of a map."""
    out = {}
    for line in text.decode('ascii').splitlines():
        words = line.split()
        if len(words) == 6 and words[0] == 'file':
            out[words[1][:-len('.img')]] = int(words[3])
    return out


def _u32(data, at):
    return struct.unpack_from('<I', data, at)[0]


def _rol1(value):
    return ((value << 1) | (value >> 31)) & _M32


def _blob_sum(blob):
    h = 0
    for at in range(0, len(blob), 4):
        if _O_RT <= at < _HDR:
            continue
        h = (_rol1(h) + (0 if at == _O_SUM else _u32(blob, at))) & _M32
    return h


def _seg_sum(data):
    data = bytes(data) + bytes(-len(data) % 4)
    h = 0
    for at in range(0, len(data), 4):
        h = (_rol1(h) + _u32(data, at)) & _M32
    return h


def fill_slot(bundle, text):
    """The boot bundle with `text` (a map) in its map slot, and the checksums of the ramdisk segment and of the
    blob recomputed as bb10/loader checks them. Nothing else changes, the length included."""
    if bundle.count(MAP_SLOT_LINE) != 1:
        raise MapError('the boot bundle has no map slot, or more than one')
    at = bundle.index(MAP_SLOT_LINE)
    if bundle[at:at + MAP_SLOT_BYTES] != MAP_SLOT_LINE + bytes(MAP_SLOT_BYTES - len(MAP_SLOT_LINE)):
        raise MapError('the map slot of the boot bundle is not empty')
    head = at - _CPIO_BEFORE
    if head < 0 or bundle[head:head + 6] != b'070701' or bundle[head + 54:head + 62] != b'%08X' % MAP_SLOT_BYTES \
            or bundle[head + 110:head + 110 + len(_CPIO_NAME)] != _CPIO_NAME:
        raise MapError('the map slot is not the file emmc.map of a cpio archive')
    if not text.startswith((MAP_HEADER + '\n').encode()) or len(text) >= MAP_SLOT_BYTES or b'\0' in text:
        raise MapError('not a map that fits the slot')
    if len(bundle) < _HDR + 4 or _u32(bundle, _O_MAGIC0) != _MAGIC0 or _u32(bundle, _O_MAGIC1) != _MAGIC1:
        raise MapError('not a boot bundle')
    size = _u32(bundle, _O_FILE)
    blob = bytearray(bundle[:size])
    if size < _HDR + 4 or size & 3 or _blob_sum(blob) != _u32(blob, _O_SUM):
        raise MapError('the header of the boot bundle does not check')
    count = _u32(blob, _O_NSEG)
    if count > _MAX_SEG:
        raise MapError('the boot bundle lists too many segments')
    out = bytearray(bundle)
    offset = size
    for index in range(count):
        dst, length, checksum = struct.unpack_from('<III', blob, _O_SEG + 16 * index)
        if _seg_sum(bundle[offset:offset + length]) != checksum:
            raise MapError('a segment of the boot bundle does not check')
        if offset <= head and at + MAP_SLOT_BYTES <= offset + length:
            if dst in (_u32(blob, _O_ENTRY), _u32(blob, _O_R2)):
                raise MapError('the map slot is not in the ramdisk segment')
            out[at:at + MAP_SLOT_BYTES] = text + bytes(MAP_SLOT_BYTES - len(text))
            struct.pack_into('<I', blob, _O_SEG + 16 * index + 8, _seg_sum(out[offset:offset + length]))
            struct.pack_into('<I', blob, _O_SUM, _blob_sum(blob))
            out[:size] = blob
            return bytes(out)
        offset += (length + 3) & ~3
    raise MapError('the map slot lies in no segment of the boot bundle')


def runs(size):
    """The runs an image of `size` bytes (a multiple of 1 MiB) is written in: [(id, first MiB, MiB)]."""
    mib = size // MIB
    return [(index, first, min(RUN_MIB, mib - first)) for index, first in enumerate(range(0, mib, RUN_MIB))]


def run_hashes(path, size):
    """SHA-256 of each run of the image at `path`."""
    out = []
    with open(path, 'rb') as image:
        for _index, _first, mib in runs(size):
            digest = hashlib.sha256()
            for _ in range(mib):
                digest.update(image.read(MIB))
            out.append(digest.hexdigest())
    return out


def run_chunks(path, first, mib):
    """The bytes of one run, in 1 MiB pieces."""
    with open(path, 'rb') as image:
        image.seek(first * MIB)
        for _ in range(mib):
            yield image.read(MIB)
