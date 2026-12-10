# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Command line of installer/bb2droid."""
import argparse
import os
import re
import sys
import time

from . import VERSION, b2dlog, emmc as emmclib, install, package, release as releaselib, transport, uninstall
from .transport import Refusal, StepFailed

USAGE = """\
bb2droid install   --release FOLDER|ZIP [--flavour standard|dev] [--with-autostart] [--dry-run]
                   [--wipe-android-data | --wipe-data] [--storage sd|emmc] [--userdata-gib N] [--without-app]
bb2droid guided    --release FOLDER|ZIP [--flavour standard|dev]
bb2droid uninstall [--keep-hook] [--blank-card] [--dry-run]
bb2droid status
bb2droid logs      [--collect]

Installs bb2droid on a BlackBerry Classic (SQC100-1, BB10 10.3.3.3216) that is rooted with AutoRoot and
connected by USB, from a release folder or a release zip, and removes it again. The microSD card stays in
the phone and is written through it.

  install     checks the release files against release.json, looks at the phone (read-only) and refuses
              what it does not know, then places the boot chooser, its tools and the boot bundle, writes
              the card (after you type a phrase that says what is erased), and installs the Boot Chooser
              app. Run again, it changes nothing; after an interruption it continues. A card that already
              has the layout is updated: only the Android system and vendor partitions are replaced.
  guided      the same installation with explanations, as the macOS launcher of a release zip runs it:
              asks once for the path of your SSH key and remembers it, shows `status` and a dry run, asks
              before it starts, runs `install`, and when the app step finds the phone locked, waits for you
              to unlock it and continues. Ends with what to do next.
  uninstall   removes what the manifest on the phone lists, and nothing else.
  status      read-only summary of what is on the phone.
  logs        shows the last log of this program; --collect also copies the boot chooser's logs from the
              phone into a file, filtered, for you to read before you attach it to an issue.

Options
  --release FOLDER|ZIP  folder with release.json and the files it names, or a release zip (it is checked,
                        and its release folder unpacked into cache/releases/ of the configuration folder)
  --flavour NAME        standard (default; for guided, the release's only flavour) or dev; dev asks for a
                        typed confirmation
  --with-autostart      place the autostart hook when the phone has none (default: do not place one)
  --wipe-android-data   on a card that already has this layout: erase the Android user data (apps, their
                        data, accounts, settings) and nothing else. The partition table and the BB10
                        partition with its files are kept; Android formats the user data at its next start
  --wipe-data           on a card that already has this layout: erase THE WHOLE CARD and write it anew.
                        The BB10 partition with its files and the Android user data are lost
  --storage sd|emmc     where Android goes: sd (default), the microSD card; emmc, the phone's internal
                        storage, as files in BB10's own data partition (the release needs its eMMC files;
                        docs/emmc-install.md). BB10 and its data stay untouched; no card is needed. With
                        emmc, --wipe-android-data and --wipe-data both erase only Android's user data
  --userdata-gib N      internal storage: GiB for Android's user data (1 to 12, default 4), taken from
                        BB10's free space; fixed once made
  --without-app         leave the Boot Chooser app out: for a phone whose app installer does not take the
                        unsigned app. The chooser then asks with its own dialog at every start of BB10 and
                        is started from a root shell (boot-chooser.sh go)
  --keep-hook           uninstall: leave an autostart hook the installer placed
  --blank-card          uninstall: overwrite the partition table of the card (typed confirmation)
  --dry-run             look and report what would be done; change nothing
  --skip-check NAME     continue although the battery level or the free space cannot be read or is low
                        (NAME: battery, space; may be given twice)
  --break-lock          take over the installer lock left by an interrupted run
  --ssh-key PATH        your private key for the phone's root account (or ssh_key=PATH in the file
                        `config` of the configuration folder). The file is only passed to ssh.
  --show-phone-output   print what the phone answers on the terminal (it is never written to the log)
  --version, --help

Environment
  BB2DROID_CONFIG_DIR   configuration folder (default ~/.config/bb2droid): config, known_hosts, logs/, cache/
                        (unpacked images, and the release folder of the last release zip given)
  BB2DROID_SSH          a program used in place of ssh: called with one argument, a command for the phone's
                        root shell; standard input and output pass through

Exit status: 0 done, 2 usage, 3 refused (nothing or nothing more was changed), 4 a step failed.
"""

_FILTER_MASKS = (
    (re.compile(r'([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}'), '<MAC>'),
    (re.compile(r'([0-9]{1,3}\.){3}[0-9]{1,3}'), '<IP>'),
    (re.compile(r'(?<![0-9A-Fa-f])[0-9]{14,16}(?![0-9A-Fa-f])'), '<NUMBER>'),
    (re.compile(r'\bPIN\b[\s:=#"\']{0,4}(0x)?[0-9A-Fa-f]{8}\b', re.I), '<PIN>'),
)
_FILTER_DROP = (
    re.compile(r'ssid|bssid|psk|@gmail|account \{name|serial|imei', re.I),
    re.compile(r"kbd:? key [0-9]+|kbd rows|special (key )?[a-z]+ (down|up)|touch: finger|touch report|"
               r"touch: report|column 7|echo -n '"),
)


def filter_log(text):
    """The filter of tools/host-run/common.sh (filter_log), plus masks for long numbers and PINs."""
    kept = []
    for line in text.splitlines():
        if any(pattern.search(line) for pattern in _FILTER_DROP):
            continue
        for pattern, mask in _FILTER_MASKS:
            line = pattern.sub(mask, line)
        kept.append(line)
    return '\n'.join(kept) + '\n'


class Ui:
    def say(self, text):
        print(text)
        sys.stdout.flush()

    def ask(self):
        sys.stdout.write('> ')
        sys.stdout.flush()
        return sys.stdin.readline().rstrip('\r\n')


def _parser():
    parser = argparse.ArgumentParser(prog='bb2droid', add_help=False, usage=argparse.SUPPRESS)
    parser.add_argument('command', nargs='?')
    parser.add_argument('--release')
    parser.add_argument('--flavour', choices=releaselib.FLAVOURS)
    parser.add_argument('--with-autostart', action='store_true')
    parser.add_argument('--wipe-data', action='store_true')
    parser.add_argument('--wipe-android-data', action='store_true')
    parser.add_argument('--storage', choices=('sd', 'emmc'), default='sd')
    parser.add_argument('--userdata-gib', type=int)
    parser.add_argument('--without-app', action='store_true')
    parser.add_argument('--keep-hook', action='store_true')
    parser.add_argument('--blank-card', action='store_true')
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--skip-check', action='append', default=[], choices=('battery', 'space'))
    parser.add_argument('--break-lock', action='store_true')
    parser.add_argument('--ssh-key')
    parser.add_argument('--show-phone-output', action='store_true')
    parser.add_argument('--collect', action='store_true')
    parser.add_argument('--version', action='store_true')
    parser.add_argument('-h', '--help', action='store_true')
    return parser


def _logs(config_dir, options, ui, here):
    folder = os.path.join(config_dir, 'logs')
    names = sorted(name for name in (os.listdir(folder) if os.path.isdir(folder) else []) if name.endswith('.log'))
    if options.collect:
        argv, _kind = transport.ssh_command(config_dir, options.ssh_key)
        phone = transport.Phone(argv, b2dlog.Log(None, 'logs'), here)
        parts = []
        for name in ('boot.log', 'steps.log', 'handoff.log'):
            _status, output = phone.run('cat /var/addons/bb2droid/state/%s 2>/dev/null' % name)
            parts.append('==== %s\n%s' % (name, filter_log(output.decode('utf-8', 'replace'))))
        os.makedirs(folder, mode=0o700, exist_ok=True)
        path = os.path.join(folder, 'phone-logs-%s.txt' % time.strftime('%Y%m%d-%H%M%S'))
        with open(path, 'w', encoding='utf-8') as collected:
            collected.write(''.join(parts))
        ui.say('The boot chooser\'s logs were copied to: %s' % path)
        ui.say('They were filtered (addresses masked, lines about networks, accounts, keys and touches dropped), '
               'but a filter cannot know everything. READ THE FILE before you attach it to an issue.')
        return 0
    if not names:
        ui.say('No log yet in %s' % folder)
        return 0
    path = os.path.join(folder, names[-1])
    ui.say('Last log: %s' % path)
    with open(path, encoding='ascii') as last:
        sys.stdout.write(last.read())
    return 0


def config_folder():
    return os.environ.get('BB2DROID_CONFIG_DIR') or os.path.join(os.path.expanduser('~'), '.config', 'bb2droid')


def main(arguments=None, outcome=None):
    """Run one command. Returns the exit status. `outcome`, a dict when given (the guided installation passes
    one), receives `why` (the word of a refusal or failure) and, for install, `acted` (the steps that acted or
    would act), `restart` (the card was written: BB10 has to be restarted) and `phrase` (the phrase the card
    step asks for, when known)."""
    parser = _parser()
    try:
        options = parser.parse_args(arguments)
    except SystemExit:
        sys.stderr.write(USAGE)
        return 2
    if options.help:
        sys.stdout.write(USAGE)
        return 0
    if options.version:
        print('bb2droid installer %s' % VERSION)
        return 0
    if options.command not in ('install', 'guided', 'uninstall', 'status', 'logs'):
        sys.stderr.write(USAGE)
        return 2
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    config_dir = config_folder()
    ui = Ui()
    if options.command == 'logs':
        try:
            return _logs(config_dir, options, ui, here)
        except (Refusal, StepFailed) as problem:
            ui.say(str(problem))
            return 3
    if options.command in ('install', 'guided') and not options.release:
        sys.stderr.write('%s needs --release FOLDER or --release ZIP\n\n' % options.command + USAGE)
        return 2
    if options.wipe_data and options.wipe_android_data:
        sys.stderr.write('--wipe-android-data (only the Android user data) and --wipe-data (the whole card) '
                         'exclude each other\n\n' + USAGE)
        return 2
    if options.userdata_gib is not None and (options.storage != 'emmc' or not
                                             emmclib.MIN_USERDATA_GIB <= options.userdata_gib <= emmclib.MAX_USERDATA_GIB):
        sys.stderr.write('--userdata-gib goes with --storage emmc and takes %d to %d\n\n'
                         % (emmclib.MIN_USERDATA_GIB, emmclib.MAX_USERDATA_GIB) + USAGE)
        return 2
    if options.command == 'guided':
        from . import guide
        return guide.run(options, config_dir, here, ui)
    options.flavour = options.flavour or 'standard'
    outcome = {} if outcome is None else outcome
    log = b2dlog.Log(os.path.join(config_dir, 'logs'), options.command)
    log.record('run', command=options.command, version=VERSION, dry=int(options.dry_run), flavour=options.flavour,
               storage=options.storage)
    installer = None
    try:
        if options.command == 'install':
            ui.say('Checking the release files ...')
            folder = options.release
            if os.path.isfile(folder):
                folder = package.unpack(folder, os.path.join(config_dir, 'cache'), ui.say)
            chosen = releaselib.Release(folder, options.flavour)
            count = chosen.verify(ui.say)
            log.record('release', result='ok', release=chosen.id, flavour=chosen.flavour, assets=count)
        argv, kind = transport.ssh_command(config_dir, options.ssh_key)
        log.record('transport', usb=kind)
        phone = transport.Phone(argv, log, here, options.show_phone_output)
        if options.command == 'install':
            installer = install.Installer(phone, log, ui, chosen, options, os.path.join(config_dir, 'cache'))
            installer.run()
        elif options.command == 'uninstall':
            uninstall.Uninstaller(phone, log, ui, options).run()
        else:
            uninstall.status(phone, log, ui, options)
        log.record('end', result='ok')
        status = 0
    except Refusal as problem:
        ui.say('')
        ui.say('REFUSED: %s' % problem)
        log.record('end', result='refused', why=problem.why)
        outcome['why'] = problem.why
        status = 3
    except StepFailed as problem:
        ui.say('')
        ui.say('FAILED: %s' % problem)
        ui.say('What was done so far is recorded on the phone. `bb2droid install` continues from there; '
               '`bb2droid uninstall` removes it.')
        log.record('end', result='failed', why=problem.why)
        outcome['why'] = problem.why
        status = 4
    if installer is not None:
        outcome.update(acted=list(installer.acted), restart=installer.unmounted, phrase=installer.card_phrase)
    if log.path:
        ui.say('Log: %s' % log.path)
    log.close()
    return status
