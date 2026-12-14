# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
from __future__ import print_function
# Simulation of initramfs/test/init with the real armhf busybox.  Python 2, run
# inside the build image (the Docker VM runs 32-bit ARM binaries), from
# kernel/msm8960, after q20_android_test_defconfig was built once (the build
# leaves the busybox package in /src/dl of the volume; bb2droid-kernel-src by default):
#
#   docker run --rm -v bb2droid-kernel-src:/src:ro -v "$PWD":/tool:ro bb2droid-kernel-build sh -c \
#     'mkdir /bbx && dpkg-deb -x /src/dl/busybox-static_1.22.0-15ubuntu1.4_armhf.deb /bbx &&
#      python /tool/initramfs/test/sim-init.py "q20init.hold=14 q20init.usb=acm"'
#
# The script's paths are rewritten into /t (fake android_usb sysfs files, a
# regular file for /dev/kmsg), ttyGS0 is a pty, mount and mdev are dropped and
# "reboot -f" becomes a marker.  It checks the shell logic only: no kernel, no
# gadget, no device.  It prints what it observed; read the output (lines that
# end in "<-- FAILED" are failures of the sdwtest part).
#
# sdwtest (the write test for q20_sd=rw) is also run for real against a loop
# device over a sparse scratch file with the Q20 card layout, when the
# container has loop devices: add --privileged to the docker run above.
# Without it that part is skipped and says so.
import os, pty, subprocess, sys, time, select, re
T = '/t'
src = open('/tool/initramfs/test/init').read()
os.makedirs(T + '/bin'); os.makedirs(T + '/sysA/f_acm'); os.makedirs(T + '/tft'); os.makedirs(T + '/tz'); os.makedirs(T + '/tty')
os.makedirs(T + '/power')
open(T + '/power/state', 'w').write('freeze mem disk\n')
open(T + '/power/wake_lock', 'w').write('')
open(T + '/power/suspend_stats', 'w').write('success: 0\nfail: 0\nfailed_freeze: 0\nfailed_prepare: 0\nfailed_suspend: 0\nfailed_resume: 0\nlast_failed_dev:\nlast_failed_errno: 0\nlast_failed_step:\n')
open(T + '/sleep_time_override', 'w').write('0\n')
open(T + '/msm_pm_stats', 'w').write('[cpu 0] suspend:\n  count:       1\n  total_time: 15.000000000\n[cpu 0] failed-suspend:\n  count:       0\n  total_time: 0.000000000\n')
os.makedirs(T + '/gadget'); os.makedirs(T + '/block/mmcblk0/mmcblk0p1'); os.makedirs(T + '/block/mmcblk0/device'); os.makedirs(T + '/mmc_host/mmc0/mmc0:aaaa'); os.makedirs(T + '/dev'); os.makedirs(T + '/debug/mmc0/mmc0:aaaa')
m, s = pty.openpty()
os.symlink(os.ttyname(s), T + '/ttyGS0')
open(T + '/cmdline', 'w').write(sys.argv[1] + '\n')
open(T + '/sysA/state', 'w').write('CONFIGURED\n')
open(T + '/sysA/enable', 'w').write('0\n')
open(T + '/tft/stats', 'w').write('mode=pet kicks=3 errors=0\n')
open(T + '/tz/stats', 'w').write('state=petting period_s=240 pets=1 ok=1 failed=0 skipped=0 counter=0x000001a5\n')
open(T + '/kmsg', 'w').close()
# Shapes of show_inters() and show_registers() in ci13xxx_udc.c.
open(T + '/gadget/inters', 'w').write('status = 00000080\nenable = 01000147\n*test = 0\n? ui  = 12\n? uei = 0\n? pci = 2\n? uri = 2\n? sli = 0\n? none = 0\n? hndl = 16\n\n')
open(T + '/gadget/registers', 'w').write(''.join('reg[0x%04X] = 0x%08X\n' % (a, a * 3) for a in range(0x100, 0x1c0, 4)))
open(T + '/block/mmcblk0/size', 'w').write('62333952\n'); open(T + '/block/mmcblk0/ro', 'w').write('1\n')
open(T + '/block/mmcblk0/device/type', 'w').write('SD\n'); open(T + '/block/mmcblk0/device/name', 'w').write('SIMSD\n')
open(T + '/block/mmcblk0/mmcblk0p1/start', 'w').write('8192\n'); open(T + '/block/mmcblk0/mmcblk0p1/size', 'w').write('62325760\n')
CARD = b'\0' * 510 + b'\x55\xaa' + b'X' * (2047 * 512) + b'Y' * (2048 * 512) + b'Z' * 512
open(T + '/dev/mmcblk0', 'wb').write(CARD)
open(T + '/debug/mmc0/ios', 'w').write('clock:\t\t48000000 Hz\nvdd:\t\t18 (3.0 ~ 3.1 V)\nbus mode:\t2 (push-pull)\nchip select:\t0 (don\'t care)\npower mode:\t2 (on)\nbus width:\t2 (4 bits)\ntiming spec:\t2 (sd high-speed)\n')
open(T + '/debug/mmc0/mmc0:aaaa/state', 'w').write('0x00000003\n'); open(T + '/debug/mmc0/mmc0:aaaa/status', 'w').write('00000900\n')
for k, v in (('type', 'SD'), ('name', 'SIMSD'), ('csd', '400e00325b590000edc87f800a404000'), ('scr', '0235800300000000'), ('cid', 'MUST-NOT-BE-PRINTED'), ('serial', 'MUST-NOT-BE-PRINTED')):
    open(T + '/mmc_host/mmc0/mmc0:aaaa/' + k, 'w').write(v + '\n')
open(T + '/interrupts', 'w').write('           CPU0\n134:        412       GIC  msm-sdcc (cmd), msm-sdcc (pio)\n 18:          0       GIC  other\n')
open(T + '/partitions', 'w').write('major minor  #blocks  name\n\n 179        0   31166976 mmcblk0\n 179        1   31162880 mmcblk0p1\n')
open(T + '/dmesg', 'w').write('q20: sd: rails on as BB10 left them (L6 0xdd, L7 0xc6)\nusb: something else\n'
 'q20: sd: > CMD52 arg 0x80000c08 flags 0x195\nq20: sd: < CMD52 err -110 resp 0x00000000, retries 0\n'
 'q20: sd: > CMD0 arg 0x00000000 flags 0xc0\nq20: sd: < CMD0 err 0 resp 0x00000000, retries 0\n'
 'q20: sd: > CMD5 arg 0x00000000 flags 0x2e1\nq20: sd: < CMD5 err -110 resp 0x00000000, retries 0\n'
 'q20: sd: > CMD2 arg 0x00000000 flags 0x67\nq20: sd: < CMD2 err 0 (the CID, not shown), retries 0\n'
 'mmc0: CMD17: Data timeout. DAT0 => 1\n [<c004e348>] (warn_slowpath_fmt) from somewhere mmc\n'
 'q20: sd: ios clock 48000000 vdd 18 power 2 width 2 timing 2 signal 0: MCI_POWER 0x3 MCI_CLK 0x20b900 MCI_STATUS 0x0 MCI_TEST_INPUT 0x1e, NS 0xa4b\n'
 'Q20-INIT: sd: mmc0 must not be counted: Data timeout\n'
 'mmc0: new high speed SDHC card at address aaaa\n')
# The display driver's sysfs files and a frame buffer (a 720x720x4 file of zeros).
os.makedirs(T + '/fb'); os.makedirs(T + '/fbg')
open(T + '/fb/stats', 'w').write('step=fb rc=0 clk=1 dsi=1 mdp=1 fb=1 auto=1 path=ov frames=12 ok=12 fail=0\n')
open(T + '/fb/cmd', 'w').close()
open(T + '/fbg/virtual_size', 'w').write('720,720\n'); open(T + '/fbg/bits_per_pixel', 'w').write('32\n')
open(T + '/fbg/name', 'w').write('q20fb\n'); open(T + '/fbg/stride', 'w').write('2880\n')
open(T + '/dev/fb0', 'wb').write(b'\0' * (720 * 720 * 4))
open(T + '/dmesg', 'a').write('q20: fb: step frame: ok (0)\n')
os.mkdir(T + '/tty/ttyGS0')
subs = [
 ('BB=/bin/busybox', 'BB=/t/busybox'),
 ('$BB mount -t proc proc /proc\n', ''), ('$BB mount -t sysfs sysfs /sys\n', ''),
 ('--install -s /bin', '--install -s /t/bin'), ('export PATH=/bin', 'export PATH=/t/bin'),
 ('/dev/kmsg', '/t/kmsg'), ('/proc/cmdline', '/t/cmdline'),
 ('/sys/power/state', '/t/power/state'), ('/sys/power/wake_lock', '/t/power/wake_lock'),
 ('/sys/power/suspend_stats', '/t/power/suspend_stats'), ('/proc/msm_pm_stats', '/t/msm_pm_stats'),
 ('/sys/module/pm_8x60/parameters/sleep_time_override', '/t/sleep_time_override'),
 ('[ -e /proc/sys/kernel/hotplug ] && echo /bin/mdev > /proc/sys/kernel/hotplug\n', ''),
 ('mdev -s', 'true'), ('/sys/class/android_usb/android0', '/t/sysA'),
 ('/sys/devices/platform/msm_ssbi.0/q20-tft-wdt', '/t/tft'),
 ('/sys/devices/platform/q20-tz-wdt', '/t/tz'),
 ('G=$(ls -d /sys/devices/platform/msm_otg/msm_hsusb/gadget /sys/devices/platform/msm_hsusb/gadget 2>/dev/null | head -n1)', 'G=/t/gadget'),
 ('/sys/block', '/t/block'), ('/sys/class/mmc_host', '/t/mmc_host'),
 ('[ -b /dev/$d ]', '[ -f /t/dev/$d ]'), ('if=/dev/$d', 'if=/t/dev/$d'), ('echo "no /dev/$d"', 'echo "no /t/dev/$d"'),
 ('/bin/sdinfo', '/t/bin/sdinfo'), ('#!/bin/sh\n# sdinfo', '#!/t/busybox sh\n# sdinfo'),
 ('/bin/sdwtest', '/t/bin/sdwtest'), ('#!/bin/sh\n# sdwtest', '#!/t/busybox sh\n# sdwtest'),
 ('/proc/partitions', '/t/partitions'), ("dmesg | grep -E 'mmc|q20: sd|SDCC'", "cat /t/dmesg | grep -E 'mmc|q20: sd|SDCC'"),
 ('/sys/kernel/debug', '/t/debug'), ('/proc/interrupts', '/t/interrupts'), ('/sd.tmp', '/t/sd.tmp'),
 ('/sys/devices/platform/q20-fb', '/t/fb'), ('/sys/class/graphics/fb0', '/t/fbg'), ('FBDEV=/dev/fb0', 'FBDEV=/t/dev/fb0'),
 ('[ ! -c $FBDEV ]', '[ ! -f $FBDEV ]'), ('W=/tmp/fbw', 'W=/t/fbw'),
 ('/bin/fbinfo', '/t/bin/fbinfo'), ('/bin/fbcmd', '/t/bin/fbcmd'),
 ('#!/bin/sh\n# fbinfo', '#!/t/busybox sh\n# fbinfo'), ('#!/bin/sh\n# fbcmd', '#!/t/busybox sh\n# fbcmd'),
 ("dmesg | grep -E 'q20: fb|Q20-INIT: fb'", "cat /t/dmesg | grep -E 'q20: fb|Q20-INIT: fb'"),
 ("dmesg | grep -c 'q20: fb'", "cat /t/dmesg | grep -c 'q20: fb'"), ("dmesg | grep 'q20: fb'", "cat /t/dmesg | grep 'q20: fb'"),
 ('/sys/class/tty/ttyGS0', '/t/tty/ttyGS0'), ('/dev/ttyGS0', '/t/ttyGS0'),
]
for a, b in subs:
    assert a in src, a
    src = src.replace(a, b)
src = src.replace('exec 0</dev/null 1>/t/kmsg 2>&1', 'exec 0</dev/null 1>>/t/kmsg 2>&1').replace('> /t/kmsg', '>> /t/kmsg')
src = src.replace('reboot -f\n', 'echo REBOOT-F >> /t/kmsg; kill -9 0\n')
assert 'REBOOT-F' in src
open(T + '/init', 'w').write(src)
subprocess.check_call(['cp', '/bbx/bin/busybox', T + '/busybox'])
print('syntax check:', subprocess.call([T + '/busybox', 'sh', '-n', '/tool/initramfs/test/init']))
p = subprocess.Popen([T + '/busybox', 'sh', T + '/init'], preexec_fn=os.setsid)
def rd(t):
    out = b''
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([m], [], [], 0.2)
        if r:
            try: out += os.read(m, 4096)
            except OSError: break
    return out.decode('latin-1')
print('--- tty banner:', repr(rd(3)))
os.write(m, b'uname -m; echo $PATH; tty; devmem 2>&1 | head -1; ps | grep -c "sh -i"; sdinfo\n')
print('--- tty reply:', repr(rd(2)))
os.write(m, b'exit\n')
print('--- after exit:', repr(rd(4)))
os.write(m, b'echo second-shell-ok\n')
print('--- second:', repr(rd(2)))
os.write(m, b'fbinfo; fbcmd frame\n')
print('--- fb shell:', repr(rd(2)))
# No /dev/mmcblk0 in the container: sdwtest has to refuse (exit 2), with or without -n.
os.write(m, b'sdwtest -n; echo rc=$?; sdwtest; echo rc=$?\n')
print('--- sdwtest without a card:', repr(rd(3)))
p.wait()
print('--- init ended with', p.returncode)
print('--- kmsg:'); print(open(T + '/kmsg').read())
import hashlib
print('expected sd sha256:', hashlib.sha256(CARD[:512]).hexdigest())
print('expected 1 MiB sha256:', hashlib.sha256(CARD[2048 * 512:4096 * 512]).hexdigest())
print('fake card unchanged:', open(T + '/dev/mmcblk0', 'rb').read() == CARD)
print('cid or serial printed:', 'MUST-NOT-BE-PRINTED' in open(T + '/kmsg').read())
print('scratch file left:', os.path.exists(T + '/sd.tmp'))
for f in ('enable', 'idVendor', 'idProduct', 'bDeviceClass', 'functions', 'f_acm/acm_transports', 'iProduct'):
    p = T + '/sysA/' + f
    print('sysfs', f, '=', repr(open(p).read()) if os.path.exists(p) else 'absent')
# The band user space draws: rows 684-715, 16 blocks of 45 pixels, magenta and white (B G R x).
fbd = open(T + '/dev/fb0', 'rb').read()
band = (b'\xff\x00\xff\x00' * 45 + b'\xff\xff\xff\x00' * 45) * 8 * 32
print('fb size kept:', len(fbd) == 720 * 720 * 4)
print('fb band at rows 684-715:', fbd[684 * 2880:716 * 2880] == band)
print('fb rest untouched:', fbd[:684 * 2880].count(b'\0') == 684 * 2880 and fbd[716 * 2880:].count(b'\0') == 4 * 2880)
print('fb cmd file:', repr(open(T + '/fb/cmd').read()))

# ---- sdwtest against a loop device (needs --privileged) ---------------------
import struct
def sdw_sim():
    orig = open('/tool/initramfs/test/init').read()
    body = orig.split("cat > /bin/sdwtest <<'SDWTEST'\n")[1].split("\nSDWTEST\n")[0] + '\n'
    if not os.path.exists('/dev/loop-control'):
        print('sdwtest loop simulation: SKIPPED (no /dev/loop-control; run the container with --privileged)')
        return
    MIB = 2048
    S1, N1 = 4 * MIB, 256 * MIB
    S2, N2 = S1 + N1, 3072 * MIB
    S3, N3 = S2 + N2, 256 * MIB
    S4, N4 = S3 + N3, 1032 * MIB
    TOTAL = S4 + N4 + 4 * MIB          # 4 MiB after p4 that belong to nobody
    def mbr(parts):
        b = bytearray(512)
        for i, (t, st, n) in enumerate(parts):
            struct.pack_into('<B3sB3sII', b, 446 + 16 * i, 0, b'\xfe\xff\xff', t, b'\xfe\xff\xff', st, n)
        b[510] = 0x55; b[511] = 0xaa
        return bytes(b)
    GOOD = mbr([(0x0c, S1, N1), (0x83, S2, N2), (0x83, S3, N3), (0x83, S4, N4)])
    img = T + '/card.img'
    f = open(img, 'wb')
    f.truncate(TOTAL * 512)
    f.write(GOOD)
    M4 = N4 // MIB
    # Random megabytes where a stray write would show: around every boundary and where the test writes.
    for sec in (S1, S2 - MIB, S2, S3 - MIB, S3, S4 - MIB, S4, S4 + MIB, S4 + (M4 - 3) * MIB, S4 + (M4 - 2) * MIB,
                S4 + (M4 - 1) * MIB, S4 + N4, S4 + 5 * MIB):
        f.seek(sec * 512); f.write(os.urandom(1 << 20))
    f.close()
    def digest(path):
        h = hashlib.sha256()
        g = open(path, 'rb')
        while True:
            d = g.read(1 << 22)
            if not d: break
            h.update(d)
        return h.hexdigest()
    lo = subprocess.check_output(['losetup', '-f']).strip()
    n = int(re.search(r'(\d+)$', lo).group(1))
    if not os.path.exists(lo):
        subprocess.check_call(['mknod', lo, 'b', '7', str(n)])
    subprocess.check_call(['losetup', '-P', lo, img])
    name = 'loop%d' % n
    try:
        os.makedirs(T + '/ldev'); os.makedirs(T + '/sdwtmp')
        def nodes():
            subprocess.call('rm -f %s/ldev/*' % T, shell=True)
            for d in [name] + sorted(x for x in os.listdir('/sys/block/' + name) if x.startswith(name + 'p')):
                sysd = '/sys/block/' + name + ('' if d == name else '/' + d)
                ma, mi = open(sysd + '/dev').read().strip().split(':')
                subprocess.check_call(['mknod', '%s/ldev/%s' % (T, d), 'b', ma, mi])
        nodes()
        print('sdwtest loop simulation: %s, partitions %s' % (lo, sorted(os.listdir(T + '/ldev'))))
        scr = body
        for a, b in (('#!/bin/sh', '#!/t/busybox sh'), ('D=mmcblk0', 'D=' + name), ('DEV=/dev', 'DEV=/t/ldev'), ('TMP=/tmp', 'TMP=/t/sdwtmp'),
                     ('> /dev/kmsg', '>> /t/kmsg-sdw'), ('/proc/cmdline', '/t/cmdline-sdw'), ('mdev -s', 'true'),
                     ('dmesg |', 'true |'), ('if=/bin/busybox', 'if=/t/busybox')):
            assert a in scr, a
            scr = scr.replace(a, b)
        open(T + '/sdwtest-loop', 'w').write(scr)
        os.chmod(T + '/sdwtest-loop', 0o755)
        env = dict(os.environ, PATH=T + '/bin')
        # The same script with the dd of its write helper replaced (busybox sh runs applets
        # itself, so a dd earlier in PATH would not be used).
        assert scr.count('wr() { dd if=$1') == 1
        open(T + '/sdwtest-loop-baddd', 'w').write(scr.replace('wr() { dd if=$1', 'wr() { /t/badbin/dd if=$1'))
        def run(label, cmdline, args, want_rc, want_text, bad=False, same=True):
            open(T + '/cmdline-sdw', 'w').write(cmdline + '\n')
            before = digest(img)
            pr = subprocess.Popen([T + '/busybox', 'sh', T + '/sdwtest-loop' + ('-baddd' if bad else '')] + args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
            out = pr.communicate()[0].decode('latin-1')
            subprocess.call(['sync'])
            after = digest(img)
            ok = pr.returncode == want_rc and want_text in out and (before == after) == same
            print('--- sdwtest %s: rc=%d (want %d), image %s, %s' % (label, pr.returncode, want_rc,
                  'unchanged' if before == after else 'CHANGED', 'OK' if ok else 'UNEXPECTED'))
            print(''.join('    ' + l + '\n' for l in out.splitlines()), end='')
            return ok
        res = []
        RW = 'nosmp q20_sd=rw q20_tft=pet'
        res.append(run('-n on a read-only boot', 'nosmp q20_sd=on', ['-n'], 0, 'dry run'))
        res.append(run('without q20_sd=rw', 'nosmp q20_sd=on q20_sdx=rw', [], 2, 'no q20_sd=rw'))
        subprocess.check_call(['blockdev', '--setro', lo])
        res.append(run('on a read-only disk', RW, [], 2, 'is read-only'))
        subprocess.check_call(['blockdev', '--setrw', lo])
        res.append(run('default place', RW, [], 0, 'PASS'))
        res.append(run('rw-debug, first allowed megabyte', 'q20_sd=rw-debug', ['1'], 0, 'PASS'))
        res.append(run('last megabyte', RW, [str(M4 - 1)], 0, 'PASS'))
        res.append(run('offset 0', RW, ['0'], 2, 'outside'))
        res.append(run('offset past the end', RW, [str(M4)], 2, 'outside'))
        res.append(run('offset not a number', RW, ['12x'], 2, 'bad offset'))
        # A dd whose first write to the card puts zeros there instead of the pattern: the
        # test has to notice, put the saved megabyte back, and fail.
        os.makedirs(T + '/badbin')
        open(T + '/badbin/dd', 'w').write('#!/t/busybox sh\n'
            'case "$*" in *of=/t/ldev/*) if [ ! -e /t/badbin/done ]; then : > /t/badbin/done\n'
            '  for a in "$@"; do case "$a" in of=*) o=$a ;; seek=*) k=$a ;; esac; done\n'
            '  exec /t/busybox dd if=/dev/zero $o bs=4096 $k count=256 conv=notrunc,fsync; fi ;; esac\n'
            'exec /t/busybox dd "$@"\n')
        os.chmod(T + '/badbin/dd', 0o755)
        res.append(run('a write that stores something else', RW, [], 1, 'not the pattern; the saved megabyte is back', bad=True))
        # A dd that never writes to the card at all (every write is dropped): pattern not there, and
        # the "restore" is trivially right because nothing changed.
        open(T + '/badbin/dd', 'w').write('#!/t/busybox sh\ncase "$*" in *of=/t/ldev/*) exit 0 ;; esac\nexec /t/busybox dd "$@"\n')
        res.append(run('writes that never reach the card', RW, [], 1, 'fewer than 2048 sectors reached the card', bad=True))
        # The card as it is in the phone today: one FAT partition.  And a table with another p2.
        for label, table, text in (('single partition card', mbr([(0x0c, 8192, TOTAL - 8192)]), 'not the Q20 card layout'),
                                   ('p2 of another size', mbr([(0x0c, S1, N1), (0x83, S2, N2 - MIB), (0x83, S3, N3), (0x83, S4, N4)]), 'p2 is not 3072 MiB'),
                                   ('p4 moved in the table only', None, None)):
            if table is None:
                # The table says p4 starts 1 MiB later; the kernel still has the old p4.
                g = open(lo, 'r+b'); g.write(mbr([(0x0c, S1, N1), (0x83, S2, N2), (0x83, S3, N3), (0x83, S4 + MIB, N4 - MIB)])); g.close()
                subprocess.call(['sync'])
                res.append(run(label, RW, [], 2, "is not the table's p4"))
                continue
            g = open(lo, 'r+b'); g.write(table); g.close()
            subprocess.call(['sync'])
            subprocess.call(['blockdev', '--rereadpt', lo]); time.sleep(0.5)
            nodes()
            res.append(run(label, RW, [], 2, text))
            g = open(lo, 'r+b'); g.write(GOOD); g.close()
            subprocess.call(['sync'])
            subprocess.call(['blockdev', '--rereadpt', lo]); time.sleep(0.5)
            nodes()
        print('sdwtest scratch files left:', sorted(os.listdir(T + '/sdwtmp')))
        print('--- sdwtest kmsg lines:'); print(open(T + '/kmsg-sdw').read())
        print('sdwtest loop simulation: %d of %d as expected%s' % (sum(res), len(res), '' if all(res) else '  <-- FAILED'))
    finally:
        subprocess.call(['losetup', '-d', lo])
        os.remove(img)
print('suspend: /sys/power/state=%r sleep_time_override=%r wake_lock=%r'
      % (open(T + '/power/state').read(), open(T + '/sleep_time_override').read(),
         open(T + '/power/wake_lock').read()))
sdw_sim()
