# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""The installer's log, and the only way anything gets into it.

The log holds record lines `<time> <step> <key>=<value> ...` and nothing else. A record is
accepted only when its step is in STEPS, each key is allowed for that step, and each value
has the form GRAMMAR gives that key: a number of limited length, a SHA-256, a file mode, or
one word of a fixed set. There is no free text, so a serial number, PIN, IMEI, network
address, network name, user name, host name or path cannot be written, whatever the phone
answers. Text the phone prints is never copied: phone-side scripts answer in the same record
form (`B2D <step> <key>=<value> ...`), parse() keeps the records that pass and counts the rest
(logged as `dropped lines=<n>`).

The same check applies to records the installer itself writes; a value that fails there is a
programming error and raises ValueError.
"""
import os
import re
import time


def _words(*words):
    allowed = frozenset(words)
    return lambda value: value in allowed


def _number(digits):
    pattern = re.compile(r'[0-9]{1,%d}\Z' % digits)
    return lambda value: bool(pattern.match(value))


def _either(*checks):
    return lambda value: any(check(value) for check in checks)


_sha256 = re.compile(r'[0-9a-f]{64}\Z')
_crc32 = re.compile(r'[0-9a-f]{8}\Z')
_mode = re.compile(r'[d-][rwxsStT-]{9}\Z')
_release = re.compile(r'[0-9]{1,4}(\.[0-9]{1,4}){1,2}(-[a-z][a-z0-9]{0,11})?\Z')
_bit = _words('0', '1')

# Why a phone-side script failed or left something alone. Every code the scripts use is here
# (a host test compares the two).
_WHY = _words(
    'not-root', 'mkdir', 'perms', 'locked', 'usage', 'manifest', 'bad-manifest', 'no-manifest', 'name',
    'missing', 'untrusted', 'files', 'no-tool', 'random', 'write', 'unreadable', 'no-rootdata', 'chmod',
    'record', 'armed', 'enable', 'state', 'rm', 'no-card', 'size', 'mounted', 'read', 'beyond-card',
    'readback', 'noapp', 'staged-differs', 'exists', 'no-native', 'owner', 'copy', 'external',
    'not-placed', 'moved', 'unverifiable', 'changed', 'unlock',
    # the internal storage (eMMC) of the fork
    'not-file', 'prepare', 'map', 'beyond-file',
    # refusals and failures the installer itself states
    'release', 'autoroot', 'firmware', 'legacy', 'unmanaged', 'flow', 'battery', 'space', 'small-card',
    'not-confirmed', 'transport', 'phone-script', 'usb', 'key', 'cert', 'flavour', 'no-hook-asset',
    'not-bb2droid-card', 'nothing-installed', 'phone-locked',
    'no-emmc-asset', 'emmc-release', 'emmc-space', 'emmc-size', 'emmc-map', 'emmc-files')

GRAMMAR = {
    'result': _words('ok', 'fail', 'skip', 'done', 'would-act', 'refused', 'failed'),
    'why': _WHY,
    'action': _words('none', 'kept', 'created', 'set', 'cleared', 'placed', 'removed', 'left',
                     'noted-external', 'noted-none', 'written', 'verified', 'blanked'),
    'state': _words('ok', 'missing', 'differs', 'absent', 'empty', 'managed', 'unmanaged', 'set', 'unset',
                    'current', 'other', 'unrecorded', 'none', 'writing', 'updating', 'written', 'installing', 'installed', 'removing',
                    'unknown', 'locked', 'unlocked', 'present'),
    'mstate': _words('installing', 'installed', 'removing', 'none', 'bad'),
    'name': _words('bide-msm8x60', 'trustzone-msm8x60', 'sha256-file', 'boot-chooser.sh', 'start.sh',
                   'handoff-loader', 'pmem-object', 'tzwdt-state', 'physmem-read', 'boot.bundle',
                   'addon', 'channel', 'rundir', 'appdir', 'app', 'hook', 'sticky',
                   'probe', 'tools', 'firmware', 'card', 'finish', 'begin', 'remove', 'dirs', 'final',
                   'wifi-fw', 'wifi-cal', 'bt-patch', 'gpu-pm4p5', 'wifi-bt',
                   'system', 'vendor', 'userdata', 'emmc', 'emmc-map', 'emmc.map', 'bundle'),
    'node': _words('present', 'absent'),
    'found': _words('0', '1', 'noapp', 'absent', 'file'),
    'record': _words('none', 'placing', 'placed', 'external', 'removed'),
    'same': _words('0', '1', 'unknown'),
    'class': _words('same', 'other-layout', 'blank', 'foreign'),
    'command': _words('install', 'uninstall', 'status', 'logs'),
    'flavour': _words('standard', 'dev'),
    'storage': _words('sd', 'emmc'),
    'usb': _words('ok', 'override'),
    'serve': _words('running', 'stopped', 'off'),
    'rundir': _words('ok', 'bad'),
    'release': lambda value: bool(_release.match(value)),
    'version': lambda value: bool(_release.match(value)),
    'sha256': lambda value: bool(_sha256.match(value)),
    'mbr': lambda value: bool(_sha256.match(value)),
    'system': lambda value: bool(_sha256.match(value)),
    'vendor': lambda value: bool(_sha256.match(value)),
    'cert': _either(lambda value: bool(_sha256.match(value)), _words('none')),
    'header': lambda value: bool(_sha256.match(value)),
    'area': _either(lambda value: bool(_sha256.match(value)), _words('unknown')),
    'before': lambda value: bool(_mode.match(value)),
    'pct': _either(_number(3), _words('unknown')),
    'free_kb': _either(_number(9), _words('unknown')),
    'size': _number(12),
    'bytes': _number(12),
    'count': _number(6),
    'lines': _number(9),
    'assets': _number(3),
    'runs': _number(6),
    'id': _number(6),
    'seek': _number(7),
    'mib': _number(7),
    # the extent map of the internal storage: sector numbers and sizes, never a name or a path
    'offset': _number(10),
    'first': _number(10),
    'sector': _number(10),
    'sectors': _number(10),
    'inplace': _bit,
    'extents': _number(4),
    'crc32': lambda value: bool(_crc32.match(value)),
    'userdata': _number(12),
    'map': _either(lambda value: bool(_sha256.match(value)), _words('none')),
    'autoroot': _bit, 'flow': _bit, 'lock': _bit, 'mounted': _bit, 'present': _bit, 'dry': _bit,
}

_COMMON = ('result', 'why')
STEPS = {
    # answered by the phone
    'probe': _COMMON + ('autoroot',),
    'probe-firmware': ('name', 'size'),
    'probe-card': ('node',),
    'probe-battery': ('pct',),
    'probe-space': ('free_kb',),
    'probe-addon': ('state', 'mstate', 'flow', 'lock'),
    'probe-legacy': ('found',),
    'probe-others': ('count',),
    'lock': _COMMON, 'unlock': _COMMON, 'prepare': _COMMON, 'stage': _COMMON, 'unstage': _COMMON,
    'trust-stage': _COMMON, 'pre-files': _COMMON, 'done-files': _COMMON,
    'check-files': _COMMON + ('state',),
    'file': ('name', 'state'),
    'marker-key': _COMMON + ('action',),
    'firmware': _COMMON + ('name', 'sha256', 'size'),
    'sticky': _COMMON + ('state', 'action'),
    'app': _COMMON + ('state',),
    'disarm': _COMMON, 'app-check': _COMMON, 'app-record': _COMMON, 'card-state': _COMMON,
    'sticky-check': _COMMON,
    'card-manifest': ('state', 'mbr', 'system', 'vendor', 'cert'),
    'card-begin': _COMMON, 'card-done': _COMMON,
    'card': _COMMON + ('bytes', 'mounted'),
    'card-range': ('id', 'sha256'),
    'card-put': _COMMON + ('seek', 'mib'),
    'card-area': _COMMON,
    'fw-file': ('name', 'state'),
    'fw-check': _COMMON + ('header', 'area'), 'fw-compose': _COMMON + ('header', 'area'),
    'fw-manifest': ('state', 'header', 'area'),
    'fw-state': _COMMON, 'fw-begin': _COMMON, 'fw-done': _COMMON, 'fw-drop': _COMMON,
    # the internal storage (installer/phone/emmc.sh, step.sh)
    'emmc': _COMMON + ('free_kb',),
    'emmc-file': ('name', 'state', 'bytes'),
    'emmc-create': _COMMON + ('name', 'action'),
    'emmc-range': ('id', 'sha256'),
    'emmc-put': _COMMON + ('seek', 'mib'),
    'emmc-area': _COMMON,
    'emmc-device': ('offset', 'size'),
    'emmc-mfile': ('name', 'bytes', 'inplace'),
    'emmc-extent': ('name', 'first', 'sector', 'sectors'),
    'emmc-map-crc': ('crc32', 'extents'),
    'emmc-map': _COMMON + ('sha256',),
    'emmc-remove': _COMMON,
    'emmc-manifest': ('state', 'system', 'vendor', 'userdata', 'map'),
    'emmc-state': _COMMON, 'emmc-begin': _COMMON, 'emmc-done': _COMMON, 'emmc-drop': _COMMON,
    'storage': _COMMON + ('storage',), 'storage-state': _COMMON,
    'phone-lock': _COMMON + ('state',),
    'hook': _COMMON + ('found', 'record', 'same', 'action'),
    'finish': _COMMON,
    'chooser': _COMMON + ('serve', 'rundir'), 'chooser-check': _COMMON,
    'manifest': _COMMON + ('state',), 'manifest-check': _COMMON,
    'un-begin': _COMMON, 'un-dirs': _COMMON, 'un-final': _COMMON, 'un-empty': _COMMON, 'un-sticky': _COMMON,
    'leftover': ('name', 'present'),
    'leftovers': _COMMON,
    # written by the installer itself
    'run': ('command', 'version', 'dry', 'flavour', 'storage'),
    'transport': ('usb',),
    'release': ('result', 'why', 'release', 'flavour', 'assets'),
    'step': ('name', 'result', 'why'),
    'card-found': ('class', 'bytes'),
    'card-plan': ('runs', 'mib'),
    'dropped': ('lines',),
    'end': ('result', 'why'),
}

_LINE = re.compile(r'B2D ([a-z][a-z-]*)((?: [a-z][a-z0-9_]*=[^ ]+)+)\Z')


def valid(step, fields):
    """Is this record one the log may hold."""
    allowed = STEPS.get(step)
    if allowed is None or not fields:
        return False
    return all(key in allowed and key in GRAMMAR and GRAMMAR[key](value) for key, value in fields.items())


def parse(output):
    """The valid records in what a phone-side script printed, and the number of other lines.

    Returns ([(step, {key: value})], dropped). `output` is bytes.
    """
    records, dropped = [], 0
    for raw in output.split(b'\n'):
        raw = raw.rstrip(b'\r')
        if not raw:
            continue
        try:
            match = _LINE.match(raw.decode('ascii'))
        except UnicodeDecodeError:
            match = None
        fields = {}
        if match:
            for pair in match.group(2).split():
                key, value = pair.split('=', 1)
                if key in fields:
                    match = None
                    break
                fields[key] = value
        if match and valid(match.group(1), fields):
            records.append((match.group(1), fields))
        else:
            dropped += 1
    return records, dropped


class Log:
    """The log file of one run: <folder>/<command>-<date>-<time>.log (local time, no zone)."""

    def __init__(self, folder, command):
        self.path = None
        self._file = None
        if folder is None:
            return
        os.makedirs(folder, mode=0o700, exist_ok=True)
        stem = '%s-%s' % (command, time.strftime('%Y%m%d-%H%M%S'))
        number = 1
        while True:
            name = stem + ('' if number == 1 else '-%d' % number) + '.log'
            try:
                descriptor = os.open(os.path.join(folder, name), os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                break
            except FileExistsError:
                number += 1
        self.path = os.path.join(folder, name)
        self._file = os.fdopen(descriptor, 'w', encoding='ascii')

    def record(self, step, **fields):
        fields = {key: str(value) for key, value in fields.items()}
        if not valid(step, fields):
            raise ValueError('not a loggable record: %s %s' % (step, sorted(fields)))
        self._write(step, fields)

    def phone(self, records, dropped):
        """Records parse() accepted, and its count of dropped lines."""
        for step, fields in records:
            self._write(step, fields)
        if dropped:
            self.record('dropped', lines=dropped)

    def _write(self, step, fields):
        if self._file is None:
            return
        self._file.write('%s %s %s\n' % (time.strftime('%H:%M:%S'), step,
                                         ' '.join('%s=%s' % pair for pair in fields.items())))
        self._file.flush()

    def close(self):
        if self._file is not None:
            self._file.close()
            self._file = None
