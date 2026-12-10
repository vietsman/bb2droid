#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Host tests of installer/bb2droid against a fake phone. Run by run.sh.

Nothing here runs on a phone. The fake (fake-phone/ssh, fakephone.py) is a folder and a real
ksh; what it cannot show is listed in installer/README.md.

The tests wait for nothing and measure nothing: no sleeps, no timeouts, no dependence on the
clock, on process numbers or on how fast the computer is. Log file names and the time at the
start of each log line come from the clock and are not compared.
"""
import concurrent.futures
import hashlib
import itertools
import os
import re
import shutil
import subprocess
import sys
import tempfile
import traceback
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
INSTALLER = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, INSTALLER)
import fakephone  # noqa: E402
import make_fixture_release  # noqa: E402
from lib import b2dlog, emmc as emmclib, profile, release as releaselib, sdcard_import  # noqa: E402

MIB = 1 << 20
SHELL = os.environ.get('B2D_FAKE_SH') or shutil.which('ksh') or 'ksh'
CARD_MIB = 1536
ERASE = 'erase card %d MiB\n' % CARD_MIB
UPDATE = 'update card %d MiB\n' % CARD_MIB
HOOK = fakephone.STOCK_APP + '/native/lib/libslog2.so.1'
HOOK_COUNT = 'var/rootdata/bb2droid-autostart-hook.count'
HOOK_SOURCE = os.path.join(INSTALLER, '..', 'bb10', 'autostart-hook')
ADDON = 'var/addons/bb2droid'
# Cases that are independent of each other (each has a phone folder of its own) run several at a time. That
# changes how long the tests take and nothing else.
JOBS = int(os.environ.get('B2D_TEST_JOBS') or min(8, os.cpu_count() or 2))
W = {}          # the shared folders: work, release, release2, fresh, installed; and their snapshots


def setUpModule():
    W['work'] = work = tempfile.mkdtemp(prefix='b2d-inst-')
    tool = os.path.join(work, 'sha256-file')
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c17', '-O2', '-o', tool,
                    os.path.join(INSTALLER, '..', 'bb10', 'boot-chooser', 'sha256-file.c')], check=True)
    # the autostart hook's failsafe, built for the computer: it makes the start count on a fake phone as the hook does
    W['failsafe'] = os.path.join(work, 'failsafe-test')
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c17', '-O2', '-D_DEFAULT_SOURCE', '-D_DARWIN_C_SOURCE', '-o',
                    W['failsafe'], os.path.join(HOOK_SOURCE, 'hosttest', 'failsafe-test.c'),
                    os.path.join(HOOK_SOURCE, 'failsafe.c')], check=True)
    W['release'] = os.path.join(work, 'release')
    W['release2'] = os.path.join(work, 'release2')
    make_fixture_release.make(W['release'], tool)
    make_fixture_release.make(W['release2'], tool, release='0.2.0-test', generation=2)
    W['release-emmc'] = os.path.join(work, 'release-emmc')
    make_fixture_release.make(W['release-emmc'], tool, emmc=True)
    W['fresh'] = fakephone.create(os.path.join(work, 'fresh'), SHELL, CARD_MIB)
    W['fresh-state'] = fakephone.snapshot(W['fresh'])
    phone = Phone('installed', keep=True)
    status, output = phone.run('install', '--release', W['release'], stdin=ERASE)
    if status != 0:
        raise AssertionError('the first installation on the fake phone failed:\n' + output)
    W['installed'] = phone.root
    W['installed-output'] = output
    W['installed-state'] = fakephone.snapshot(phone.root)
    W['installed-calls'] = fakephone.calls(phone.root)
    for folder, flavour in (('release', 'standard'), ('release', 'dev'), ('release2', 'standard')):
        card_plan(W[folder], flavour)       # unpacks the images into the shared cache once


def tearDownModule():
    shutil.rmtree(W['work'], ignore_errors=True)


class Phone:
    """A fake phone of its own, copied from the untouched one or from the one with an installation."""
    numbers = itertools.count(1)

    def __init__(self, source='fresh', keep=False):
        self.root = os.path.join(W['work'], 'phone-%d' % next(Phone.numbers))
        self.config = self.root + '-config'
        fakephone.clone(W[source if source != 'installed' or 'installed' in W else 'fresh'], self.root)
        self.keep = keep

    def run(self, *arguments, stdin='', env=None):
        environment = dict(os.environ, B2D_FAKE_ROOT=self.root, B2D_FAKE_SH=SHELL, PYTHONDONTWRITEBYTECODE='1',
                           BB2DROID_SSH=os.path.join(HERE, 'fake-phone', 'ssh'), BB2DROID_CONFIG_DIR=self.config,
                           **(env or {}))
        done = subprocess.run([sys.executable, os.path.join(HERE, 'driver.py')] + list(arguments),
                              input=stdin.encode(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=environment)
        return done.returncode, done.stdout.decode('utf-8', 'replace')

    def install(self, *arguments, stdin=ERASE, release='release', env=None):
        return self.run('install', '--release', W[release], *arguments, stdin=stdin, env=env)

    def path(self, relative):
        return os.path.join(self.root, relative)

    def read(self, relative):
        with open(self.path(relative), 'rb') as data:
            return data.read()

    def write(self, relative, data, mode=0o644):
        os.makedirs(os.path.dirname(self.path(relative)), exist_ok=True)
        with open(self.path(relative), 'wb') as target:
            target.write(data)
        os.chmod(self.path(relative), mode)

    def manifest(self):
        return self.read(ADDON + '/manifest').decode().replace(self.root, '')

    def state(self, card=True):
        return fakephone.snapshot(self.root, card)

    def knob(self, name, text=None):
        fakephone.knob(self.root, name, text)

    def fail(self, pattern, nth, mode):
        self.knob('fail-count')
        self.knob('fail', '%s\n%d\n%s\n' % (pattern, nth, mode))

    def no_fail(self):
        self.knob('fail')
        self.knob('fail-count')

    def calls(self):
        return fakephone.calls(self.root)

    def hook_start(self, key='free'):
        """One start of the autostart hook's failsafe against this phone's start count: (verdict, count)."""
        done = subprocess.run([W['failsafe'], 'start', self.path(HOOK_COUNT), key], stdout=subprocess.PIPE, check=True)
        fields = dict(word.split('=') for word in done.stdout.decode().splitlines()[-1].split()[1:])
        return fields['verdict'], int(fields['count'])

    def shell(self, command, stdin=b''):
        """Run a command in the fake phone's root shell: (exit status, standard output, standard error)."""
        environment = dict(os.environ, B2D_FAKE_ROOT=self.root, B2D_FAKE_SH=SHELL)
        done = subprocess.run([os.path.join(HERE, 'fake-phone', 'ssh'), command], input=stdin, env=environment,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        return done.returncode, done.stdout.decode(), done.stderr.decode()

    def logs(self):
        """Every line of every log this phone's runs wrote."""
        lines = []
        folder = os.path.join(self.config, 'logs')
        for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
            with open(os.path.join(folder, name), encoding='ascii') as log:
                lines += log.read().splitlines()
        return lines

    def remove(self):
        shutil.rmtree(self.root, ignore_errors=True)
        shutil.rmtree(self.config, ignore_errors=True)


def card_plan(folder, flavour='standard'):
    chosen = releaselib.Release(folder, flavour)
    cache = os.path.join(W['work'], 'plan-cache')
    quiet = lambda _text: None  # noqa: E731
    return sdcard_import.build_plan(CARD_MIB * MIB, chosen.image('system.img', cache, quiet),
                                    chosen.image('vendor.img', cache, quiet))


def parts_of(layout):
    """The four partitions of a layout."""
    (parts,) = [value for value in layout.values() if isinstance(value, list) and value and 'start_mib' in value[0]]
    return parts


def card_differences(root, folder, flavour='standard'):
    """The runs of the plan that the card file does not hold."""
    wrong = []
    with open(os.path.join(root, 'dev/emmc/sd0'), 'rb') as card:
        for run in card_plan(folder, flavour)['runs']:
            card.seek(run['dev_mib'] * MIB)
            if hashlib.sha256(card.read(run['mib'] * MIB)).hexdigest() != run['sha256']:
                wrong.append(run['what'])
    return wrong


SLOTS = ('wifi-fw', 'wifi-cal', 'bt-patch', 'gpu-pm4p5')
SLOT_PATHS = {'wifi-fw': 'lib/firmware/bcm/firmware_bcm4334.bin', 'wifi-cal': fakephone.CAL,
              'bt-patch': 'lib/firmware/bluetooth/BCM_BCM4334_R044_Nevada.hcd',
              'gpu-pm4p5': fakephone.GPU + 'pm4_microcode_a225_v2.fw'}
# the note when the GPU microcode is not copied, after "<what> <state>, so it was not copied."
GPU_NOTE = ('This has no effect on this phone\'s GPU unless the kernel switch board_q20_gpu.chipid is changed from '
            'its default to give patch level 5.')


def radio(*slots, cal='classicrow_7'):
    """{slot: bytes} of the fake phone's stand-ins for those slots (wifi-cal: of that variant)."""
    files = fakephone.radio_files()
    return {slot: files[SLOT_PATHS[slot] % cal if slot == 'wifi-cal' else SLOT_PATHS[slot]] for slot in slots}


def read_area(root, where=('dev/emmc/sd0', MIB)):
    """The card's firmware area, read the way Android reads it (the format is at the top of phone/firmware.sh), and
    checked to have exactly that format: {slot: bytes}, or None when the area does not start with the first line.
    `where`: the file and the offset of the area (on the internal storage, firmware.img from its start)."""
    with open(os.path.join(root, where[0]), 'rb') as card:
        card.seek(where[1])
        area = card.read(3 * MIB)
    if not area.startswith(b'bb2droid-firmware-area 1\n'):
        return None
    text, end, rest = area[:4096].partition(b'end\n')
    assert end and rest == bytes(len(rest)), 'zeros after the last line of the header'
    files, offset, slots = {}, 4096, []
    for line in text.decode('ascii').splitlines()[1:]:
        slot, start, size, sha256 = line.split()
        start, size = int(start), int(size)
        assert start == offset, 'each file at the next multiple of 4096'
        files[slot] = area[start:start + size]
        assert hashlib.sha256(files[slot]).hexdigest() == sha256, slot
        offset = start + (size + 4095) // 4096 * 4096
        assert area[start + size:offset] == bytes(offset - start - size), 'zeros up to the next file'
        slots.append(slot)
    assert slots == [slot for slot in SLOTS if slot in files], 'files in slot order'
    assert area[offset:] == bytes(len(area) - offset), 'zeros to the end of the area'
    return files


WRITES = re.compile(r'sh -s (lock|prepare|stage|pre-files|install|done-files|marker-key|sticky|card-begin|card-done|'
                    r'compose|fw-begin|fw-done|fw-drop|'
                    r'app|app-record|disarm|finish|hook-note|hook-place|hook-remove|un-|trust-stage|unstage|unlock|'
                    r'emmc-begin|emmc-done|emmc-drop|storage |bundle)'
                    r'|cat >|card\.sh (put|unmount|area)|emmc\.sh (create|put|zero|area|map|quickmap|remove)')


def writing_calls(calls):
    return [call for call in calls if WRITES.search(call) and not call.startswith('sh -s sticky-check')
            and not call.startswith('sh -s app-check')]


class Case(unittest.TestCase):
    maxDiff = None

    def phone(self, source='fresh'):
        phone = Phone(source)
        self.addCleanup(phone.remove)
        return phone

    def each(self, cases, work, name=str):
        """Run work(case) for every case, JOBS at a time, and report each as a subtest."""
        def guarded(case):
            try:
                work(case)
            except AssertionError as problem:
                return str(problem) or 'failed'
            except Exception:       # noqa: BLE001 - reported below, in the test's own thread
                return traceback.format_exc()
            return None
        with concurrent.futures.ThreadPoolExecutor(max_workers=JOBS) as pool:
            results = list(pool.map(guarded, cases))
        for case, result in zip(cases, results):
            with self.subTest(case=name(case)):
                if result is not None:
                    self.fail(result)

    def assertSame(self, before, after, what):
        if 'dev/emmc/sd0' not in after:         # compared without the card
            before = {path: entry for path, entry in before.items() if path != 'dev/emmc/sd0'}
        self.assertEqual(fakephone.difference(before, after), [], what)

    def assertRefused(self, result, text=None):
        status, output = result
        self.assertEqual(status, 3, output)
        self.assertIn('REFUSED', output)
        if text:
            self.assertIn(text, output)


class FreshInstall(Case):
    def test_everything_is_in_place(self):
        root = W['installed']
        with open(os.path.join(root, ADDON, 'manifest')) as source:
            manifest = source.read().replace(root, '')
        self.assertIn('\nstate=installed\n', manifest)
        self.assertIn('\nrelease=0.1.0-test\n', manifest)
        chosen = releaselib.Release(W['release'], 'standard')
        for role, relative in (('sha256-file', 'data/sha256-file'), ('boot-chooser.sh', 'data/boot-chooser.sh'),
                               ('start.sh', 'init/start.sh'), ('handoff-loader', 'data/handoff-loader'),
                               ('pmem-object', 'data/pmem-object'), ('tzwdt-state', 'data/tzwdt-state'),
                               ('physmem-read', 'data/physmem-read'), ('boot.bundle', 'state/boot.bundle')):
            with open(os.path.join(root, ADDON, relative), 'rb') as placed:
                self.assertEqual(hashlib.sha256(placed.read()).hexdigest(), chosen.sha256(role), role)
            self.assertIn('file /%s/%s sha256=%s' % (ADDON, relative, chosen.sha256(role)), manifest)
        self.assertEqual(card_differences(root, W['release']), [])
        self.assertTrue(os.path.isdir(os.path.join(root, 'apps', make_fixture_release.DNAME)))
        self.assertFalse(os.path.exists(os.path.join(root, ADDON, 'state/disable')), 'the chooser is on')
        with open(os.path.join(root, ADDON, 'state/settings'), 'rb') as settings:
            self.assertIn(b'armed=0', settings.read())
        self.assertFalse(os.path.exists(os.path.join(root, ADDON, 'stage')), 'the stage folder is gone')
        self.assertFalse(os.path.exists(os.path.join(root, ADDON, 'lock')), 'the lock is released')
        self.assertFalse(os.path.exists(os.path.join(root, HOOK)), 'no hook without --with-autostart')
        self.assertTrue(os.stat(os.path.join(root, 'var/rootdata')).st_mode & 0o1000, 'sticky bit')
        self.assertEqual(os.stat(os.path.join(root, ADDON, 'manifest')).st_mode & 0o777, 0o600)
        self.assertIn('ERASED: THE WHOLE CARD', W['installed-output'])
        self.assertIn('open BlackBerry World once', W['installed-output'])
        self.assertNotIn('could not be released', W['installed-output'])

    def test_the_chooser_finds_what_it_needs(self):
        # The chooser does not make its run folder: without it a start of Android stops at the export.
        root = W['installed']
        self.assertTrue(os.path.isdir(os.path.join(root, 'var/rootdata/bb2droid')), 'the run folder')
        folder = os.stat(os.path.join(root, 'var/rootdata/bb2droid'))
        self.assertEqual(folder.st_mode & 0o7777, 0o755)
        self.assertRegex(self.manifest_of(root), r'(?m)^dir /var/rootdata/bb2droid created=1$')
        # its app service is started at the end of the installation and not only at the next start of BB10
        calls = W['installed-calls']
        self.assertEqual(calls[calls.index('sh -s finish') + 1], 'sh -s chooser-check')
        self.assertIn('Boot Chooser app on the BB10 home screen (its service is running)', W['installed-output'])
        self.assertNotIn('WARNING', W['installed-output'])
        self.assertTrue(os.path.isdir(os.path.join(root, 'pps/services/bb2droid')), 'the app channel')
        phone = self.phone('installed')
        status, output, _errors = phone.shell('sh /var/addons/bb2droid/data/boot-chooser.sh status')
        self.assertEqual(status, 0)
        self.assertIn('run folder (tzwdt state): OK', output)
        self.assertIn('serve: pid ', output)
        self.assertIn('chooser result=ok serve=running rundir=ok', '\n'.join(self.installed_log()))

    @staticmethod
    def manifest_of(root):
        with open(os.path.join(root, ADDON, 'manifest')) as source:
            return source.read().replace(root, '')

    @staticmethod
    def installed_log():
        folder = os.path.join(W['installed'] + '-config', 'logs')
        lines = []
        for name in sorted(os.listdir(folder)):
            with open(os.path.join(folder, name), encoding='ascii') as log:
                lines += [line.split(' ', 1)[1] for line in log.read().splitlines()]
        return lines

    def test_the_table_is_written_last(self):
        puts = [call.split()[3:5] for call in W['installed-calls'] if ' put ' in call]
        self.assertEqual(puts[0], ['0', '1'], 'MiB 0 is zeroed first')
        self.assertEqual(puts[-1], ['0', '1'], 'and written with the table last')
        middle = [int(start) for start, _count in puts[1:-1]]
        self.assertEqual(middle, sorted(middle), 'one stream in rising order')
        self.assertTrue(middle and min(middle) > 0)
        self.assertFalse(any('skip=' in call for call in W['installed-calls']))

    def test_nothing_is_written_before_the_confirmation(self):
        before = W['installed-state']
        fresh = self.phone()
        for answer in ('', 'yes\n', 'erase card\n', 'ERASE CARD %d MIB\n' % CARD_MIB):
            self.assertRefused(fresh.install(stdin=answer), 'Not confirmed')
            self.assertEqual(W['fresh-state']['dev/emmc/sd0'], fresh.state()['dev/emmc/sd0'], 'card untouched')
            self.assertFalse(any(' put ' in call or 'card-begin' in call for call in fresh.calls()))
        self.assertEqual(fresh.install()[0], 0, 'and the run continues once confirmed')
        self.assertSame(before, fresh.state(), 'same end state as an uninterrupted installation')

    def test_dry_run_changes_nothing(self):
        phone = self.phone()
        status, output = phone.install('--dry-run', stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('would be done (dry run)', output)
        self.assertSame(W['fresh-state'], phone.state(), 'dry run on an untouched phone')
        self.assertEqual(writing_calls(phone.calls()), [])


class SecondRun(Case):
    def test_second_run_changes_nothing(self):
        phone = self.phone('installed')
        status, output = phone.install(stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('Nothing to do', output)
        self.assertSame(W['installed-state'], phone.state(), 'second run')
        self.assertEqual(writing_calls(phone.calls()[len(W['installed-calls']):]), [])

    def test_dry_run_on_an_installed_phone(self):
        phone = self.phone('installed')
        status, output = phone.install('--dry-run', stdin='')
        self.assertEqual(status, 0, output)
        self.assertNotIn('would be done', output)
        self.assertSame(W['installed-state'], phone.state(), 'dry run')


class Service(Case):
    """The chooser's app service at the end of an installation."""

    def test_update_starts_the_service_again(self):
        phone = self.phone('installed')
        status, output = phone.install(release='release2', stdin=UPDATE)
        self.assertEqual(status, 0, output)
        calls = phone.read(ADDON + '/state/chooser-calls').decode().split('\n')
        # turned off for the update (which stops the service), turned on, started, asked
        after = calls[calls.index('disable'):]
        self.assertEqual([call for call in after if call in ('enable', 'serve', 'status')], ['enable', 'serve', 'status'])
        self.assertTrue(os.path.exists(phone.path(ADDON + '/state/serve.pid')))
        self.assertIn('(its service is running)', output)

    def test_a_chooser_the_user_turned_off_stays_off(self):
        phone = self.phone('installed')
        self.assertEqual(phone.shell('sh /var/addons/bb2droid/data/boot-chooser.sh disable')[0], 0)
        status, output = phone.install(release='release2', stdin=UPDATE)
        self.assertEqual(status, 0, output)
        self.assertTrue(os.path.exists(phone.path(ADDON + '/state/disable')))
        self.assertFalse(os.path.exists(phone.path(ADDON + '/state/serve.pid')), 'no service while turned off')
        self.assertIn('was turned off before this run and was left off', output)
        self.assertNotIn('its service is running', output)
        self.assertIn('chooser result=ok serve=off rundir=ok', '\n'.join(phone.logs()))

    def test_a_service_that_does_not_come_up_is_said(self):
        phone = self.phone()
        phone.knob('serve-fails', '')
        status, output = phone.install()
        self.assertEqual(status, 0, output)
        self.assertIn('did not start now', output)
        self.assertIn('restart the phone before you use the app', output)
        self.assertNotIn('its service is running', output)
        self.assertIn('chooser result=ok serve=stopped rundir=ok', '\n'.join(phone.logs()))

    def test_a_lock_that_cannot_be_released_is_said(self):
        phone = self.phone()
        # this phone's rm refuses the lock folder
        os.unlink(phone.path('bin/rm'))
        phone.write('bin/rm', b'#!/bin/sh\ncase "$*" in */lock) exit 1 ;; esac\nexec /bin/rm "$@"\n', 0o755)
        status, output = phone.install()
        self.assertEqual(status, 0, output)
        self.assertIn('The lock on the phone could not be released; the next run needs --break-lock', output)
        self.assertIn('unlock result=fail why=unlock', '\n'.join(phone.logs()))
        self.assertTrue(os.path.isdir(phone.path(ADDON + '/lock')))
        self.assertRefused(phone.install(stdin=''), '--break-lock')


# One fault per step of the installation. Each: (name, pattern of the phone command, which match, how it fails).
# `before`: the command never ran. `after`: it ran and its answer was lost. `half`: half of its input arrived.
FAULTS = (
    ('lock', r'^sh -s lock', 1, 'after'),
    ('prepare', r'^sh -s prepare', 1, 'after'),
    ('tools-upload', r'cat > \S+/stage/handoff-loader', 1, 'half'),
    ('tools-upload-last', r'cat > \S+/stage/manifest', 1, 'after'),
    ('tools-pre', r'^sh -s pre-files', 1, 'after'),
    ('tools-place', r'^sh -s install$', 1, 'half'),
    ('tools-placed', r'^sh -s install$', 1, 'after'),
    ('tools-done', r'^sh -s done-files', 1, 'before'),
    ('marker-key', r'^sh -s marker-key', 1, 'before'),
    ('firmware', r'^sh -s firmware', 1, 'before'),
    ('sticky', r'^sh -s sticky$', 1, 'after'),
    ('card-stage', r'cat > \S+/stage/card\.sh', 1, 'half'),
    ('card-begin', r'^sh -s card-begin', 1, 'after'),
    ('card-unmount', r'card\.sh unmount', 1, 'before'),
    ('card-zero', r'card\.sh put 0 1 ', 1, 'after'),
    ('card-data', r'card\.sh put 260 ', 1, 'half'),
    ('card-data-2', r'card\.sh put 264 ', 1, 'before'),
    ('card-table', r'card\.sh put 0 1 ', 2, 'before'),
    ('card-table-written', r'card\.sh put 0 1 ', 2, 'after'),
    ('card-done', r'^sh -s card-done', 1, 'before'),
    ('app-upload', r'cat > \S+/stage/boot-chooser\.bar', 1, 'half'),
    ('app-install', r'^sh -s app$', 1, 'after'),
    ('app-record', r'^sh -s app-record', 1, 'before'),
    ('hook', r'^sh -s hook-probe', 1, 'before'),
    ('finish', r'^sh -s finish', 1, 'before'),
    ('finished', r'^sh -s finish', 1, 'after'),
    ('wifi-bt-check', r'^sh -s check ', 1, 'before'),
    ('wifi-bt-stage', r'cat > \S+/stage/card\.sh', 2, 'half'),
    ('wifi-bt-compose', r'^sh -s compose ', 1, 'half'),
    ('wifi-bt-begin', r'^sh -s fw-begin', 1, 'after'),
    ('wifi-bt-write', r'card\.sh area ', 1, 'after'),
    ('wifi-bt-done', r'^sh -s fw-done', 1, 'before'),
    ('app-lock', r'^sh -s phone-lock', 1, 'before'),
)


class Resume(Case):
    def interrupted(self, fault, *arguments):
        _name, pattern, nth, mode = fault
        phone = self.phone()
        phone.fail(pattern, nth, mode)
        status, output = phone.install(*arguments)
        self.assertEqual(status, 4, output)
        self.assertIn('FAILED', output)
        phone.no_fail()
        return phone

    def test_resume_after_a_failure_in_each_step(self):
        def resume(fault):
            phone = self.interrupted(fault)
            # The lock of the interrupted run may be left (the connection was gone); that is said, not guessed.
            status, output = phone.install()
            if status == 3:
                self.assertIn('--break-lock', output)
                status, output = phone.install('--break-lock')
            self.assertEqual(status, 0, output)
            self.assertSame(W['installed-state'], phone.state(), 'state after resuming from ' + fault[0])
            self.assertEqual(card_differences(phone.root, W['release']), [])
        self.each(FAULTS, resume, lambda fault: fault[0])

    def test_uninstall_after_a_failure_in_each_step(self):
        def remove(fault):
            phone = self.interrupted(fault)
            status, output = phone.run('uninstall')
            if status == 3:
                self.assertIn('--break-lock', output)
                status, output = phone.run('uninstall', '--break-lock')
            self.assertEqual(status, 0, output)
            self.assertSame(W['fresh-state'], phone.state(card=False), 'phone after removing from ' + fault[0])
        self.each(FAULTS, remove, lambda fault: fault[0])

    def test_app_installer_failure_then_resume(self):
        phone = self.phone()
        phone.knob('installer-fails', '')
        status, output = phone.install()
        self.assertEqual(status, 4, output)
        self.assertIn('Installing the Boot Chooser app failed', output)
        self.assertTrue(os.path.exists(phone.path(ADDON + '/state/disable')), 'the chooser stays off until the end')
        phone.knob('installer-fails')
        status, output = phone.install(stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('card      already in place', output)
        self.assertSame(W['installed-state'], phone.state(), 'state after the app step succeeded')

    def test_lock(self):
        phone = self.phone('installed')
        os.mkdir(phone.path(ADDON + '/lock'))
        before = phone.state()
        self.assertRefused(phone.install(stdin=''), '--break-lock')
        self.assertRefused(phone.run('uninstall'), '--break-lock')
        self.assertSame(before, phone.state(), 'a held lock')
        status, output = phone.install('--break-lock', stdin='')
        self.assertEqual(status, 0, output)


class Uninstall(Case):
    def test_uninstall_after_a_full_installation(self):
        phone = self.phone('installed')
        card = phone.state()['dev/emmc/sd0']
        status, output = phone.run('uninstall', '--dry-run')
        self.assertEqual(status, 0, output)
        self.assertSame(W['installed-state'], phone.state(), 'uninstall --dry-run')
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('Nothing of bb2droid is left on the phone', output)
        self.assertIn("copies of BB10's Wi-Fi, Bluetooth and GPU files on the card cleared", output)
        self.assertSame(W['fresh-state'], phone.state(card=False), 'phone after uninstall')
        # the card is left as it is, apart from the copies of the phone's Wi-Fi, Bluetooth and GPU files
        self.assertNotEqual(card, phone.state()['dev/emmc/sd0'])
        self.assertEqual(card_differences(phone.root, W['release']), [], 'the partitions are left as they are')
        self.assertIsNone(read_area(phone.root))
        with open(phone.path('dev/emmc/sd0'), 'rb') as data:
            data.seek(MIB)
            self.assertEqual(data.read(3 * MIB), bytes(3 * MIB), 'the firmware area is zeros')
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('Nothing on this phone was installed by this installer', output)
        self.assertSame(W['fresh-state'], phone.state(card=False), 'second uninstall')

    def test_interrupted_uninstall_is_run_again(self):
        def again(case):
            pattern, mode = case
            phone = self.phone('installed')
            phone.fail(pattern, 1, mode)
            status, output = phone.run('uninstall')
            self.assertEqual(status, 4, output)
            phone.no_fail()
            status, output = phone.run('uninstall')
            if status == 3:
                status, output = phone.run('uninstall', '--break-lock')
            self.assertEqual(status, 0, output)
            self.assertSame(W['fresh-state'], phone.state(card=False), 'phone after the second uninstall')
        # `sh -s ` with nothing after the blank is device-remove.sh
        steps = (r'^sh -s un-begin', r'^sh -s hook-remove', r'^sh -s fw-state', r'card\.sh put 1 3 ', r'^sh -s fw-drop',
                 r'^sh -s un-sticky', r'^sh -s $', r'^sh -s un-dirs', r'^sh -s un-final')
        self.each([(pattern, mode) for pattern in steps for mode in ('before', 'after')], again,
                  lambda case: '%s %s' % case)

    def test_sticky_bit_that_was_already_set_is_kept(self):
        phone = self.phone()
        os.chmod(phone.path('var/rootdata'), 0o1777)
        before = phone.state(card=False)
        self.assertEqual(phone.install()[0], 0)
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('the installer did not set it', output)
        self.assertSame(before, phone.state(card=False), 'phone after uninstall')

    def test_blank_card(self):
        phone = self.phone('installed')
        self.assertRefused(phone.run('uninstall', '--blank-card', stdin='yes\n'), 'Not confirmed')
        self.assertEqual(card_differences(phone.root, W['release']), [], 'card untouched without the phrase')
        status, output = phone.run('uninstall', '--blank-card', stdin='blank card %d MiB\n' % CARD_MIB)
        if status == 3:         # the refused run above left `state=removing`, not the lock
            self.fail(output)
        self.assertEqual(status, 0, output)
        self.assertIn('data blocks stay readable', output)
        layout = card_plan(W['release'])['layout']
        with open(phone.path('dev/emmc/sd0'), 'rb') as card:
            self.assertEqual(card.read(MIB), bytes(MIB), 'the table is gone')
            for part in parts_of(layout):
                card.seek(part['start_mib'] * MIB)
                self.assertEqual(card.read(MIB), bytes(MIB), 'start of a partition')
        self.assertSame(W['fresh-state'], phone.state(card=False), 'phone after uninstall --blank-card')

    def test_blank_card_refuses_a_card_that_is_not_ours(self):
        phone = self.phone('installed')
        with open(phone.path('dev/emmc/sd0'), 'r+b') as card:
            card.seek(440)
            card.write(b'\x11\x22\x33\x44')
        before = phone.state()['dev/emmc/sd0']
        self.assertRefused(phone.run('uninstall', '--blank-card', stdin='blank card %d MiB\n' % CARD_MIB),
                           'not a bb2droid card')
        self.assertEqual(before, phone.state()['dev/emmc/sd0'])
        self.assertEqual(phone.run('uninstall')[0], 0)


class Hook(Case):
    FOREIGN = b'a hook somebody else placed\n'

    def test_foreign_hook_is_left_alone(self):
        for arguments in ((), ('--with-autostart',)):
            with self.subTest(arguments=arguments):
                phone = self.phone()
                phone.write(HOOK, self.FOREIGN, 0o755)
                phone.write(HOOK_COUNT, b'2\n', 0o600)     # a start count next to it is that hook's too
                before = phone.state(card=False)
                status, output = phone.install(*arguments)
                self.assertEqual(status, 0, output)
                self.assertIn('did not place is on the phone', output)
                self.assertEqual(phone.read(HOOK), self.FOREIGN)
                self.assertEqual(phone.read(HOOK_COUNT), b'2\n')
                self.assertRegex(phone.manifest(), r'(?m)^hook \S+ state=external')
                status, output = phone.run('uninstall')
                self.assertEqual(status, 0, output)
                self.assertIn('AUTOSTART HOOK LEFT IN PLACE', output)
                self.assertIn('an autostart hook', output.split('Still on the phone:')[1])
                self.assertEqual(phone.read(HOOK), self.FOREIGN)
                self.assertSame(before, phone.state(card=False), 'phone after uninstall')

    def test_hook_is_placed_only_on_request_and_removed_again(self):
        phone = self.phone()
        before = phone.state(card=False)
        status, output = phone.install('--with-autostart')
        self.assertEqual(status, 0, output)
        self.assertEqual(hashlib.sha256(phone.read(HOOK)).hexdigest(),
                         releaselib.Release(W['release'], 'standard').sha256('autostart-hook'))
        self.assertRegex(phone.manifest(), r'(?m)^hook \S+ state=placed')
        installed = phone.state()
        status, output = phone.install('--with-autostart', stdin='')
        self.assertEqual(status, 0, output)
        self.assertSame(installed, phone.state(), 'second run with the hook')
        status, output = phone.install(stdin='')
        self.assertEqual(status, 0, output)
        self.assertSame(installed, phone.state(), 'a run without the flag does not take the hook away')
        # two starts of BB10 that the boot chooser did not confirm: the hook keeps its start count
        self.assertEqual(phone.hook_start(), ('start', 1))
        self.assertEqual(phone.hook_start(), ('start', 2))
        counted = phone.state()
        status, output = phone.install('--with-autostart', stdin='')
        self.assertEqual(status, 0, output)
        self.assertSame(counted, phone.state(), 'a run with the hook in place leaves its start count')
        status, output = phone.run('uninstall', '--keep-hook', '--dry-run')
        self.assertEqual(status, 0, output)
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('autostart hook removed', output)
        self.assertFalse(os.path.exists(phone.path(HOOK_COUNT)), 'the start count goes with the hook')
        self.assertIn('Nothing of bb2droid is left on the phone.', output)
        self.assertSame(before, phone.state(card=False), 'phone after uninstall')

    def test_hook_changed_since_the_installation_is_left(self):
        phone = self.phone()
        self.assertEqual(phone.install('--with-autostart')[0], 0)
        phone.write(HOOK, b'replaced after the installation\n', 0o755)
        status, output = phone.install(stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('not the one this installer placed any more', output)
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('AUTOSTART HOOK LEFT IN PLACE: the file is not the one the installer placed any more', output)
        self.assertEqual(phone.read(HOOK), b'replaced after the installation\n')
        self.assertFalse(os.path.exists(phone.path(ADDON)))

    def test_keep_hook(self):
        phone = self.phone()
        self.assertEqual(phone.install('--with-autostart')[0], 0)
        placed = phone.read(HOOK)
        self.assertEqual(phone.hook_start(), ('start', 1))
        status, output = phone.run('uninstall', '--keep-hook')
        self.assertEqual(status, 0, output)
        self.assertEqual(phone.read(HOOK), placed)
        self.assertEqual(phone.read(HOOK_COUNT), b'1\n', 'the start count stays with the hook it belongs to')
        self.assertIn('its start count', output.split('Still on the phone:')[1])

    def test_a_start_count_left_by_an_earlier_hook_is_deleted_when_placing(self):
        phone = self.phone()
        fresh = phone.state(card=False)
        phone.write(HOOK_COUNT, b'3\n', 0o600)
        self.assertEqual(phone.hook_start(), ('off', 3))
        status, output = phone.install('--with-autostart')
        self.assertEqual(status, 0, output)
        self.assertFalse(os.path.exists(phone.path(HOOK_COUNT)))
        self.assertEqual(phone.hook_start(), ('start', 1), 'the new hook does not start switched off')
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertSame(fresh, phone.state(card=False), 'phone after uninstall')

    def test_a_start_count_alone_is_named_as_left_over(self):
        phone = self.phone()
        phone.write(HOOK_COUNT, b'1\n', 0o600)
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('left as it is: an autostart hook (libslog2.so.1 in the stock app sys.smartcardnfcdriver) or '
                      'its start count', output)
        self.assertEqual(phone.read(HOOK_COUNT), b'1\n')

    def test_failsafe_host_test(self):
        """The failsafe's own host test (bb10/autostart-hook/hosttest), run here so that it runs with this suite."""
        done = subprocess.run(['sh', os.path.join(HOOK_SOURCE, 'hosttest', 'run.sh'), os.path.join(W['work'], 'hook')],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        output = done.stdout.decode('utf-8', 'replace')
        self.assertEqual(done.returncode, 0, output)
        self.assertRegex(output.splitlines()[-1], r'^failsafe-test PASS=[1-9][0-9]* FAIL=0$', output)

    def test_interrupted_placing_is_finished(self):
        phone = self.phone('installed')
        phone.fail(r'^sh -s hook-place', 1, 'half')
        status, output = phone.install('--with-autostart', stdin='')
        self.assertEqual(status, 4, output)
        phone.no_fail()
        status, output = phone.install('--with-autostart', '--break-lock', stdin='')
        self.assertEqual(status, 0, output)
        self.assertRegex(phone.manifest(), r'(?m)^hook \S+ state=placed')
        self.assertEqual(phone.run('uninstall')[0], 0)
        self.assertFalse(os.path.exists(phone.path(HOOK)))

    def test_no_stock_app_no_hook(self):
        phone = self.phone()
        shutil.rmtree(phone.path(fakephone.STOCK_APP))
        before = phone.state()
        self.assertRefused(phone.install('--with-autostart'), 'sys.smartcardnfcdriver')
        self.assertSame(before, phone.state(), 'refused before any change')


class RadioFiles(Case):
    """BB10's own Wi-Fi, Bluetooth and GPU files: checked and copied on the phone into the card's firmware area."""
    ALL = radio(*SLOTS)

    def installed(self, change=None, *arguments, env=None):
        """A fresh phone, changed, then installed on: (phone, output)."""
        phone = self.phone()
        if change:
            change(phone)
        status, output = phone.install(*arguments, env=env)
        self.assertEqual(status, 0, output)
        return phone, output

    @staticmethod
    def link(phone, *variants):
        """BB10's links in /var/wlan to calibration files: one per variant named (none: no link)."""
        for name in os.listdir(phone.path('var/wlan')):
            if name.startswith('bcm_cfg'):
                os.unlink(phone.path('var/wlan/' + name))
        for number, variant in enumerate(variants):
            os.symlink(phone.path(fakephone.CAL % variant), phone.path('var/wlan/bcm_cfg%d.ini' % number))

    def test_the_files_are_in_the_firmware_area(self):
        self.assertEqual(read_area(W['installed']), self.ALL)
        log = '\n'.join(FreshInstall.installed_log())
        for slot in SLOTS:
            self.assertIn('fw-file name=%s state=ok' % slot, log)
        self.assertIn('step name=wifi-bt result=done', log)
        self.assertRegex(FreshInstall.manifest_of(W['installed']),
                         r'(?m)^firmware - state=written header=[0-9a-f]{64} area=[0-9a-f]{64}$')
        self.assertIn("BB10's own firmware files were copied on the phone", W['installed-output'])
        self.assertEqual(card_differences(W['installed'], W['release']), [], 'the partitions are as the plan says')
        calls = W['installed-calls']
        self.assertLess(calls.index(next(call for call in calls if call.startswith('sh -s card-done'))),
                        calls.index(next(call for call in calls if call.startswith('sh -s compose'))), 'after the card')
        self.assertLess(calls.index(next(call for call in calls if 'card.sh area' in call)),
                        calls.index('sh -s app'), 'before the app')

    def test_nothing_of_the_files_passes_through_the_computer(self):
        phone = self.phone()
        phone.knob('record-answers', '')
        status, output = phone.install()
        self.assertEqual(status, 0, output)
        self.assertEqual(read_area(phone.root), self.ALL)
        answers = phone.read('.fake/answers')
        self.assertIn(b'B2D fw-file name=wifi-fw state=ok', answers, 'the phone\'s answers were recorded')
        here = output.encode()
        for folder, _dirs, names in os.walk(phone.config):
            for name in names:
                with open(os.path.join(folder, name), 'rb') as data:
                    here += data.read()
        for path, data in fakephone.radio_files().items():
            middle = len(data) // 2
            for piece in (data[:64], data[middle:middle + 64], data[-64:]):
                self.assertNotIn(piece, answers, path)
                self.assertNotIn(piece, here, path)
        self.assertFalse(any('/lib/firmware' in call or '/usr/lib/graphics' in call for call in phone.calls()),
                         'no command names a file of BB10')
        self.assertFalse(os.path.exists(phone.path(ADDON + '/stage')), 'the copies on the phone are gone')

    def test_missing_file(self):
        cases = (('bt-patch', 'Bluetooth in Android runs without its patch file'),
                 ('wifi-fw', 'Wi-Fi will not work in Android'), ('wifi-cal', 'Wi-Fi will not work in Android'),
                 ('gpu-pm4p5', GPU_NOTE))

        def check(case):
            slot, text = case
            phone, output = self.installed(lambda phone: os.unlink(phone.path(SLOT_PATHS[slot] % 'classicrow_7'
                                                                              if slot == 'wifi-cal' else SLOT_PATHS[slot])))
            self.assertIn(text, output)
            self.assertIn('is not on the phone', output)
            self.assertEqual(read_area(phone.root), radio(*[other for other in SLOTS if other != slot]))
            self.assertIn('fw-file name=%s state=missing' % slot, '\n'.join(phone.logs()))
        self.each(cases, check, lambda case: case[0])

    def test_file_that_differs(self):
        def flip(phone):
            path = phone.path(SLOT_PATHS['wifi-fw'])
            data = bytearray(phone.read(SLOT_PATHS['wifi-fw']))
            data[100] ^= 1
            phone.write(SLOT_PATHS['wifi-fw'], bytes(data))
            self.assertEqual(os.path.getsize(path), len(self.ALL['wifi-fw']), 'same size, other content')

        def longer(phone):
            phone.write(SLOT_PATHS['bt-patch'], self.ALL['bt-patch'] + b'\0')

        for change, slot in ((flip, 'wifi-fw'), (longer, 'bt-patch')):
            with self.subTest(slot=slot):
                phone, output = self.installed(change)
                self.assertIn('is not the one of BB10 10.3.3.3216', output)
                self.assertEqual(read_area(phone.root), radio(*[other for other in SLOTS if other != slot]))
                self.assertIn('fw-file name=%s state=differs' % slot, '\n'.join(phone.logs()))

    def test_calibration_file_of_another_hardware_variant(self):
        # The stock image carries the calibration file of every variant; BB10 links to the one this phone needs.
        phone, output = self.installed(lambda phone: self.link(phone, 'classicna_7'))
        self.assertIn('fw-file name=wifi-cal state=differs', '\n'.join(phone.logs()))
        self.assertIn('another hardware variant', output)
        self.assertEqual(read_area(phone.root), radio('wifi-fw', 'bt-patch', 'gpu-pm4p5'))
        # once the installer knows that variant, its file is the one copied, not the one every phone carries
        known = {'B2D_TEST_CAL_VARIANTS': 'classicrow_7,classicna_7'}
        status, output = phone.install(stdin='', env=known)
        self.assertEqual(status, 0, output)
        self.assertIn('wifi-bt   done', output)
        self.assertEqual(read_area(phone.root), radio(*SLOTS, cal='classicna_7'))
        status, output = phone.install(stdin='', env=known)
        self.assertEqual(status, 0, output)
        self.assertIn('Nothing to do', output)
        # with both known, a phone whose BB10 uses classicrow_7 still gets classicrow_7
        phone, output = self.installed(env=known)
        self.assertEqual(read_area(phone.root), self.ALL)

    def test_choice_of_bb10_not_known(self):
        for variants, state in (((), 'unknown'), (('classicrow_7', 'classicna_7'), 'unknown'),
                                (('classicrow_7', 'classicrow_7'), 'ok')):
            with self.subTest(links=variants):
                phone, output = self.installed(lambda phone: self.link(phone, *variants))
                self.assertIn('fw-file name=wifi-cal state=%s' % state, '\n'.join(phone.logs()))
                if state == 'unknown':
                    self.assertIn('could not be chosen', output)
                    self.assertEqual(read_area(phone.root), radio('wifi-fw', 'bt-patch', 'gpu-pm4p5'))
                else:
                    self.assertEqual(read_area(phone.root), self.ALL)

    def test_no_file_at_all(self):
        def none(phone):
            shutil.rmtree(phone.path('lib/firmware'))
            shutil.rmtree(phone.path(fakephone.GPU))
        phone, output = self.installed(none)
        self.assertEqual(read_area(phone.root), {})
        self.assertEqual(output.count('is not on the phone'), 4, output)

    def test_the_gpu_microcode_is_the_fourth_file(self):
        # A slot added at the end: the three files before it keep their offsets, and the file taken is the one of
        # its path, not one of the other microcode files of the same size next to it.
        with open(os.path.join(W['installed'], 'dev/emmc/sd0'), 'rb') as card:
            card.seek(MIB)
            header = card.read(4096).partition(b'end\n')[0].decode('ascii').splitlines()
        self.assertEqual(header[0], 'bb2droid-firmware-area 1')
        offset, lines = 4096, []
        for slot in SLOTS:
            data = self.ALL[slot]
            lines.append('%s %d %d %s' % (slot, offset, len(data), hashlib.sha256(data).hexdigest()))
            offset += (len(data) + 4095) // 4096 * 4096
        self.assertEqual(header[1:], lines)
        self.assertEqual(header[4].split()[0], 'gpu-pm4p5', 'the fourth file')
        files = fakephone.radio_files()
        gpu = read_area(W['installed'])['gpu-pm4p5']
        self.assertEqual(gpu, files[SLOT_PATHS['gpu-pm4p5']])
        others = [path for path, slot in fakephone.RADIO_PATHS.items() if path.startswith(fakephone.GPU) and not slot]
        self.assertEqual(len(others), 4)
        for path in others:
            self.assertEqual(len(files[path]), len(gpu), path)
            self.assertNotEqual(files[path], gpu, path)

    def test_gpu_microcode_missing_or_different(self):
        def gone(phone):
            os.unlink(phone.path(SLOT_PATHS['gpu-pm4p5']))

        def flip(phone):
            data = bytearray(phone.read(SLOT_PATHS['gpu-pm4p5']))
            data[4000] ^= 1
            phone.write(SLOT_PATHS['gpu-pm4p5'], bytes(data))

        def other(phone):
            # another microcode file of the same GPU in its place
            phone.write(SLOT_PATHS['gpu-pm4p5'], phone.read(fakephone.GPU + 'pm4_microcode_a225.fw'))

        cases = ((gone, 'missing', 'is not on the phone'),
                 (flip, 'differs', 'on the phone is not the one of BB10 10.3.3.3216 that the installer knows'),
                 (other, 'differs', 'on the phone is not the one of BB10 10.3.3.3216 that the installer knows'))

        def check(case):
            change, state, said = case
            phone, output = self.installed(change)
            note = ('- The GPU microcode for Adreno 225 chips of patch level 5 '
                    '(/usr/lib/graphics/msm8960/pm4_microcode_a225_v2.fw) %s, so it was not copied. %s'
                    % (said, GPU_NOTE))
            self.assertIn(note + '\n', output)
            self.assertEqual(output.count('GPU microcode'), 1, output)
            self.assertNotIn('Wi-Fi will not work', output)
            self.assertNotIn('Bluetooth in Android runs without', output)
            self.assertNotIn("BB10's own firmware files were copied", output, 'not all of them were')
            self.assertIn('wifi-bt   done', output)
            log = '\n'.join(phone.logs())
            self.assertIn('fw-file name=gpu-pm4p5 state=%s' % state, log)
            for slot in SLOTS[:3]:
                self.assertIn('fw-file name=%s state=ok' % slot, log)
            self.assertIn('step name=wifi-bt result=done', log)
            self.assertEqual(read_area(phone.root), radio(*SLOTS[:3]), 'the other three are written')
            headers = []
            for root in (phone.root, W['installed']):
                with open(os.path.join(root, 'dev/emmc/sd0'), 'rb') as card:
                    card.seek(MIB)
                    headers.append(card.read(4096).rstrip(b'\0').decode('ascii').splitlines())
            self.assertEqual(headers[0], headers[1][:4] + ['end'],
                             'the other three in the places they have with all four')
            self.assertRegex(phone.manifest(), r'(?m)^firmware - state=written ')
            # a second run with the file still not right changes nothing and says so again
            status, again = phone.install(stdin='')
            self.assertEqual(status, 0, again)
            self.assertIn('Nothing to do', again)
            self.assertIn(note + '\n', again)
        self.each(cases, check, lambda case: case[0].__name__)

    def test_pins_of_unknown_slots_are_refused(self):
        # firmware.sh takes pins for its four slots only; anything else ends the script before it reads a file
        phone = self.phone('installed')
        script = Sources('text').text('phone/common.sh') + Sources('text').text('phone/firmware.sh')
        good = ['%s=%s:%d' % (slot, sha256, size) for slot, entries in fakephone.radio_profile().items()
                for _variant, size, sha256 in entries]
        status, output, _errors = phone.shell('sh -s check ' + ' '.join(good), script.encode())
        self.assertEqual(status, 0, output)
        for slot in SLOTS:
            self.assertIn('B2D fw-file name=%s state=ok\n' % slot, output)
        self.assertIn('B2D fw-check result=ok ', output)
        pin = good[-1].partition('=')[2]
        for wrong in ('gpu-pm4p6=' + pin, 'gpu=' + pin, 'gpu-pm4p5x=' + pin, 'GPU-PM4P5=' + pin, 'pm4p5=' + pin,
                      'gpu-pm4p5=' + pin[:-1] + 'x', 'gpu-pm4p5=' + pin.partition(':')[0]):
            for pins in ([wrong], good + [wrong]):
                status, output, _errors = phone.shell('sh -s check ' + ' '.join(pins), script.encode())
                self.assertEqual((status, output), (1, 'B2D fw-check result=fail why=usage\n'), wrong)

    def test_an_update_leaves_the_area(self):
        phone = self.phone('installed')
        status, output = phone.install(release='release2', stdin=UPDATE)
        self.assertEqual(status, 0, output)
        self.assertIn('wifi-bt   already in place', output)
        self.assertEqual(read_area(phone.root), self.ALL)
        self.assertFalse(any('card.sh area' in call for call in phone.calls()[len(W['installed-calls']):]))

    def test_an_installation_without_the_area_gets_it(self):
        # an installation made before this step existed: no record in the manifest, nothing in the area
        phone = self.phone('installed')
        manifest = phone.read(ADDON + '/manifest').decode()
        phone.write(ADDON + '/manifest', re.sub(r'(?m)^firmware .*\n', '', manifest).encode(), 0o600)
        with open(phone.path('dev/emmc/sd0'), 'r+b') as card:
            card.seek(MIB)
            card.write(bytes(3 * MIB))
        status, output = phone.install(stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('wifi-bt   done', output)
        self.assertIn('restart BB10 before the first start of Android', output)
        # the same as a new installation; the record is now the last line of the manifest, and the chooser, turned
        # off for the run and on again, leaves its cancel file
        ignored = (ADDON + '/manifest', ADDON + '/state/cancel')
        self.assertSame({path: entry for path, entry in W['installed-state'].items() if path not in ignored},
                        {path: entry for path, entry in phone.state().items() if path not in ignored},
                        'the area added to an earlier installation')
        self.assertEqual(sorted(phone.manifest().splitlines()),
                         sorted(FreshInstall.manifest_of(W['installed']).splitlines()))
        status, output = phone.install(stdin='')
        self.assertIn('Nothing to do', output)

    def test_changes_since_the_installation(self):
        def gone(phone):
            os.unlink(phone.path(SLOT_PATHS['bt-patch']))

        def damaged(phone):
            with open(phone.path('dev/emmc/sd0'), 'r+b') as card:
                card.seek(MIB + 4096 + 10)
                byte = card.read(1)
                card.seek(MIB + 4096 + 10)
                card.write(bytes([byte[0] ^ 1]))

        def interrupted(phone):
            manifest = phone.read(ADDON + '/manifest').decode()
            phone.write(ADDON + '/manifest', manifest.replace('firmware - state=written', 'firmware - state=writing')
                        .encode(), 0o600)

        for change, expected in ((gone, radio('wifi-fw', 'wifi-cal', 'gpu-pm4p5')), (damaged, self.ALL),
                                 (interrupted, self.ALL)):
            with self.subTest(change=change.__name__):
                phone = self.phone('installed')
                change(phone)
                status, output = phone.install(stdin='')
                self.assertEqual(status, 0, output)
                self.assertIn('wifi-bt   done', output)
                self.assertEqual(read_area(phone.root), expected)
                self.assertRegex(phone.manifest(), r'(?m)^firmware - state=written ')

    def test_dry_run(self):
        phone = self.phone('installed')
        os.unlink(phone.path(SLOT_PATHS['bt-patch']))
        before = phone.state()
        status, output = phone.install('--dry-run', stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('wifi-bt   would be done (dry run)', output)
        self.assertIn('Bluetooth in Android runs without its patch file', output)
        self.assertSame(before, phone.state(), 'dry run')

    def test_uninstall_without_the_card_or_with_another_card(self):
        def no_card(phone):
            os.unlink(phone.path('dev/emmc/sd0'))

        def other_card(phone):
            with open(phone.path('dev/emmc/sd0'), 'r+b') as card:
                card.seek(440)
                card.write(b'\x11\x22\x33\x44')

        for change, text in ((no_card, 'the card is not in the phone'),
                             (other_card, 'the card in the phone is not a bb2droid card')):
            with self.subTest(change=change.__name__):
                phone = self.phone('installed')
                change(phone)
                status, output = phone.run('uninstall')
                self.assertEqual(status, 0, output)
                self.assertIn('WI-FI, BLUETOOTH AND GPU FILES LEFT ON THE CARD: ' + text, output)
                self.assertIn('Nothing of bb2droid is left on the phone', output)
                self.assertSame(W['fresh-state'], phone.state(card=False), 'phone after uninstall')
                if change is other_card:
                    self.assertEqual(read_area(phone.root), self.ALL, 'a card that is not ours is not written')

    def test_the_lists_agree(self):
        """The profile's values are those of the stock paths (stage-wifi-firmware.sh, which knows the Wi-Fi and
        Bluetooth files) and of the device tree (all of them)."""
        sources = Sources('text')
        stage = sources.text('../tools/wifi-diagnostics/stage-wifi-firmware.sh')
        script = sources.text('phone/firmware.sh')
        self.assertEqual(tuple(profile.RADIO), SLOTS)
        self.assertEqual(profile.RADIO_SLOTS, SLOTS)
        self.assertIn('\nSLOTS="%s"\n' % ' '.join(SLOTS), script)
        for slot, entries in profile.RADIO.items():
            self.assertIn(slot, SLOTS)
            for variant, size, sha256 in entries:
                path = SLOT_PATHS[slot] % variant if slot == 'wifi-cal' else SLOT_PATHS[slot]
                if slot != 'gpu-pm4p5':
                    self.assertIn('\n%s|%s|' % (path, sha256), stage, slot)
                self.assertGreater(size, 0)
            if slot == 'gpu-pm4p5':
                self.assertIn('\nGFX=/%s\n' % fakephone.GPU.rstrip('/'), script)
                self.assertIn('"$GFX/%s"' % SLOT_PATHS[slot][len(fakephone.GPU):], script, slot)
                self.assertEqual([entry[0] for entry in entries], ['-'], 'one variant')
            elif slot != 'wifi-cal':
                self.assertIn('"$FWD/%s"' % SLOT_PATHS[slot][len('lib/firmware/'):], script, slot)
        self.assertEqual(profile.radio_pins(), ['%s=%s:%d' % (slot, sha256, size) for slot in SLOTS
                                                for _variant, size, sha256 in profile.RADIO[slot]])
        tree = os.path.join(INSTALLER, '..', 'devices', 'classic', 'android', 'device', 'wifi')
        image = {'vendor/etc/wifi/bcmdhd_sta.bin': 'wifi-fw', 'vendor/etc/wifi/bcmdhd_apsta.bin': 'wifi-fw',
                 'vendor/etc/wifi/nvram_net.txt': 'wifi-cal', 'vendor/firmware/BCM4334B0.hcd': 'bt-patch'}
        checked = 0
        if os.path.exists(os.path.join(tree, 'proprietary-files-wifi.txt')):
            for line in sources.text(os.path.join(tree, 'proprietary-files-wifi.txt')).splitlines():
                if '|' in line and not line.startswith('#'):
                    path, sha256 = line.split('|')
                    self.assertIn(sha256, [entry[2] for entry in profile.RADIO[image[path]]], path)
                    checked += 1
        if os.path.exists(os.path.join(tree, 'q20-firmware.txt')):
            lines = sources.text(os.path.join(tree, 'q20-firmware.txt')).splitlines()
            listed = sorted(line for line in lines if line and not line.startswith('#'))
            self.assertEqual(listed, sorted('%s %s %d' % (slot, sha256, size) for slot in SLOTS
                                            for _variant, size, sha256 in profile.RADIO[slot]))
            checked += 1
        self.assertGreater(checked, 0, 'the device tree lists the files')


class PhoneLock(Case):
    """The stock app installer answers no install job while the phone is locked; the app step asks first."""

    @staticmethod
    def lock(phone, state='passwordLocked'):
        phone.write('pps/services/navigator/state', (fakephone.NAVIGATOR % state).encode())

    def test_the_stock_installer_as_on_a_phone(self):
        phone = self.phone()
        self.lock(phone)
        bar = releaselib.Release(W['release'], 'standard').data('boot-chooser.bar')
        phone.write('var/rootdata/x.bar', bar)
        job = 'pps/system/installer/upd/current/job.boot-chooser.bar'
        phone.write(job, ('action::install\npackage_location::%s/var/rootdata/x.bar\nextras::\n' % phone.root).encode())
        self.assertEqual(phone.shell('/usr/bin/sleep 1')[0], 0)
        self.assertNotIn(b'result::', phone.read(job), 'no answer to an install while locked')
        self.lock(phone, 'notLocked')
        self.assertEqual(phone.shell('/usr/bin/sleep 1')[0], 0)
        self.assertIn(b'result::success', phone.read(job))
        self.lock(phone)
        phone.write(job, ('action::uninstall\npackage_id::%s\n' % make_fixture_release.PACKAGE_ID).encode())
        self.assertEqual(phone.shell('/usr/bin/sleep 1')[0], 0)
        self.assertIn(b'result::success', phone.read(job), 'an uninstall is answered while locked')

    def test_a_locked_phone_stops_before_the_app_and_continues(self):
        phone = self.phone()
        self.lock(phone)
        status, output = phone.install()
        self.assertRefused((status, output), 'The phone is locked')
        self.assertIn('run the same command again: it continues with the app', output)
        self.assertIn('Done so far:', output)
        self.assertIn('restart BB10', output)
        self.assertNotIn('sh -s app', phone.calls(), 'nothing was sent to the stock installer')
        self.assertFalse(os.path.exists(phone.path('apps/' + make_fixture_release.DNAME)))
        self.assertIn('\nstate=installing\n', phone.manifest())
        self.assertTrue(os.path.exists(phone.path(ADDON + '/state/disable')), 'the chooser stays off')
        self.assertFalse(os.path.exists(phone.path(ADDON + '/lock')), 'the installer lock is released')
        self.assertEqual(card_differences(phone.root, W['release']), [])
        self.assertEqual(read_area(phone.root), radio(*SLOTS))
        self.assertIn('phone-lock result=ok state=locked', '\n'.join(phone.logs()))
        self.assertIn('end result=refused why=phone-locked', '\n'.join(phone.logs()))
        status, output = phone.run('status')
        self.assertEqual(status, 0, output)
        self.assertIn('phone lock:        LOCKED', output)
        self.lock(phone, 'notLocked')
        status, output = phone.install(stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('app       done', output)
        self.assertSame(W['installed-state'], phone.state(), 'unlocked and run again')

    def test_dry_run_on_a_locked_phone(self):
        phone = self.phone()
        self.lock(phone)
        before = phone.state()
        status, output = phone.install('--dry-run', stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('The phone is locked: unlock it before you install', output)
        self.assertSame(before, phone.state(), 'dry run')

    def test_a_phone_that_locks_itself_during_the_app_step(self):
        phone = self.phone()
        phone.knob('lock-on-install', '')
        status, output = phone.install()
        self.assertEqual(status, 4, output)
        self.assertIn('locked itself while the Boot Chooser app was being installed', output)
        phone.knob('lock-on-install')
        self.lock(phone, 'notLocked')
        status, output = phone.install(stdin='')
        self.assertEqual(status, 0, output)
        self.assertSame(W['installed-state'], phone.state(), 'unlocked and run again')

    def test_lock_state_that_cannot_be_read(self):
        phone = self.phone()
        os.unlink(phone.path('pps/services/navigator/state'))
        status, output = phone.install()
        self.assertEqual(status, 0, output)
        self.assertIn('whether the phone is locked could not be read', output)
        expected = dict(W['installed-state'])
        del expected['pps/services/navigator/state']
        self.assertSame(expected, phone.state(), 'installed without the lock state')

    def test_an_installed_phone_is_removed_while_locked(self):
        phone = self.phone('installed')
        self.lock(phone)
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('Nothing of bb2droid is left on the phone', output)
        self.lock(phone, 'notLocked')
        self.assertSame(W['fresh-state'], phone.state(card=False), 'phone after uninstall')


class Refusals(Case):
    """Each of these ends the run before anything on the phone or the card is changed."""

    def refused_unchanged(self, phone, text, *arguments):
        before = phone.state()
        calls = len(phone.calls())
        self.assertRefused(phone.install(*arguments), text)
        self.assertSame(before, phone.state(), 'refusal: ' + text)
        self.assertEqual(writing_calls(phone.calls()[calls:]), [])

    def test_old_hand_installed_layout(self):
        for relative in ('var/addons/q20boot/data', 'apps/org.q20porting.q20boot.testDev_x'):
            with self.subTest(layout=relative):
                phone = self.phone()
                os.makedirs(phone.path(relative))
                self.refused_unchanged(phone, 'before the project was renamed')
                before = phone.state()
                status, output = phone.run('uninstall')
                self.assertEqual(status, 0, output)
                self.assertSame(before, phone.state(), 'uninstall does not touch the old layout')

    def test_a_folder_of_the_older_tools_alone_is_not_the_older_layout(self):
        # /var/rootdata/q20t2 held the developer tools before the rename. By itself it starts nothing.
        phone = self.phone()
        os.makedirs(phone.path('var/rootdata/q20t2'))
        phone.write('var/rootdata/q20t2/left-over', b'x\n')
        before = phone.state()
        status, output = phone.run('status')
        self.assertEqual(status, 0, output)
        self.assertNotIn('older layout', output)
        status, output = phone.install('--dry-run', stdin='')
        self.assertEqual(status, 0, output)
        self.assertSame(before, phone.state(), 'looked at only')

    def test_layout_placed_by_the_developer_scripts(self):
        phone = self.phone()
        phone.write(ADDON + '/data/boot-chooser.sh', b'#!/bin/sh\n', 0o755)
        self.refused_unchanged(phone, 'has no manifest')
        before = phone.state()
        self.assertRefused(phone.run('uninstall'), 'has no manifest')
        self.assertSame(before, phone.state(), 'uninstall without a manifest')

    def test_wrong_model_or_firmware(self):
        phone = self.phone()
        phone.write('proc/boot/bide-msm8x60', b'another build' * 10)
        self.refused_unchanged(phone, 'Unsupported phone or firmware')
        phone = self.phone()
        os.unlink(phone.path('proc/boot/trustzone-msm8x60'))
        self.refused_unchanged(phone, 'Unsupported phone or firmware')

    def test_firmware_of_the_same_size_with_other_content(self):
        phone = self.phone()
        data = bytearray(phone.read('proc/boot/bide-msm8x60'))
        data[100] ^= 1
        phone.write('proc/boot/bide-msm8x60', bytes(data))
        card = phone.state()['dev/emmc/sd0']
        self.assertRefused(phone.install(), 'Unsupported firmware')
        self.assertEqual(card, phone.state()['dev/emmc/sd0'], 'the card is not written')
        self.assertTrue(os.path.exists(phone.path(ADDON + '/state/disable')), 'the chooser is off')
        self.assertIn('\nstate=installing\n', phone.manifest())
        self.assertEqual(phone.run('uninstall')[0], 0)
        self.assertFalse(os.path.exists(phone.path(ADDON)))

    def test_not_rooted(self):
        phone = self.phone()
        phone.knob('notroot', '')
        self.refused_unchanged(phone, 'not a root shell')
        phone = self.phone()
        os.unlink(phone.path('var/rootdata/install.sh'))
        self.refused_unchanged(phone, 'AutoRoot')

    def test_no_card(self):
        phone = self.phone()
        os.unlink(phone.path('dev/emmc/sd0'))
        self.refused_unchanged(phone, 'no microSD card')

    def test_small_card(self):
        phone = self.phone()
        with open(phone.path('dev/emmc/sd0'), 'r+b') as card:
            card.truncate(900 * MIB)
        card = phone.state()['dev/emmc/sd0']
        self.assertRefused(phone.install(stdin='erase card 900 MiB\n'), 'too small')
        self.assertEqual(card, phone.state()['dev/emmc/sd0'])
        self.assertFalse(any(' put ' in call or 'card-begin' in call for call in phone.calls()))
        self.assertEqual(phone.run('uninstall')[0], 0)
        self.assertFalse(os.path.exists(phone.path(ADDON)))

    def test_low_battery(self):
        phone = self.phone()
        phone.write('pps/services/BattMgr/status', (fakephone.BATTERY % (profile.MIN_BATTERY_PCT - 1)).encode())
        self.refused_unchanged(phone, 'Charge the phone')
        self.refused_unchanged(phone, 'Charge the phone', '--skip-check', 'space')
        os.unlink(phone.path('pps/services/BattMgr/status'))
        self.refused_unchanged(phone, '--skip-check battery')
        status, output = phone.install('--skip-check', 'battery', '--dry-run', stdin='')
        self.assertEqual(status, 0, output)
        phone.write('pps/services/BattMgr/status', (fakephone.BATTERY % profile.MIN_BATTERY_PCT).encode())
        status, output = phone.install('--dry-run', stdin='')
        self.assertEqual(status, 0, output)

    def test_little_free_space(self):
        phone = self.phone()
        phone.knob('df-free-kb', '%d\n' % (profile.MIN_FREE_KB - 1))
        self.refused_unchanged(phone, 'Free space')
        phone.knob('df-fails', '')
        self.refused_unchanged(phone, '--skip-check space')
        status, output = phone.install('--skip-check', 'space', '--dry-run', stdin='')
        self.assertEqual(status, 0, output)

    def test_start_of_android_in_progress(self):
        phone = self.phone('installed')
        # the chooser records the process that runs a start; this process stands in for it
        phone.write(ADDON + '/state/run.pid', b'%d\n' % os.getpid(), 0o600)
        self.refused_unchanged(phone, 'in the middle of starting Android')

    def test_card_that_cannot_be_unmounted(self):
        phone = self.phone()
        phone.knob('umount-fails', '')
        card = phone.state()['dev/emmc/sd0']
        self.assertRefused(phone.install(), 'could not be unmounted')
        self.assertEqual(card, phone.state()['dev/emmc/sd0'], 'a mounted card is not written')
        phone.knob('umount-fails')
        status, output = phone.install()
        self.assertEqual(status, 0, output)
        self.assertSame(W['installed-state'], phone.state(), 'state after the card could be unmounted')


class ReleaseChecks(Case):
    """A release folder that does not match release.json is refused before the phone is contacted."""

    def broken(self, change):
        folder = os.path.join(W['work'], 'broken-%d' % id(change))
        shutil.copytree(W['release'], folder)
        self.addCleanup(shutil.rmtree, folder, True)
        change(folder)
        phone = self.phone()
        status, output = phone.run('install', '--release', folder, stdin=ERASE)
        self.assertEqual(status, 3, output)
        self.assertEqual(phone.calls(), [], 'the phone was not contacted')
        self.assertSame(W['fresh-state'], phone.state(), 'release refused')
        return output

    @staticmethod
    def edit_json(folder, change):
        import json
        path = os.path.join(folder, 'release.json')
        with open(path) as source:
            description = json.load(source)
        change(description)
        with open(path, 'w') as target:
            json.dump(description, target)

    def test_asset_hash_mismatch(self):
        def flip(folder):
            with open(os.path.join(folder, 'handoff-loader'), 'r+b') as asset:
                first = asset.read(1)
                asset.seek(0)
                asset.write(bytes([first[0] ^ 1]))
        self.assertIn('handoff-loader', self.broken(flip))

    def test_image_hash_mismatch(self):
        def flip(folder):
            with open(os.path.join(folder, 'system-standard.img'), 'r+b') as asset:
                asset.seek(MIB)
                asset.write(b'\xff')
        self.assertIn('system-standard.img', self.broken(flip))

    def test_asset_size_mismatch(self):
        def longer(folder):
            with open(os.path.join(folder, 'start.sh'), 'ab') as asset:
                asset.write(b'\n')
        self.assertIn('start.sh', self.broken(longer))

    def test_missing_asset(self):
        self.assertIn('boot.bundle', self.broken(lambda folder: os.unlink(os.path.join(folder, 'boot-standard.bundle'))))

    def test_missing_description(self):
        self.broken(lambda folder: os.unlink(os.path.join(folder, 'release.json')))

    def test_description_that_names_a_path(self):
        def outside(description):
            description['assets'][0]['file'] = '../release/sha256-file'
        self.broken(lambda folder: self.edit_json(folder, outside))

    def test_unknown_role(self):
        # The hardware test app is inside the images; a separate file for it is no role of a release,
        # whichever flavour names it.
        def app_file(description):
            hook = next(asset for asset in description['assets'] if asset['role'] == 'autostart-hook')
            description['assets'].append(dict(hook, role='hwtest-app', flavours=['dev']))
        self.assertIn('unknown role', self.broken(lambda folder: self.edit_json(folder, app_file)))

    def test_unknown_schema(self):
        self.broken(lambda folder: self.edit_json(folder, lambda description: description.update(schema=2)))


class Manifest(Case):
    def tampered(self, change, mode=0o600):
        phone = self.phone('installed')
        text = phone.read(ADDON + '/manifest').decode()
        phone.write(ADDON + '/manifest', change(text, phone.root).encode(), mode)
        before = phone.state()
        calls = len(phone.calls())
        self.assertRefused(phone.run('uninstall'), 'not one this installer wrote')
        self.assertRefused(phone.install(stdin=''), 'not one this installer wrote')
        self.assertRefused(phone.run('uninstall', '--break-lock'), 'not one this installer wrote')
        self.assertSame(before, phone.state(), 'tampered manifest')
        self.assertEqual(writing_calls(phone.calls()[calls:]), [])

    def test_path_outside_the_installation(self):
        self.tampered(lambda text, root: text + 'file %s/var/rootdata/install.sh sha256=- mode=755 done=1\n' % root)
        self.tampered(lambda text, root: text + 'dir %s/var/addons created=1\n' % root)
        self.tampered(lambda text, root: text + 'dir %s/var/rootdata/bb2droid/../../addons created=1\n' % root)
        self.tampered(lambda text, root: text.replace('%s/var/rootdata/bb2droid-install' % root, '%s/accounts' % root))

    def test_unknown_line(self):
        self.tampered(lambda text, root: text + 'run rm -rf /\n')
        self.tampered(lambda text, root: text.replace('manifest=1', 'manifest=2'))
        self.tampered(lambda text, root: text.replace('state=installed', 'state=whatever'))

    def test_hook_record_pointing_elsewhere(self):
        self.tampered(lambda text, root: text + 'hook %s/var/rootdata/install.sh state=placed sha256=%s\n'
                      % (root, '0' * 64))

    def test_permissions(self):
        self.tampered(lambda text, root: text, 0o644)

    def test_empty(self):
        self.tampered(lambda text, root: '')


class Marked(Case):
    def marked(self):
        """An installed phone whose card holds a mark in the BB10 partition and one in the Android user data."""
        phone = self.phone('installed')
        layout = card_plan(W['release'])['layout']
        self.places = [part['start_mib'] * MIB + 2048 for part in parts_of(layout) if part['n'] in (1, 4)]
        self.assertEqual(len(self.places), 2)
        with open(phone.path('dev/emmc/sd0'), 'r+b') as card:
            for place in self.places:
                card.seek(place)
                card.write(b'kept across an update')
        return phone

    def marks(self, phone):
        with open(phone.path('dev/emmc/sd0'), 'rb') as card:
            found = []
            for place in self.places:
                card.seek(place)
                found.append(card.read(21) == b'kept across an update')
        return found


class Update(Marked):
    def test_update_keeps_user_data(self):
        phone = self.marked()
        card = phone.state()['dev/emmc/sd0']
        self.assertRefused(phone.install(release='release2', stdin=ERASE), 'Not confirmed')
        self.assertEqual(card, phone.state()['dev/emmc/sd0'], 'card untouched without the phrase')
        status, output = phone.install(release='release2', stdin=UPDATE)
        self.assertEqual(status, 0, output)
        self.assertIn('KEPT: the BB10 partition of the card and the Android user data', output)
        self.assertEqual(self.marks(phone), [True, True])
        differing = card_differences(phone.root, W['release2'])
        self.assertTrue(all(what.split()[0] in ('p1', 'p4') for what in differing), differing)
        puts = [call.split()[3] for call in phone.calls() if ' put ' in call]
        self.assertEqual(puts[len([c for c in W['installed-calls'] if ' put ' in c]):], ['264'], 'only vendor changed')
        self.assertIn('\nrelease=0.2.0-test\n', phone.manifest())
        self.assertIn('set armed 0', phone.read(ADDON + '/state/chooser-calls').decode(), 'back to rehearsal mode')
        self.assertIn('rehearsal', output)
        self.assertFalse(any(' put 0 ' in call for call in phone.calls()[len(W['installed-calls']):]),
                         'the table is not touched')
        after = phone.state()
        status, output = phone.install(release='release2', stdin='')
        self.assertEqual(status, 0, output)
        self.assertSame(after, phone.state(), 'second run of the update')

    def test_interrupted_update_still_keeps_user_data(self):
        def update(mode):
            phone = self.marked()
            phone.fail(r'card\.sh put 264 ', 1, mode)
            status, output = phone.install(release='release2', stdin=UPDATE)
            self.assertEqual(status, 4, output)
            phone.no_fail()
            self.assertRegex(phone.manifest(), r'(?m)^card - state=updating ')
            self.assertTrue(os.path.exists(phone.path(ADDON + '/state/disable')), 'the chooser is off meanwhile')
            if mode != 'after':     # (after: the range is on the card, so nothing is left to confirm)
                self.assertRefused(phone.install(release='release2', stdin=ERASE), 'Not confirmed')
            status, output = phone.install(release='release2', stdin=UPDATE)
            self.assertEqual(status, 0, output)
            self.assertEqual(self.marks(phone), [True, True])
            self.assertRegex(phone.manifest(), r'(?m)^card - state=written ')
            self.assertFalse(os.path.exists(phone.path(ADDON + '/state/disable')))
        self.each(('before', 'half', 'after'), update)

    def test_wipe_data(self):
        phone = self.marked()
        status, output = phone.install('--wipe-data', stdin=ERASE)
        self.assertEqual(status, 0, output)
        self.assertEqual(self.marks(phone), [False, False])
        self.assertEqual(card_differences(phone.root, W['release']), [])

    def test_other_signing_certificate(self):
        phone = self.marked()
        before = phone.state()['dev/emmc/sd0']
        dev = 'open to anyone with a cable\n'
        self.assertRefused(phone.install('--flavour', 'dev', stdin=dev + UPDATE), 'another certificate')
        output = phone.install('--flavour', 'dev', stdin=dev + UPDATE)[1]
        self.assertIn('--wipe-android-data (erases only the Android user data', output)
        self.assertIn('--wipe-data (erases the whole card, the BB10 partition included)', output)
        self.assertEqual(before, phone.state()['dev/emmc/sd0'])
        status, output = phone.install('--flavour', 'dev', '--wipe-data', stdin=dev + ERASE)
        self.assertEqual(status, 0, output)
        self.assertEqual(card_differences(phone.root, W['release'], 'dev'), [])
        self.assertIn('\nflavour=dev\n', phone.manifest())

    def test_update_says_when_the_card_holds_user_data(self):
        note = 'different set of system apps'
        phone = self.marked()
        status, output = phone.install('--dry-run', release='release2', stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn(note, output)
        status, output = phone.install(release='release2', stdin=UPDATE)
        self.assertEqual(status, 0, output)
        self.assertEqual(len([line for line in output.splitlines() if note in line]), 1, output)
        self.assertIn('--wipe-android-data', [line for line in output.splitlines() if note in line][0])
        blank = self.phone('installed')         # the user data of a card nothing has started from is blank
        status, output = blank.install(release='release2', stdin=UPDATE)
        self.assertEqual(status, 0, output)
        self.assertNotIn(note, output)

    def test_dev_flavour_needs_its_own_confirmation(self):
        phone = self.phone()
        self.assertRefused(phone.install('--flavour', 'dev', stdin=ERASE), 'Not confirmed')
        self.assertEqual(phone.calls(), [], 'the phone was not contacted')

    def test_card_with_another_layout_or_foreign_content(self):
        phone = self.phone('installed')
        with open(phone.path('dev/emmc/sd0'), 'r+b') as card:
            card.seek(446 + 8)
            card.write(b'\x00\x10\x00\x00')     # the first partition starts elsewhere
        self.assertRefused(phone.install(stdin=UPDATE), 'Not confirmed')
        status, output = phone.install(stdin=ERASE)
        self.assertEqual(status, 0, output)
        self.assertEqual(card_differences(phone.root, W['release']), [])


class WipeAndroidData(Marked):
    """--wipe-android-data: the start of the user-data partition is zeroed, system and vendor are replaced as in
    an update, the partition table and the BB10 partition are not written."""

    def setUp(self):
        layout = card_plan(W['release'])['layout']
        (data,) = [part for part in parts_of(layout) if part['n'] == 4]
        (bb10,) = [part for part in parts_of(layout) if part['n'] == 1]
        self.data_start, self.bb10 = data['start_mib'], bb10
        self.phrase = 'erase android data %d MiB\n' % data['mib']
        self.assertLess(data['mib'], CARD_MIB)

    def kept(self, phone):
        """SHA-256 of the first MiB (partition table) and of the whole BB10 partition."""
        with open(phone.path('dev/emmc/sd0'), 'rb') as card:
            table = hashlib.sha256(card.read(MIB)).hexdigest()
            card.seek(self.bb10['start_mib'] * MIB)
            return table, hashlib.sha256(card.read(self.bb10['mib'] * MIB)).hexdigest()

    def puts(self, phone):
        """Where the card was written since the first installation: the MiB positions, in order."""
        return [call.split()[3] for call in phone.calls()[len(W['installed-calls']):] if ' put ' in call]

    def test_only_the_user_data_is_erased(self):
        phone = self.marked()
        card, kept = phone.state()['dev/emmc/sd0'], self.kept(phone)
        status, output = phone.install('--wipe-android-data', '--dry-run', stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('1 MiB would be written; the Android user data', output)
        self.assertIn('would be erased', output)
        for wrong in (UPDATE, ERASE, 'erase android data\n', self.phrase.upper(), ''):
            self.assertRefused(phone.install('--wipe-android-data', stdin=wrong), 'Not confirmed')
            self.assertEqual(card, phone.state()['dev/emmc/sd0'], 'card untouched without the phrase')
        self.assertEqual(self.puts(phone), [])
        status, output = phone.install('--wipe-android-data', stdin=self.phrase)
        self.assertEqual(status, 0, output)
        self.assertIn('ERASED: the Android user data (partition 4, ', output)
        self.assertIn('KEPT: the partition table and the BB10 partition of the card', output)
        self.assertIn('To continue, type exactly:  ' + self.phrase.strip(), output)
        self.assertIn('the first start of Android formats it', output)
        self.assertNotIn('new partition table', output)
        self.assertEqual(self.puts(phone), [str(self.data_start)], 'one range: the start of the user data')
        self.assertEqual(self.marks(phone), [True, False], 'the BB10 partition keeps its files')
        self.assertEqual(self.kept(phone), kept, 'table and BB10 partition are byte for byte the same')
        self.assertEqual(card_differences(phone.root, W['release']), ['p1 fat32 metadata'],
                         'only the mark in the BB10 partition differs from a new card')
        with open(phone.path('dev/emmc/sd0'), 'rb') as data:
            data.seek(self.data_start * MIB)
            self.assertEqual(data.read(MIB), bytes(MIB))
        self.assertRegex(phone.manifest(), r'(?m)^card - state=written ')
        # nothing is left to erase: a second run asks nothing and writes nothing
        after = phone.state()
        status, output = phone.install('--wipe-android-data', stdin='')
        self.assertEqual(status, 0, output)
        self.assertIn('Nothing to do', output)
        self.assertSame(after, phone.state(), 'second run')
        self.assertEqual(self.puts(phone), [str(self.data_start)])

    def test_with_an_update(self):
        phone = self.marked()
        kept = self.kept(phone)
        self.assertRefused(phone.install('--wipe-android-data', release='release2', stdin=UPDATE), 'Not confirmed')
        status, output = phone.install('--wipe-android-data', release='release2', stdin=self.phrase)
        self.assertEqual(status, 0, output)
        self.assertIn('REPLACED: the Android system and vendor partitions (4 MiB are written)', output)
        self.assertEqual(self.puts(phone), ['264', str(self.data_start)], 'vendor, then the start of the user data')
        self.assertEqual(self.marks(phone), [True, False])
        self.assertEqual(self.kept(phone), kept)
        self.assertEqual(card_differences(phone.root, W['release2']), ['p1 fat32 metadata'])
        self.assertIn('\nrelease=0.2.0-test\n', phone.manifest())

    def test_interrupted_and_run_again(self):
        def wipe(case):
            pattern, mode = case
            phone = self.marked()
            kept = self.kept(phone)
            phone.fail(pattern, 1, mode)
            status, output = phone.install('--wipe-android-data', release='release2', stdin=self.phrase)
            self.assertEqual(status, 4, output)
            phone.no_fail()
            self.assertRegex(phone.manifest(), r'(?m)^card - state=updating ')
            self.assertTrue(os.path.exists(phone.path(ADDON + '/state/disable')), 'the chooser is off meanwhile')
            self.assertEqual(self.kept(phone), kept)
            status, output = phone.install('--wipe-android-data', '--break-lock', release='release2',
                                           stdin=self.phrase)
            self.assertEqual(status, 0, output)
            self.assertEqual(self.marks(phone), [True, False])
            self.assertEqual(self.kept(phone), kept)
            self.assertEqual(card_differences(phone.root, W['release2']), ['p1 fat32 metadata'])
            self.assertRegex(phone.manifest(), r'(?m)^card - state=written ')
            self.assertFalse(os.path.exists(phone.path(ADDON + '/state/disable')))
        cases = [(r'card\.sh put %s ' % place, mode) for place in ('264', str(self.data_start))
                 for mode in ('before', 'half', 'after')]
        self.each(cases, wipe, lambda case: '%s %s' % case)

    def test_a_run_without_the_option_erases_nothing(self):
        # interrupted before the user data was reached, then continued as a plain update
        phone = self.marked()
        phone.fail(r'card\.sh put %d ' % self.data_start, 1, 'before')
        status, output = phone.install('--wipe-android-data', release='release2', stdin=self.phrase)
        self.assertEqual(status, 4, output)
        phone.no_fail()
        status, output = phone.install('--break-lock', release='release2', stdin=UPDATE)
        self.assertEqual(status, 0, output)
        self.assertEqual(self.marks(phone), [True, True])

    def test_other_certificate(self):
        phone = self.marked()
        kept = self.kept(phone)
        dev = 'open to anyone with a cable\n'
        status, output = phone.install('--flavour', 'dev', '--wipe-android-data', stdin=dev + self.phrase)
        self.assertEqual(status, 0, output)
        self.assertEqual(self.marks(phone), [True, False])
        self.assertEqual(self.kept(phone), kept)
        self.assertEqual(card_differences(phone.root, W['release'], 'dev'), ['p1 fat32 metadata'])
        self.assertIn('\nflavour=dev\n', phone.manifest())

    def test_a_card_without_the_layout_is_written_whole(self):
        phone = self.phone()
        self.assertRefused(phone.install('--wipe-android-data', stdin=self.phrase), 'Not confirmed')
        status, output = phone.install('--wipe-android-data', stdin=ERASE)
        self.assertEqual(status, 0, output)
        self.assertIn('ERASED: THE WHOLE CARD', output)
        self.assertSame(W['installed-state'], phone.state(), 'the same as an installation without the option')

    def test_the_two_erasing_options_exclude_each_other(self):
        phone = self.phone('installed')
        status, output = phone.install('--wipe-android-data', '--wipe-data', stdin=ERASE)
        self.assertEqual(status, 2, output)
        self.assertIn('exclude each other', output)
        self.assertEqual(phone.calls(), W['installed-calls'], 'the phone was not contacted')


class Fidelity(Case):
    """The fake phone has what was seen on a phone, and lacks what a phone lacks. Each of these was a defect that
    the first run of the installer on a phone showed and the fake of that time had hidden."""

    def test_commands_bb10_does_not_have(self):
        phone = self.phone()
        os.mkdir(phone.path('tmp/empty'))
        for name in fakephone.ABSENT:
            status, _output, errors = phone.shell('%s /tmp/empty < /dev/null' % name)
            self.assertIn(status, (126, 127), name)
            self.assertRegex(errors, 'not found|cannot execute', name)
            # also for a script that arrives on standard input, and for one in a file
            status, _output, errors = phone.shell('sh -s', ('%s /tmp/empty\n' % name).encode())
            self.assertIn(status, (126, 127), name)
        self.assertTrue(os.path.isdir(phone.path('tmp/empty')), 'rmdir did not run')
        self.assertEqual(sorted(os.listdir(phone.path('bin'))), sorted(fakephone.TOOLS + ('sleep',)))
        self.assertEqual(set(fakephone.TOOLS) & set(fakephone.ABSENT), set())
        for name in ('sed', 'cut', 'sleep', 'awk', 'cat'):
            status, _output, errors = phone.shell('%s --version < /dev/null > /dev/null 2>&1; [ $? != 127 ]' % name)
            self.assertEqual(status, 0, name)

    def test_grep_date_and_cksum_as_on_bb10(self):
        phone = self.phone()
        phone.write('tmp/text', b'one two\nthree\n')
        for command in ('grep -o two /tmp/text', 'grep -A 1 one /tmp/text', 'grep -qo two /tmp/text',
                        "grep 'one\\|three' /tmp/text", "grep '' /tmp/text"):
            status, output, _errors = phone.shell(command)
            self.assertEqual((status, output), (2, ''), command)
        self.assertEqual(phone.shell('grep -c t /tmp/text')[:2], (0, '2\n'))
        self.assertEqual(phone.shell('date +%s')[:2], (0, '%s\n'))
        # /tmp is /dev/shmem on BB10: files, but no folders
        self.assertNotEqual(phone.shell('mkdir /tmp/folder')[0], 0)
        self.assertEqual(phone.shell(': > /tmp/file && echo ok')[:2], (0, 'ok\n'))
        self.assertRegex(phone.shell('date -t')[1], r'\A[0-9]{9,10}\n\Z')
        status, output, _errors = phone.shell('cksum < /tmp/text')
        self.assertEqual(status, 0)
        self.assertEqual(output.split(), [str(sdcard_import.cksum(b'one two\nthree\n')), '14', 'STDIN'])

    def test_objects_and_folders_as_on_a_phone(self):
        phone = self.phone()
        self.assertFalse(os.path.exists(phone.path('pps/services/power/battery')))
        self.assertEqual(sorted(os.listdir(phone.path('pps/services/power'))), ['control', 'shutdown', 'sleepstats'])
        self.assertIn(b'BatteryInfo:json:{"BatteryState":"READY","BatteryStatus":{"BatteryPresent":"YES",',
                      phone.read('pps/services/BattMgr/status'))
        self.assertIn(b'"StateOfBattery":"OK","StateOfCharge":80,"StateOfHealth":91}}',
                      phone.read('pps/services/BattMgr/status'))
        self.assertFalse(os.path.exists(phone.path('var/rootdata/bb2droid')), 'no run folder before an installation')
        (stock,) = [name for name in os.listdir(phone.path('apps')) if name.startswith('sys.smartcardnfcdriver.')]
        self.assertIn('.', stock[len('sys.smartcardnfcdriver.'):], 'the folder name of the stock app has dots')
        status, output = phone.run('status')
        self.assertEqual(status, 0, output)
        self.assertIn('battery:           80 %', output)

    def test_app_installer_and_the_length_of_the_path(self):
        phone = self.phone()
        bar = releaselib.Release(W['release'], 'standard').data('boot-chooser.bar')
        os.makedirs(phone.path('var/rootdata/bb2droid-install'))
        job = 'pps/system/installer/upd/current/job.boot-chooser.bar'
        for length, answered in ((24, True), (37, True), (48, True), (49, False), (61, False)):
            place = '/var/rootdata/bb2droid-install/'
            place = (place + 'x' * (length - len(place) - 4) + '.bar') if length > 37 else '/var/rootdata/%s.bar' % (
                'y' * (length - len('/var/rootdata/.bar')))
            self.assertEqual(len(place), length)
            phone.write(place[1:], bar)
            phone.write(job, ('action::install\npackage_location::%s%s\nextras::\n' % (phone.root, place)).encode())
            self.assertEqual(phone.shell('/usr/bin/sleep 1')[0], 0)
            self.assertEqual(b'result::success' in phone.read(job), answered, length)
        # the path the installer uses stays under the limit for every process number
        text = Sources('text').text('../bb10/boot-chooser/device-install.sh')
        (place,) = re.findall(r'(?m)^\tTB=(\S+)$', text)
        self.assertLessEqual(len(place.replace('$$', '9999999')), fakephone.PATH_LIMIT - 1, place)


class Transport(unittest.TestCase):
    """The ssh command line (no connection is made)."""

    def test_algorithms_the_phone_completes(self):
        from lib import transport
        folder = tempfile.mkdtemp(prefix='b2d-argv-')
        self.addCleanup(shutil.rmtree, folder, True)
        key = os.path.join(folder, 'not-a-key')
        with open(key, 'w') as stand_in:
            stand_in.write('stand-in: the installer never opens this file\n')
        with open(os.path.join(folder, 'config'), 'w') as config:
            config.write('host_address=127.0.0.1\nphone_address=192.0.2.1\n')
        os.chmod(os.path.join(folder, 'config'), 0o600)
        saved = os.environ.pop('BB2DROID_SSH', None)
        try:
            argv, kind = transport.ssh_command(folder, key)
        finally:
            if saved is not None:
                os.environ['BB2DROID_SSH'] = saved
        self.assertEqual(kind, 'ok')
        self.assertEqual(argv[0], 'ssh')
        self.assertEqual(argv[-1], 'root@192.0.2.1')
        self.assertEqual(argv[argv.index('-i') + 1], key)
        options = dict(argv[index + 1].split('=', 1) for index, word in enumerate(argv) if word == '-o')
        # The phone's sshd (2015) completes these and closes the connection on what a current ssh picks by itself.
        self.assertEqual(options['HostKeyAlgorithms'], 'ssh-rsa')
        self.assertEqual(options['PubkeyAcceptedAlgorithms'], 'ssh-rsa')
        self.assertEqual(options['KexAlgorithms'], 'diffie-hellman-group14-sha1')
        self.assertEqual(options['Ciphers'], 'aes128-ctr')
        self.assertEqual(options['MACs'], 'hmac-sha1')
        self.assertEqual(options['BatchMode'], 'yes')
        self.assertEqual(options['IdentitiesOnly'], 'yes')
        self.assertEqual(options['BindAddress'], '127.0.0.1')

    def test_cksum_answer_with_three_fields(self):
        from lib import transport

        class Answering(transport.Phone):
            def run(self, command, data=None):
                return 0, self.reply(data)

        phone = Answering([], b2dlog.Log(None, 'install'), INSTALLER)
        data = b'some bytes\n'
        good = '%d      %d STDIN\n' % (sdcard_import.cksum(data), len(data))
        phone.reply = lambda _data: good.encode()
        phone.upload('file', data)
        phone.reply = lambda _data: ('%d %d\n' % (sdcard_import.cksum(data), len(data))).encode()
        phone.upload('file', data)
        for bad in ('%d      %d STDIN\n' % (sdcard_import.cksum(data) ^ 1, len(data)),
                    '%d      %d STDIN\n' % (sdcard_import.cksum(data), len(data) + 1), ''):
            phone.reply = lambda _data, text=bad: text.encode()
            with self.assertRaises(transport.StepFailed):
                phone.upload('file', data)


def shaped_strings():
    """Strings with the shape of identifiers, made here so that the repository holds none."""
    seed = hashlib.sha256(b'identifier-shaped test strings').hexdigest()
    pairs = [seed[index:index + 2] for index in range(0, 12, 2)]
    digits = ''.join(str(int(char, 16) % 10) for char in seed[:15])
    return {
        'mac': ':'.join(pairs),
        'number': digits,
        'pin': seed[20:28].upper(),
        'network': 'Home-Network-' + seed[30:36],
        'address': '.'.join(str(int(seed[index:index + 2], 16)) for index in range(40, 48, 2)),
    }


class Log(Case):
    LINE = re.compile(r'\d\d:\d\d:\d\d ([a-z][a-z-]*)((?: [a-z][a-z0-9_]*=[^ ]+)+)\Z')

    def noisy(self):
        shaped = shaped_strings()
        noise = ('wlan0 address %(mac)s\nB2D probe-card node=%(mac)s\nB2D probe-battery pct=%(number)s\n'
                 'B2D note text=%(network)s\nPIN %(pin)s\nB2D probe-space free_kb=1 serial=%(number)s\n'
                 'ssid="%(network)s"\ninet %(address)s\nB2D end result=ok why=%(pin)s\n'
                 'B2D probe-card node=present extra\n B2D probe-card node=present\n' % shaped)
        return noise, shaped

    def check(self, phone, shaped):
        lines = phone.logs()
        self.assertTrue(lines)
        for line in lines:
            match = self.LINE.match(line)
            self.assertTrue(match, 'not a record line: %r' % line)
            fields = dict(pair.split('=', 1) for pair in match.group(2).split())
            self.assertTrue(b2dlog.valid(match.group(1), fields), 'not an allowed record: %r' % line)
        text = '\n'.join(lines)
        for value in shaped.values():
            self.assertNotIn(value, text)
            self.assertNotIn(value.lower(), text.lower())
        self.assertNotIn(phone.root, text)
        self.assertRegex(text, r'dropped lines=\d+')

    def test_log_holds_only_allowed_records(self):
        noise, shaped = self.noisy()
        phone = self.phone()
        phone.knob('noise', noise)
        status, output = phone.install('--with-autostart')
        self.assertEqual(status, 0, output)
        for value in shaped.values():
            self.assertNotIn(value, output, 'phone output is not shown unless asked for')
        self.assertSame({k: v for k, v in W['installed-state'].items() if not k.startswith(('.fake', 'apps/sys.'))
                         and k != ADDON + '/manifest'},
                        {k: v for k, v in phone.state().items() if not k.startswith(('.fake', 'apps/sys.'))
                         and k != ADDON + '/manifest'}, 'the installation is the same with a talkative phone')
        self.assertEqual(phone.run('status')[0], 0)
        self.assertEqual(phone.install('--dry-run', stdin='')[0], 0)
        self.assertRefused(phone.install('--flavour', 'dev', stdin='open to anyone with a cable\n' + UPDATE))
        phone.fail(r'^sh -s un-sticky', 1, 'before')
        self.assertEqual(phone.run('uninstall')[0], 4)
        phone.no_fail()
        self.assertEqual(phone.run('uninstall', '--break-lock')[0], 0)
        self.assertEqual(len([name for name in os.listdir(os.path.join(phone.config, 'logs'))]), 6)
        self.check(phone, shaped)

    def test_show_phone_output_reaches_the_terminal_only(self):
        noise, shaped = self.noisy()
        phone = self.phone('installed')
        phone.knob('noise', noise)
        status, output = phone.run('status', '--show-phone-output')
        self.assertEqual(status, 0, output)
        self.assertIn(shaped['mac'], output)
        self.check(phone, shaped)

    def test_log_files_are_private(self):
        phone = self.phone('installed')
        self.assertEqual(phone.run('status')[0], 0)
        folder = os.path.join(phone.config, 'logs')
        self.assertEqual(os.stat(folder).st_mode & 0o777, 0o700)
        for name in os.listdir(folder):
            self.assertEqual(os.stat(os.path.join(folder, name)).st_mode & 0o777, 0o600)

    def test_record_grammar(self):
        shaped = shaped_strings()
        log = b2dlog.Log(None, 'install')
        for step, fields in (('probe-card', {'node': shaped['mac']}), ('probe-battery', {'pct': shaped['number']}),
                             ('end', {'result': 'ok', 'why': shaped['pin']}), ('note', {'text': 'x'}),
                             ('step', {'name': shaped['network'], 'result': 'done'}),
                             ('card', {'bytes': shaped['number'] + '0' * 6}), ('probe-card', {})):
            self.assertFalse(b2dlog.valid(step, fields), (step, fields))
            with self.assertRaises(ValueError):
                log.record(step, **fields)

    def test_logs_command(self):
        phone = self.phone('installed')
        self.assertEqual(phone.run('status')[0], 0)
        status, output = phone.run('logs')
        self.assertEqual(status, 0, output)
        self.assertIn('probe-addon state=managed mstate=installed', output)
        shaped = shaped_strings()
        phone.write(ADDON + '/state/boot.log', ('boot one\nwlan %(mac)s up\nssid %(network)s\nserial %(number)s\n'
                                                'device %(number)s ready\naddr %(address)s\nPIN: %(pin)s\nboot two\n'
                                                % shaped).encode(), 0o600)
        status, output = phone.run('logs', '--collect')
        self.assertEqual(status, 0, output)
        self.assertIn('READ THE FILE', output)
        collected = [name for name in os.listdir(os.path.join(phone.config, 'logs')) if name.startswith('phone-logs-')]
        self.assertEqual(len(collected), 1)
        with open(os.path.join(phone.config, 'logs', collected[0])) as source:
            text = source.read()
        self.assertIn('boot one', text)
        self.assertIn('boot two', text)
        for value in shaped.values():
            self.assertNotIn(value, text)


class CommandLine(Case):
    def test_usage(self):
        phone = self.phone()
        for arguments in ((), ('frobnicate',), ('install',), ('install', '--release'), ('uninstall', '--flavour', 'x'),
                          ('install', '--release', W['release'], '--skip-check', 'firmware')):
            status, output = phone.run(*arguments)
            self.assertEqual(status, 2, (arguments, output))
        status, output = phone.run('--help')
        self.assertEqual(status, 0)
        self.assertIn('bb2droid uninstall', output)
        # the two options that erase say what each erases
        self.assertRegex(output, r'--wipe-android-data +on a card that already has this layout: erase the Android user')
        self.assertIn('The partition table and the BB10', output)
        self.assertRegex(output, r'--wipe-data +on a card that already has this layout: erase THE WHOLE CARD')
        self.assertEqual(phone.calls(), [])

    def test_status(self):
        status, output = self.phone().run('status')
        self.assertEqual(status, 0, output)
        self.assertIn('installation:      none', output)
        phone = self.phone('installed')
        before = phone.state()
        status, output = phone.run('status')
        self.assertEqual(status, 0, output)
        self.assertIn('manifest state installed', output)
        self.assertSame(before, phone.state(), 'status')

    def test_connection_failure(self):
        phone = self.phone()
        phone.fail(r'.', 1, 'before')
        status, output = phone.install()
        self.assertEqual(status, 4, output)
        self.assertIn('connection to the phone failed', output)

    def test_entry_point_needs_a_key_and_reads_none(self):
        config = os.path.join(W['work'], 'empty-config')
        environment = {key: value for key, value in os.environ.items() if key != 'BB2DROID_SSH'}
        environment['BB2DROID_CONFIG_DIR'] = config
        done = subprocess.run([sys.executable, os.path.join(INSTALLER, 'bb2droid'), 'status'], env=environment,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.assertEqual(done.returncode, 3, done.stdout)
        self.assertIn(b'--ssh-key', done.stdout)


def shell_code(text):
    """The text of a shell script without its comments and without what is inside quotes (awk programs,
    messages), keeping the commands of $( ) also where they stand inside double quotes. What is left is
    command words, options and unquoted arguments."""
    out = []
    position, end = 0, len(text)

    def command(closer):
        """Copy code up to the `)` that closes a $( ) or ( ), or to the end of the text."""
        nonlocal position
        depth = 0
        while position < end:
            char = text[position]
            if char == '\\':
                out.append(text[position:position + 2])
                position += 2
            elif char == "'":
                position = text.find("'", position + 1)
                position = end if position < 0 else position + 1
                out.append("''")
            elif char == '"':
                position += 1
                quoted()
            elif char == '#' and (position == 0 or text[position - 1] in ' \t\n;(&|'):
                position = text.find('\n', position)
                position = end if position < 0 else position
            elif text.startswith('$(', position):
                out.append('$(')
                position += 2
                command(True)
                out.append(')')
            else:
                if char == '(':
                    depth += 1
                elif char == ')':
                    if depth == 0 and closer:
                        position += 1
                        return
                    depth = max(depth - 1, 0)
                out.append(char)
                position += 1

    def quoted():
        """Skip a double-quoted string, copying only the commands of the $( ) in it."""
        nonlocal position
        out.append('"')
        while position < end:
            char = text[position]
            if char == '\\':
                position += 2
            elif char == '"':
                position += 1
                break
            elif text.startswith('$(', position):
                out.append('$(')
                position += 2
                command(True)
                out.append(')')
            else:
                position += 1
        out.append('"')

    command(False)
    return ''.join(out)


EMMC_DIR = 'var/bb2droid/emmc'


class Emmc(Case):
    """The installation on the internal storage (fork; --storage emmc): Android's images as files in BB10's data
    partition, written through the phone, mapped by (a stand-in for) emmc-map, the map in the boot bundle."""

    def emmc_phone(self, card=False, free_kb=9000000):
        phone = self.phone()
        if not card:
            os.remove(phone.path('dev/emmc/sd0'))
        phone.knob('df-free-kb', '%d\n' % free_kb)
        return phone

    def emmc_install(self, phone, *arguments, release='release-emmc'):
        return phone.install('--storage', 'emmc', *arguments, stdin='', release=release)

    def assertInstalled(self, phone, userdata=1 << 30):
        chosen = releaselib.Release(W['release-emmc'], 'standard')
        cache = os.path.join(phone.config, 'cache')
        for name, role in (('system', 'system.img'), ('vendor', 'vendor-emmc.img')):
            with open(chosen.image(role, cache, lambda text: None), 'rb') as image:
                self.assertEqual(phone.read('%s/%s.img' % (EMMC_DIR, name)), image.read(), name)
        self.assertEqual(os.path.getsize(phone.path(EMMC_DIR + '/userdata.img')), userdata)
        with open(phone.path(EMMC_DIR + '/userdata.img'), 'rb') as data:
            self.assertEqual(data.read(MIB), bytes(MIB), 'the start of the user data is zero: Android formats it')
        area = read_area(phone.root, (EMMC_DIR + '/firmware.img', 0))
        self.assertEqual(area, radio(*SLOTS), 'the Wi-Fi, Bluetooth and GPU files are in firmware.img')
        text = phone.read(ADDON + '/state/emmc.map')
        self.assertTrue(text.startswith(b'BB2DROID-EMMC-MAP 1\ndevice /dev/emmc/user0 offset 2883584 size 27893760\n'))
        self.assertEqual(emmclib.map_sizes(text), {'system': len(phone.read(EMMC_DIR + '/system.img')),
                                                   'vendor': len(phone.read(EMMC_DIR + '/vendor.img')),
                                                   'userdata': userdata, 'firmware': 3 * MIB})
        bundle = phone.read(ADDON + '/state/boot.bundle')
        self.assertEqual(bundle, emmclib.fill_slot(chosen.data('boot-emmc.bundle'), text))
        self.assertEqual(phone.read(ADDON + '/data/emmc-map'), chosen.data('emmc-map'))
        sums = dict(line.split('=', 1) for line in phone.read(ADDON + '/data/sums').decode().splitlines())
        for name, data in (('bundle', bundle), ('emmc.map', text), ('emmc-map', chosen.data('emmc-map'))):
            self.assertEqual(sums[name], '%s:%d' % (hashlib.sha256(data).hexdigest(), len(data)), name)
        self.assertIn('emmc-map', phone.read(ADDON + '/data/trusted').decode().split())
        self.assertIn(b'\nstorage=emmc\n', b'\n' + phone.read(ADDON + '/state/settings'))
        manifest = phone.manifest()
        self.assertIn('\nstate=installed\n', manifest)
        self.assertIn('emmc - state=written system=%s vendor=%s userdata=%d map=%s\n' % (
            chosen.assets['system.img'].get('unpacked_sha256', chosen.sha256('system.img')),
            chosen.assets['vendor-emmc.img']['unpacked_sha256'],
            userdata, hashlib.sha256(text).hexdigest()), manifest)
        self.assertIn('dir /var/bb2droid created=1\n', manifest)
        self.assertFalse(os.path.exists(phone.path(ADDON + '/stage')), 'the stage folder is gone')
        self.assertFalse(os.path.exists(phone.path(ADDON + '/lock')), 'the lock is released')
        return text

    def test_installation_on_the_internal_storage(self):
        phone = self.emmc_phone()
        status, output = self.emmc_install(phone, '--userdata-gib', '1')
        self.assertEqual(status, 0, output)
        self.assertInstalled(phone)
        for line in ('emmc      done', 'wifi-bt   done', 'emmc-map  done', 'bundle    done', 'finish    done'):
            self.assertIn(line, output)
        self.assertNotIn('ERASED', output, 'no card is erased')
        log = '\n'.join(phone.logs())
        self.assertIn(' emmc-extent name=userdata first=0 sector=', log)
        self.assertNotIn(phone.root, log)

    def test_second_run_changes_nothing(self):
        phone = self.emmc_phone()
        self.assertEqual(self.emmc_install(phone, '--userdata-gib', '1')[0], 0)
        before = phone.state()
        status, output = self.emmc_install(phone)
        self.assertEqual(status, 0, output)
        for name in ('tools', 'emmc', 'wifi-bt', 'emmc-map', 'bundle', 'app', 'finish'):
            self.assertIn('\n%-9s already in place\n' % name, output, name)
        self.assertIn('\nfinish    already in place\n', output)
        self.assertSame(before, phone.state(), 'a second run changes nothing')

    def test_a_card_in_the_phone_is_not_touched(self):
        phone = self.emmc_phone(card=True)
        before = phone.state()['dev/emmc/sd0']
        status, output = self.emmc_install(phone, '--userdata-gib', '1')
        self.assertEqual(status, 0, output)
        self.assertEqual(phone.state()['dev/emmc/sd0'], before)
        self.assertNotIn('card.sh', '\n'.join(phone.calls()))

    def test_dry_run_changes_nothing(self):
        phone = self.emmc_phone()
        before = phone.state()
        status, output = self.emmc_install(phone, '--userdata-gib', '1', '--dry-run')
        self.assertEqual(status, 0, output)
        self.assertSame(before, phone.state(), 'a dry run changes nothing')
        self.assertEqual(writing_calls(phone.calls()), [])
        self.assertIn('emmc      would be done (dry run)', output)

    def test_files_that_moved_give_a_new_map_and_bundle(self):
        phone = self.emmc_phone()
        self.assertEqual(self.emmc_install(phone, '--userdata-gib', '1')[0], 0)
        old = phone.read(ADDON + '/state/emmc.map')
        phone.knob('emmc-map-shift', '8192\n')
        status, output = self.emmc_install(phone)
        self.assertEqual(status, 0, output)
        self.assertIn('emmc-map  done', output)
        self.assertIn('bundle    done', output)
        self.assertIn('rehearsal mode', output)
        self.assertNotEqual(self.assertInstalled(phone), old)
        self.assertIn(b'armed=0', phone.read(ADDON + '/state/settings'))

    def test_a_map_that_does_not_read_back_is_not_used(self):
        phone = self.emmc_phone()
        phone.knob('emmc-verify-fails', '1\n')
        status, output = self.emmc_install(phone, '--userdata-gib', '1')
        self.assertEqual(status, 4, output)
        self.assertIn('emmc-map', output)
        self.assertFalse(os.path.exists(phone.path(ADDON + '/state/boot.bundle')), 'no bundle without a proved map')
        self.assertFalse(os.path.exists(phone.path(ADDON + '/state/emmc.map')))
        self.assertNotIn(b'storage=emmc', phone.read(ADDON + '/state/settings'))
        self.assertTrue(os.path.exists(phone.path(ADDON + '/state/disable')), 'the chooser stays off')
        phone.knob('emmc-verify-fails')
        status, output = self.emmc_install(phone)
        self.assertEqual(status, 0, output)
        self.assertInstalled(phone)

    def test_resume_after_a_lost_connection_while_writing(self):
        for mode in ('before', 'half', 'after'):
            phone = self.emmc_phone()
            phone.fail(r'emmc\.sh put system', 1, mode)
            status, output = self.emmc_install(phone, '--userdata-gib', '1')
            self.assertEqual(status, 4, (mode, output))
            phone.no_fail()
            status, output = self.emmc_install(phone)
            self.assertEqual(status, 0, (mode, output))
            self.assertInstalled(phone)

    def test_uninstall_deletes_the_files(self):
        phone = self.emmc_phone()
        self.assertEqual(self.emmc_install(phone, '--userdata-gib', '1')[0], 0)
        status, output = phone.run('uninstall')
        self.assertEqual(status, 0, output)
        self.assertIn('emmc      Android\'s image files on the internal storage deleted', output)
        self.assertFalse(os.path.exists(phone.path('var/bb2droid')))
        self.assertFalse(os.path.exists(phone.path(ADDON)))
        self.assertIn('Nothing of bb2droid is left on the phone.', output)

    def test_without_the_app(self):
        phone = self.emmc_phone()
        status, output = self.emmc_install(phone, '--userdata-gib', '1', '--without-app')
        self.assertEqual(status, 0, output)
        self.assertInstalled(phone)
        self.assertIn('app       left out (--without-app)', output)
        self.assertIn('boot-chooser.sh go', output)
        self.assertFalse(os.path.exists(phone.path('apps/' + make_fixture_release.DNAME)), 'no app')
        self.assertNotIn('job.boot-chooser.bar', '\n'.join(phone.calls()))
        self.assertIn('\nstate=installed\n', phone.manifest())
        self.assertFalse(os.path.exists(phone.path(ADDON + '/state/disable')), 'the chooser is on')

    def test_status_names_the_internal_storage(self):
        phone = self.emmc_phone()
        self.assertEqual(self.emmc_install(phone, '--userdata-gib', '1')[0], 0)
        status, output = phone.run('status')
        self.assertEqual(status, 0, output)
        self.assertIn('Android storage:   internal storage, written by this installer', output)
        self.assertIn('Wi-Fi/BT files:    copied to the internal storage by this installer', output)

    def test_refusals(self):
        phone = self.emmc_phone()
        before = phone.state()
        self.assertRefused(self.emmc_install(phone, release='release'), 'no files for the internal storage')
        self.assertRefused(self.emmc_install(self.emmc_phone(free_kb=500000), '--userdata-gib', '1'), 'KiB free')
        self.assertEqual(self.emmc_install(phone, '--userdata-gib', '99')[0], 2)
        self.assertEqual(phone.install('--userdata-gib', '2', stdin=ERASE)[0], 2, '--userdata-gib needs emmc')
        self.assertSame(before, phone.state(), 'a refusal changes nothing')
        self.assertEqual(self.emmc_install(phone, '--userdata-gib', '1')[0], 0)
        self.assertRefused(self.emmc_install(phone, '--userdata-gib', '2'), 'cannot be resized')


class Sources(Case):
    """Checks of the text of the scripts and modules."""
    SCRIPTS = ('phone/common.sh', 'phone/probe.sh', 'phone/step.sh', 'phone/card.sh', 'phone/firmware.sh',
               'phone/emmc.sh', '../bb10/autostart-hook/device-hook.sh')
    # Every script that runs in the phone's shell, whoever sends it there.
    PHONE_SCRIPTS = SCRIPTS + (
        '../bb10/boot-chooser/boot-chooser.sh', '../bb10/boot-chooser/start.sh',
        '../bb10/boot-chooser/device-install.sh', '../bb10/boot-chooser/device-remove.sh',
        '../bb10/loader/loader-logs.sh', '../bb10/loader/loader-stage.sh',
        '../tools/hardening/harden.sh', '../tools/register-dump/device-regdump.sh',
        '../tools/screen-timeout/keepon.sh', '../tools/modem-probe/modem-probe.sh')
    # Scripts of the computer that hand command lines to the phone's shell (the first argument of "$RSSH").
    SENDERS = ('../bb10/boot-chooser/install.sh', '../bb10/boot-chooser-app/install.sh', '../bb10/loader/push.sh',
               '../bb10/loader/push-blob.sh', '../tools/host-run/handoff.sh', '../tools/host-run/ramconsole.sh')
    # Commands BB10 does not have (fakephone.ABSENT: seen on a phone) and shell features its ksh lacks.
    ABSENT = re.compile(r'(?<![\w.$/{-])(%s|local|bash)(?![\w.=/-])|\[\[|<<' % '|'.join(fakephone.ABSENT))
    # For the installer's own scripts also: commands nobody has seen on a phone, and dd skip=, which on the phone
    # reads from the start of the card.
    UNSEEN = re.compile(r'(?<![\w.$/{-])(tail|stat|mktemp|readlink|basename|dirname|wc|sort|touch|expr|sha256sum|'
                        r'shasum|md5sum)(?![\w.=/-])|skip=[^0]')
    # Options and forms that fail on the phone, looked for in the text with its quotes: grep -o and -A, `\|` in a
    # grep pattern, an empty grep pattern, sed -E, date +%s (prints `%s`; the seconds are `date -t`).
    FORMS = re.compile(r"""\bgrep\s+(-[A-Za-z]*\s+)*-[A-Za-z]*[oA]|\bgrep\b[^|;]*\\\||\bgrep\s+(-[A-Za-z]+\s+)*(''|"")(\s|$)|"""
                       r"""\bsed\s+-[A-Za-z]*E|\bdate\s+["']?\+[^\s"']*%s""")

    def text(self, relative):
        with open(os.path.join(INSTALLER, relative), encoding='utf-8') as source:
            return source.read()

    def code(self, relative):
        return '\n'.join(line for line in self.text(relative).splitlines() if not line.lstrip().startswith('#'))

    def test_phone_scripts_parse(self):
        for relative in self.SCRIPTS[1:]:
            both = self.text(self.SCRIPTS[0]) + self.text(relative)
            done = subprocess.run([SHELL, '-n', '/dev/stdin'], input=both.encode(), stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT)
            # ksh93 -n also prints style warnings ("... is slower than ((...))"); the Linux runner's
            # ksh93 prints some the macOS one does not. Only errors count: the phone's shell is not ksh93.
            errors = [line for line in done.stdout.splitlines() if b': warning: ' not in line]
            self.assertEqual((done.returncode, errors), (0, []), relative)

    def absent_in(self, text, strict=False):
        """(line, what) for every use of something the phone does not have."""
        found = []
        for line in shell_code(text).splitlines():
            match = self.ABSENT.search(line) or (strict and self.UNSEEN.search(line))
            if match:
                found.append((line.strip(), match.group(0)))
        for line in text.splitlines():
            match = None if line.lstrip().startswith('#') else self.FORMS.search(line)
            if match:
                found.append((line.strip(), match.group(0)))
        return found

    def test_the_check_finds_what_the_phone_lacks(self):
        for line in ('rmdir "$LOCK" 2> /dev/null || fail unlock', 'x=$(printf "%s" "$y")', 'a | head -1',
                     'n=$(echo "$l" | tr -d x)', 'if [ "$(id -u)" = 0 ]; then', 'say "$(ls | xargs)"',
                     'grep -o "x" f', 'grep -qA 2 x f', "grep 'a\\|b' f", 'grep "" f', 't=$(date +%s)',
                     "sed -E 's/a/b/' f", 'find . -name x', 'seq 1 3', 'echo x | tee f',
                     'diff a b', 'od -An f', 'strings f', 'uniq f', 'paste a b', '( sleep 1; rmdir d ) &'):
            self.assertTrue(self.absent_in(line + '\n'), line)
        for line in ("awk '{ printf \"%s \", $0 }' f", 'say "no printf, head, tr here"', '# rmdir is not there',
                     'rm_empty_dir "$LOCK"', 'grep -q x f', 'id=$1; print -r - "$id"', 'date -t',
                     'dd if=x bs=512 skip=0 count=1', "print -r - \"it can't find $(awk '{ printf 1 }' f)\""):
            self.assertEqual(self.absent_in(line + '\n'), [], line)
        self.assertTrue(self.absent_in('dd if=x skip=4\n', strict=True))
        self.assertTrue(self.absent_in('n=$(wc -l < f)\n', strict=True))

    def test_phone_scripts_use_only_what_the_phone_has(self):
        for relative in self.PHONE_SCRIPTS:
            self.assertEqual(self.absent_in(self.text(relative), strict=relative in self.SCRIPTS), [], relative)
        for relative in self.SENDERS:
            sent = re.findall(r'"\$RSSH" ("(?:[^"\\]|\\.)*"|\'[^\']*\')', self.text(relative))
            self.assertTrue(sent, relative)
            for command in sent:
                self.assertEqual(self.absent_in(command[1:-1].replace('\\"', '"').replace('\\$', '$') + '\n'), [],
                                 '%s: %s' % (relative, command))

    def test_every_phone_script_is_checked(self):
        # a phone script is one that sets the phone's PATH
        root = os.path.dirname(INSTALLER)
        found = set()
        for folder, dirs, files in os.walk(root):
            dirs[:] = [name for name in dirs if name not in ('out', 'local', '.git', 'hosttest')]
            for name in files:
                if name.endswith('.sh'):
                    path = os.path.join(folder, name)
                    with open(path, encoding='utf-8', errors='replace') as source:
                        if any(re.match(r'\s*PATH=/proc/boot', line) for line in source):
                            found.add(os.path.relpath(path, root))
        listed = {os.path.normpath(os.path.join('installer', relative)) for relative in self.PHONE_SCRIPTS}
        self.assertEqual(sorted(found - listed - {'tools/register-dump/host-test.sh'}), [])
        # the fake phone gives a script the phone's commands by rewriting this line, so the scripts it runs have it
        for relative in ('phone/common.sh', '../bb10/boot-chooser/device-install.sh',
                         '../bb10/boot-chooser/device-remove.sh'):
            self.assertEqual(self.text(relative).count('\nPATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/base/bin\n'),
                             1, relative)

    def test_every_reason_is_in_the_grammar(self):
        reasons = set()
        for relative in self.SCRIPTS:
            reasons |= set(re.findall(r'(?<![=\w])fail ([a-z][a-z-]*)', self.code(relative)))
            reasons |= set(re.findall(r'why=([a-z][a-z-]*)', self.code(relative)))
        for name in os.listdir(os.path.join(INSTALLER, 'lib')):
            if name.endswith('.py'):
                reasons |= set(re.findall(r"(?:Refusal|StepFailed)\(\s*'([a-z-]+)'", self.text('lib/' + name)))
        self.assertGreater(len(reasons), 30)
        for reason in sorted(reasons):
            self.assertTrue(b2dlog.valid('end', {'result': 'failed', 'why': reason}), reason)

    def test_every_record_of_the_scripts_is_in_the_grammar(self):
        for relative in self.SCRIPTS:
            for step, rest in re.findall(r'\brec "([a-z][a-z-]*)((?: [a-z_0-9]+=[^ "]+)*)', self.code(relative)):
                self.assertIn(step, b2dlog.STEPS, '%s: %s' % (relative, step))
                for key in re.findall(r' ([a-z_0-9]+)=', rest):
                    self.assertIn(key, b2dlog.STEPS[step], '%s: %s %s' % (relative, step, key))

    def test_every_step_can_report_a_failure(self):
        # `fail` answers with the name of the step it was called as, so each of those names must be loggable
        steps = set()
        for relative in ('phone/step.sh',):
            for labels in re.findall(r'(?m)^([a-z][a-z |-]*)\)$', self.text(relative)):
                steps |= set(labels.split(' | '))
        self.assertGreater(len(steps), 20)
        for step in sorted(steps):
            self.assertTrue(b2dlog.valid(step, {'result': 'fail', 'why': 'usage'}), step)

    def test_profile_matches_the_firmware_header(self):
        header = self.text('../devices/classic/bb10/tzwdt-firmware-profile.h')
        digits = ''.join(re.findall(r'0x([0-9a-f]{2})\b', header))
        for name, (size, sha256) in profile.FIRMWARE.items():
            self.assertIn(sha256, digits, name)
            self.assertRegex(header, r'\b%du\b' % size, name)

    def test_installer_reads_no_key_and_asks_no_passcode(self):
        for name in sorted(os.listdir(os.path.join(INSTALLER, 'lib'))):
            if not name.endswith('.py'):
                continue
            code = self.code('lib/' + name)
            self.assertNotIn('getpass', code, name)
            self.assertNotIn('sshpass', code, name)
            self.assertNotRegex(code, r'open\([^)]*key', name)

    def test_fixture_release_is_reproducible(self):
        again = os.path.join(W['work'], 'release-again')
        make_fixture_release.make(again, os.path.join(W['work'], 'sha256-file'))
        for name in os.listdir(W['release']):
            with open(os.path.join(W['release'], name), 'rb') as one, open(os.path.join(again, name), 'rb') as two:
                self.assertEqual(one.read(), two.read(), name)


if __name__ == '__main__':
    unittest.main(verbosity=2)
