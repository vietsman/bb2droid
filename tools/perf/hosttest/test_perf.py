#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Host test of tools/perf: the parsers with synthetic input, and the phone-side scripts run by
the host's shell against a fake /proc and /sys with stand-in commands. Contacts no phone.

    python3 -I tools/perf/hosttest/test_perf.py [-v]

Environment: PERF_TEST_SHELLS (default "sh ksh dash mksh", those found; mksh is the phone's shell) = shells that run the phone scripts.
Everything it writes goes to tools/perf/out/work/hosttest/.
"""

import os
import shutil
import subprocess
import sys
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PERF = os.path.dirname(HERE)
sys.path.insert(0, PERF)
import perf  # noqa: E402

WORK = os.path.join(PERF, 'out', 'work', 'hosttest')


def recs(text):
    return [r for r in (perf.parse_line(line) for line in text.splitlines()) if r]


class LineTest(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(perf.parse_line('PERF launch app=home total_ms=12 x=a=b'),
                         ('launch', {'app': 'home', 'total_ms': '12', 'x': 'a=b'}))
        self.assertIsNone(perf.parse_line('q20:/ # PERF launch'))
        self.assertIsNone(perf.parse_line('PERF'))

    def test_delay(self):
        self.assertEqual(perf.delay_ms('2s345ms'), 2345)
        self.assertEqual(perf.delay_ms('987ms'), 987)
        self.assertEqual(perf.delay_ms('3s'), 3000)
        self.assertIsNone(perf.delay_ms('x'))

    def test_temp(self):
        self.assertEqual(perf.temp_c(45), 45)
        self.assertEqual(perf.temp_c(312), 31.2)
        self.assertEqual(perf.temp_c(41000), 41)


BOOT = """
PERF env key=kind value=boot
PERF boottime name=init value=1500000000
PERF boottime name=init.first_stage value=900
PERF boottime name=init.selinux value=400
PERF boottime name=init.mount_all.late value=2300
PERF boottime name=zygote value=14200000000
PERF boottime name=surfaceflinger value=13000000000
PERF boottime name=q20-keys value=61000000000
PERF dmesg first_t=0.000000
PERF mark t=0.000000 ev=kernel_start
PERF mark t=1.200000 ev=kernel_done
PERF mark t=1.500000 ev=init_first_stage
PERF mark t=3.100000 ev=init_second_stage
PERF mark t=9.000000 ev=late_fs
PERF execwait t=9.5 s=1.250000 cmd=/system/bin/sh_/vendor/bin/q20-boot.sh_data-check
PERF slowcmd t=9.4 ms=2300 action=late-fs cmd=mount_all_/vendor/etc/fstab.classic_--late
PERF event t=17.100 tag=boot_progress_start value=17050
PERF event t=17.300 tag=boot_progress_preload_start value=17290
PERF event t=27.300 tag=boot_progress_preload_end value=27310
PERF event t=29.000 tag=boot_progress_system_run value=28990
PERF event t=33.000 tag=boot_progress_pms_start value=33000
PERF event t=40.000 tag=boot_progress_pms_ready value=40000
PERF event t=48.000 tag=boot_progress_ams_ready value=48000
PERF event t=55.500 tag=boot_progress_enable_screen value=55500
PERF event t=56.000 tag=sf_stop_bootanim value=56000
PERF timing t=20.1 tag=Zygote32Timing ms=9800 name=ZygotePreload
PERF timing t=44.0 tag=SystemServerTiming ms=4100 name=UpdatePackagesIfNeeded
PERF displayed t=57.2 component=com.android.launcher3/.uioverrides.QuickstepLauncher delay=+2s100ms
PERF home component=com.android.launcher3/.uioverrides.QuickstepLauncher
"""


class BootTest(unittest.TestCase):
    def test_metrics(self):
        rows, m = perf.boot_file(recs(BOOT))
        self.assertAlmostEqual(m['boot.init_start_s'], 1.5)
        self.assertEqual(m['boot.kernel_done_s'], 1.2)
        self.assertEqual(m['boot.first_stage_ms'], 900)
        self.assertEqual(m['boot.mount_all_late_ms'], 2300)
        self.assertAlmostEqual(m['boot.zygote_start_s'], 14.2)
        self.assertAlmostEqual(m['boot.preload_s'], 10.02)
        self.assertAlmostEqual(m['boot.enable_screen_s'], 55.5)
        self.assertEqual(m['boot.bootanim_done_s'], 56.0)
        # no "processing action (sys.boot_completed=1" line: the q20-keys service start stands in
        self.assertAlmostEqual(m['boot.completed_s'], 61.0)
        self.assertEqual(m['boot.launcher_shown_s'], 57.2)
        self.assertEqual(m['boot.timing.ZygotePreload_ms'], 9800)
        self.assertEqual(m['boot.data_check_s'], 1.25)
        self.assertIn(('displayed', 'com.android.launcher3/.uioverrides.QuickstepLauncher', 57.2, 2100), rows)

    def test_boot_completed_mark_wins(self):
        _, m = perf.boot_file(recs(BOOT + 'PERF mark t=59.000 ev=boot_completed\n'))
        self.assertEqual(m['boot.completed_s'], 59.0)


class LaunchTest(unittest.TestCase):
    def test_metrics(self):
        text = ''.join('PERF launch app=com.android.settings mode=cold run=%d state=COLD total_ms=%d wait_ms=1 '
                       'status=ok\n' % (i, t) for i, t in enumerate((2500, 2600, 2400), 1))
        text += 'PERF launch app=com.android.settings mode=warm run=1 state=HOT total_ms=400 wait_ms=1 status=ok\n'
        text += 'PERF launch app=com.android.settings mode=warm run=2 state=COLD total_ms=2000 wait_ms=1 status=ok\n'
        text += 'PERF launch app=other status=missing\n'
        m, n = perf.launch_metrics(perf.launch_rows(recs(text)))
        self.assertEqual(m['launch.com.android.settings.cold_median_ms'], 2500)
        self.assertEqual(n['launch.com.android.settings.cold_median_ms'], 3)
        self.assertEqual(m['launch.com.android.settings.cold_not_cold'], 0)
        self.assertEqual(m['launch.com.android.settings.warm_median_ms'], 1200)
        self.assertEqual(m['launch.com.android.settings.warm_cold'], 1)
        self.assertNotIn('launch.other.cold_median_ms', m)


MEM = """
PERF env key=kind value=memory
PERF memory start=100.00 mode=switch
PERF meminfo phase=start key=MemTotal kb=1834000
PERF meminfo phase=start key=MemFree kb=400000
PERF meminfo phase=end key=MemTotal kb=1834000
PERF meminfo phase=end key=MemFree kb=50000
PERF meminfo phase=end key=Cached kb=900000
PERF meminfo phase=end key=AnonPages kb=700000
PERF meminfo phase=end key=SwapTotal kb=524284
PERF meminfo phase=end key=SwapFree kb=400000
PERF zram phase=end key=orig_data_size value=314572800
PERF zram phase=end key=compr_data_size value=104857600
PERF vmstat phase=start key=pswpout value=100
PERF vmstat phase=end key=pswpout value=5100
PERF vmstat phase=start key=pgscan_kswapd_normal value=10
PERF vmstat phase=end key=pgscan_kswapd_normal value=110
PERF vmstat phase=start key=pgscan_kswapd_high value=0
PERF vmstat phase=end key=pgscan_kswapd_high value=50
PERF proccount phase=end category=cached n=14
PERF switch round=1 t=101 app=com.android.settings state=COLD total_ms=2000 status=ok
PERF switch round=1 t=105 app=org.lineageos.jelly state=COLD total_ms=3000 status=ok
PERF switch round=2 t=110 app=com.android.settings state=HOT total_ms=300 status=ok
PERF switch round=2 t=115 app=org.lineageos.jelly state=COLD total_ms=2800 status=ok
PERF kill t=112.5 src=kernel name=other adj=900 kb=80000
PERF kill t=113.0 src=am name=org.lineageos.jelly adj=900 reason=empty
"""


class MemoryTest(unittest.TestCase):
    def test_metrics(self):
        rows, kills, m = perf.mem_file(recs(MEM))
        self.assertEqual(m['mem.free_end_kb'], 50000)
        self.assertEqual(m['mem.swap_used_end_kb'], 124284)
        self.assertEqual(m['zram.orig_end_kb'], 307200)
        self.assertEqual(m['zram.ratio_end'], 3.0)
        self.assertEqual(m['vm.pswpout_delta'], 5000)
        self.assertEqual(m['vm.pgscan_kswapd_delta'], 150)
        self.assertEqual(m['kills.kernel'], 1)
        self.assertEqual(m['kills.am'], 1)
        self.assertEqual(m['kills.lmkd'], 0)
        self.assertEqual(m['switch.reloads'], 1)
        self.assertEqual(m['switch.round1_median_ms'], 2500)
        self.assertEqual(m['mem.cached_processes_end'], 14)
        self.assertEqual(len(kills), 2)


CPU = """
PERF env key=kind value=cpu
PERF cpustat phase=start t=10.00 cpu=cpu user=100 nice=0 system=100 idle=1000 iowait=0 irq=0 softirq=0
PERF cpustat phase=start t=10.00 cpu=cpu0 user=50 nice=0 system=50 idle=500 iowait=0 irq=0 softirq=0
PERF freq phase=start cpu=1 khz=384000 ticks=100
PERF freq phase=start cpu=1 khz=1512000 ticks=100
PERF cpuidle phase=start cpu=0 state=C0 usage=1 time_us=1000
PERF thermal phase=end zone=tsens_tz_sensor0 temp=44
PERF thermal phase=end zone=tsens_tz_sensor1 temp=47
PERF thermal phase=end zone=q20_battery temp=312
PERF cpustat phase=end t=70.00 cpu=cpu user=150 nice=0 system=150 idle=1900 iowait=0 irq=0 softirq=0
PERF cpustat phase=end t=70.00 cpu=cpu0 user=100 nice=0 system=50 idle=850 iowait=0 irq=0 softirq=0
PERF freq phase=end cpu=1 khz=384000 ticks=400
PERF freq phase=end cpu=1 khz=1512000 ticks=200
PERF cpuidle phase=end cpu=0 state=C0 usage=9 time_us=30001000
PERF load phase=end t=70.00 avg1=1.50 avg5=1.2 avg15=1.0 running=2/400
PERF proc name=system_server ticks=30
PERF proc name=surfaceflinger ticks=10
PERF q20clk core=krait0 reg_khz=1512000 measured=ok hz=1491500000
"""


class CpuTest(unittest.TestCase):
    def test_metrics(self):
        cpu_rows, freq_rows, idle_rows, proc_rows, m = perf.cpu_file(recs(CPU))
        self.assertEqual(m['cpu.all_busy_pct'], 10.0)
        self.assertEqual(m['cpu.cpu0_busy_pct'], 12.5)
        self.assertEqual(m['cpu.window_s'], 60.0)
        self.assertIn(('1', 384000, 75.0), freq_rows)
        self.assertEqual(m['cpu.cpu1_mean_mhz'], 666)
        self.assertIn(('0', 'C0', 30000000, 50.0), idle_rows)
        self.assertEqual(m['cpu.soc_temp_max_end_c'], 47)
        self.assertEqual(m['cpu.battery_temp_end_c'], 31.2)
        self.assertEqual(m['cpu.krait0_measured_mhz'], 1491.5)
        self.assertEqual(proc_rows[0], ('system_server', 30, 75.0))


def batt(t, cap, ua, uah, usb='0'):
    return ('PERF batt t=%s cap=%d uv=4000000 ua=%d ua_avg=%d uah=%d full_uah=2400000 status=Discharging '
            'temp=300 usb=%s\n' % (t, cap, ua, ua, uah, usb))


class BatteryTest(unittest.TestCase):
    def test_drain(self):
        text = 'PERF batt_state state=waiting t=0\nPERF batt_state state=running t=10\n'
        text += batt('10.00', 80, -300000, 2000000) + batt('310.00', 80, -300000, 1975000)
        text += batt('610.00', 79, -300000, 1950000) + 'PERF batt_state state=done t=611\n'
        _, m = perf.battery_file(recs(text))
        self.assertEqual(m['battery.duration_s'], 600)
        self.assertEqual(m['battery.charge_used_mah'], 50.0)
        self.assertEqual(m['battery.drain_from_charge_ma'], 300.0)
        self.assertEqual(m['battery.drain_avg_ma'], 300.0)
        self.assertEqual(m['battery.projected_hours'], 8.0)
        self.assertEqual(m['battery.pct_per_hour'], 6.0)
        self.assertEqual(m['battery.usb_online_samples'], 0)

    def test_single_sample_gives_no_drain(self):
        rows, m = perf.battery_file(recs(batt('5.0', 80, 500000, 2000000, '1')))
        self.assertEqual(len(rows), 1)
        self.assertEqual(m, {})


class UiTest(unittest.TestCase):
    def test_metrics(self):
        text = ('PERF fliphist g0=1 g1=300 g2=253 g3=40 g4=20 g5=10 g6=5 g7=3 g8=7\n'
                'PERF flipsum moving=632 late=78 max_us=212000 idle_gaps=7\n'
                'PERF gfx key=Total_frames_rendered value=0\nPERF gfx key=90th_percentile value=24ms\n')
        rows, m = perf.ui_file(recs(text))
        self.assertEqual(m['ui.late_pct'], 12.3)
        self.assertEqual(m['ui.max_gap_ms'], 212.0)
        self.assertEqual(m['ui.gfx_p90_ms'], 24)
        self.assertIn(('flip_gap_ms', '18-21', '40'), rows)


WK_SNAPS = 'PERF snap phase=start t0=100.00 t1=100.20\nPERF snap phase=end t0=105.00 t1=105.20\n'


class WakeupsTest(unittest.TestCase):
    def test_irq_columns(self):
        """CPU 1 goes offline in the window: it drops out of the device lines (and their delta) but
        keeps its IPI column; a 32-bit counter that wrapped is corrected; Err is only a note."""
        text = WK_SNAPS + (
            'PERF irqcpus phase=start cpus=0,1\nPERF irqcpus phase=end cpus=0\n'
            'PERF irq phase=start id=18 counts=100,200 chip=GIC name=gp_timer\n'
            'PERF irq phase=end id=18 counts=150 chip=GIC name=gp_timer\n'
            'PERF irq phase=start id=IPI2 counts=4294967000,10 name=Rescheduling_interrupts\n'
            'PERF irq phase=end id=IPI2 counts=704,20 name=Rescheduling_interrupts\n'
            'PERF irq phase=start id=Err counts=0 name=\nPERF irq phase=end id=Err counts=3 name=\n'
            'PERF irq phase=end id=400 counts=7 chip=msmgpio name=registered_in_the_window\n')
        a = perf.wakeups_analyse(recs(text))
        self.assertEqual((a['window'], a['thread_window']), (5, 5))
        rows = {r['id']: r for r in a['irqs']}
        self.assertEqual(rows['18']['per_cpu'], {0: 50})
        self.assertEqual(rows['IPI2']['per_cpu'], {0: 1000, 1: 10})
        self.assertEqual(rows['IPI2']['ipi'], 'resched')
        self.assertEqual(rows['400']['per_cpu'], {0: 7})
        self.assertEqual([r['id'] for r in a['irqs']], ['IPI2', '18', '400'])
        self.assertIn('interrupt errors (Err) 3', a['notes'])
        self.assertEqual(a['cpu'][0]['resched_ipi_per_s'], 200)
        self.assertEqual(a['cpu'][0]['irq_per_s'], 211.4)
        self.assertEqual(a['cpu'][1]['irq_per_s'], 2)

    def test_counters(self):
        text = WK_SNAPS + (
            'PERF schedver phase=start version=16\n'
            'PERF sched phase=start cpu=0 values=0,0,100,40,90,30,1000000000,500000000,80\n'
            'PERF sched phase=end cpu=0 values=0,0,600,240,590,130,1500000000,1000000000,380\n'
            'PERF timer phase=start cpu=0 nr_events=10 idle_calls=20 idle_sleeps=5 idle_sleeptime=0 nr_hangs=0\n'
            'PERF timer phase=end cpu=0 nr_events=510 idle_calls=1020 idle_sleeps=305 idle_sleeptime=4000000000 '
            'nr_hangs=1\n'
            'PERF procstat phase=start ctxt=1000 processes=50 softirq=100,0,40,0,0,0,0,0,20,0,40\n'
            'PERF procstat phase=end ctxt=6000 processes=55 softirq=600,0,240,0,0,0,0,0,120,0,240\n'
            'PERF hrtimer phase=end cpu=0 callback=hrtimer_wakeup n=2\n'
            'PERF hrtimer phase=end cpu=1 callback=hrtimer_wakeup n=3\n'
            'PERF hrtimer phase=end cpu=1 callback=tick_sched_timer n=1\n'
            'PERF note text=missing file=/proc/timer_list\n'
            'PERF trace status=skipped reason=off\n')
        a = perf.wakeups_analyse(recs(text))
        c = a['cpu'][0]
        self.assertEqual((c['ttwu_per_s'], c['ttwu_local_per_s'], c['cross_per_s']), (100, 20, 80))
        self.assertEqual((c['switches_per_s'], c['goidle_per_s'], c['run_pct'], c['wait_ms_per_s']), (100, 40, 10, 100))
        self.assertEqual((c['hrtimer_irq_per_s'], c['idle_entries_per_s'], c['tick_stops_per_s'], c['idle_pct'],
                          c['timer_hangs']), (100, 200, 60, 80, 1))
        self.assertEqual((a['system']['ctxt_per_s'], a['system']['forks_per_s']), (1000, 1))
        self.assertEqual((a['softirq']['TIMER'], a['softirq']['SCHED'], a['softirq']['RCU']), (40, 20, 40))
        self.assertEqual([(e['callback'], e['n'], e['per_cpu']) for e in a['hrtimers']],
                         [('hrtimer_wakeup', 5, {'0': 2, '1': 3}), ('tick_sched_timer', 1, {'1': 1})])
        self.assertIn('schedstat version 16: its CPU lines were read as version 15', a['notes'])
        self.assertIn('missing /proc/timer_list', a['notes'])
        report = '\n'.join(perf.wakeups_report(a))
        self.assertIn('trace: skipped (off)', report)
        self.assertIn('missing /proc/timer_list', report)

    def test_threads_and_trace(self):
        text = WK_SNAPS + (
            'PERF self pid=77\n'
            'PERF thread pid=10 tid=11 proc=a name=x vol=50 nvol=0 run0=1000000000 run1=1050000000 new=0\n'
            'PERF thread pid=20 tid=20 proc=b name=y vol=10 nvol=90 run0= run1=20000000 new=1\n'
            'PERF thread pid=77 tid=77 proc=sh name=sh vol=2 nvol=0 run0=5 run1=6 new=0\n'
            'PERF threads before=3 after=3 new=1 gone=1 switching=3\n'
            'PERF trace status=ok where=debugfs seconds=2 irq_event=0 overrun=0 pairs=3 rest=4\n'
            'PERF wake n=6 cpu=001 waker_tid=0 waker=idle waker_proc=idle target_cpu=001 wakee_tid=11 wakee=x '
            'wakee_proc=a\n'
            'PERF wake n=10 cpu=000 waker_tid=11 waker=x waker_proc=a target_cpu=001 wakee_tid=20 wakee=y '
            'wakee_proc=b\n'
            'PERF wake n=6 cpu=000 waker_tid=11 waker=x waker_proc=a target_cpu=000 wakee_tid=20 wakee=y '
            'wakee_proc=b\n')
        a = perf.wakeups_analyse(recs(text))
        self.assertEqual([(t['name'], t['per_s'], t['cpu_pct'], t['new'], t['self']) for t in a['threads']],
                         [('y', 20, 0.4, True, False), ('x', 10, 1, False, False), ('sh', 0.4, 0, False, True)])
        self.assertEqual([(w['name'], w['n'], w['per_s'], w['cross_pct']) for w in a['wakers']],
                         [('x', 16, 8, 62.5), ('idle', 6, 3, 0)])
        self.assertEqual([(w['name'], w['n']) for w in a['wakees']], [('y', 16), ('x', 6)])
        self.assertEqual(a['trace_wakeups'], 26)
        _, m = perf.wakeups_file(recs(text))
        self.assertEqual(m['wakeups.trace_wakeups_per_s'], 13)
        self.assertEqual(m['wakeups.trace_cross_cpu_pct'], 45.5)
        self.assertEqual(m['wakeups.thread_switches_per_s'], 30.4)
        report = '\n'.join(perf.wakeups_report(a))
        self.assertIn('y (new)', report)
        self.assertIn('sh (this measurement)', report)
        self.assertLess(report.index('wakers'), report.index('wakees'))


CHOOSER_LOG = """\
2026-12-07 01:20:05 ==== boot-chooser boot begin pid=1234 boot=Dec_07_01:17:02_2026
2026-12-07 01:20:05 config: default=android auto=1 boot_dialog=1 countdown=10 skip_key=bid_minus armed=1
2026-12-07 01:20:05 settle 25 s (meanwhile 'sh .../boot-chooser.sh disable' turns it off)
2026-12-07 01:20:30 fails=0 quick=0 prev=none
2026-12-07 01:20:31 lock state: notLocked
2026-12-07 01:20:33 preflight: ok=1
2026-12-07 01:20:33 chooser: auto=1 default=android countdown=10 shape=full
2026-12-07 01:20:43 choice: android (how=countdown save=0)
2026-12-07 01:20:43 Android path begin: fails 0 -> 1, armed=1
2026-12-07 01:20:43 step info begin try=1: handoff-loader -l /x info
    LOADER some tool output 2026-12-07 01:20:44 is not a log line
2026-12-07 01:20:45 step info end rc=0 LOADER RESULT rc=0
2026-12-07 01:20:45 step mmucycle1 begin try=1: handoff-loader mmucycle --stage 1
2026-12-07 01:20:48 step mmucycle1 end rc=0 ok
2026-12-07 01:20:48 step dry-mmucycle.2 begin try=1: handoff-loader --dry mmucycle --stage 2
2026-12-07 01:20:51 step dry-mmucycle.2 end rc=0 ok
2026-12-07 01:20:51 reserve bb2droid_trace rc=0 pa=0xbfefb000 (expected 0xbfefb000)
2026-12-07 01:20:52 reserve bb2droid_park rc=0 pa=0xbff7b000 (expected 0xbff7b000)
2026-12-07 01:20:52 step check begin try=1: handoff-loader --check handoff
2026-12-07 01:20:57 step check end rc=0 ok
2026-12-07 01:20:58 bide status left_s=231 token=UNVERIFIED pets_waited=0
2026-12-07 01:20:58 waiting 231 s + 2 s for the next stock watchdog pet
2026-12-07 01:21:30 progress window hidden (button)
2026-12-07 01:24:51 bide status left_s=479 token=MATCH pets_waited=1
2026-12-07 01:24:52 export rc=0 left_s=478 TZWDT RESULT rc=0 EXPORTED token=MATCH
2026-12-07 01:24:52 step dry begin try=1: handoff-loader --dry handoff
2026-12-07 01:24:58 step dry end rc=0 ok
2026-12-07 01:24:59 wake 1: brightness=100 panel reset line=0x00000003
2026-12-07 01:25:00 watchdog -d 4 rc=0, SSBI 0x2b1=0x46 (expected 0x46)
2026-12-07 01:25:03 LAUNCH handoff-loader handoff --blob /x --pmem-base bfefb000
2026-12-07 02:00:00 serve: Start Android confirmed in the app -> starting detached go app
2026-12-07 02:00:01 ==== boot-chooser go(app) pid=99 boot=Dec_07_01:50:00_2026
2026-12-07 02:00:01 Android path begin: fails 0 -> 1, armed=0
2026-12-07 02:00:02 self-tests: this handoff-loader (1:2) has passed mmucycle1 and mmucycle5 before, skipping (selftest=once)
2026-12-07 02:00:04 bide status left_s=470 token=MATCH pets_waited=0
2026-12-07 02:00:04 export rc=0 left_s=470 TZWDT RESULT rc=0 EXPORTED token=MATCH
2026-12-07 02:00:05 step dry begin try=1: x
2026-12-07 02:00:10 step dry end rc=0 ok
2026-12-07 02:00:11 wake 1: brightness=100 panel reset line=0x00000003
2026-12-07 02:00:15 armed=0: rehearsal finished. handoff-loader handoff would have been called here
2026-12-07 03:00:00 ==== boot-chooser go(ssh) pid=7 boot=Dec_07_01:50:00_2026
2026-12-07 03:00:01 Android path begin: fails 0 -> 1, armed=1
2026-12-07 03:00:02 bide status left_s=100 token=MATCH pets_waited=0
2026-12-07 03:00:02 waiting 100 s + 2 s for the next stock watchdog pet
2026-12-07 03:00:20 ANDROID-ABORT: cancelled (key)
"""


class ChooserTest(unittest.TestCase):
    def test_flows(self):
        flows = perf.chooser_parse(CHOOSER_LOG.splitlines(True))
        self.assertEqual([f.outcome for f in flows], ['launch', 'rehearsal', 'abort-cancelled'])
        rows, m = perf.chooser_report(flows)
        self.assertEqual(m['chooser.flows'], (3, 1))
        self.assertEqual(m['chooser.flows_reaching_launch'], (2, 1))
        self.assertEqual(m['chooser.rehearsals'], (1, 1))
        steps = {(r[0], r[2]): r[4] for r in rows if r[2] != 'outcome'}
        self.assertEqual(steps[(1, 'settle')], 25)
        self.assertEqual(steps[(1, 'chooser')], 10)
        self.assertEqual(steps[(1, 'watchdog-pet-wait')], 233)
        self.assertEqual(steps[(1, 'loader-check')], 5)
        self.assertEqual(steps[(1, 'prelaunch')], 4)
        self.assertEqual(steps[(3, 'watchdog-pet-wait')], 18)
        # medians over the launch and the rehearsal
        self.assertEqual(m['chooser.watchdog_pet_wait_s'], (116.5, 2))
        self.assertEqual(m['chooser.flow_to_launch_s'], (156.0, 2))
        self.assertEqual(m['chooser.request_to_launch_s'], (15.0, 1))
        self.assertEqual(m['chooser.self_tests_s'], (3.0, 2))
        self.assertEqual(m['chooser.bb10_boot_to_launch_s'], (548.0, 2))

    def test_export_at_the_pet(self):
        # The chooser exports at the pet itself: the wait ends with the first export, not a status.
        log = (
            '2026-12-08 10:00:00 ==== boot-chooser go(ssh) pid=7 boot=Dec_08_09:50:00_2026\n'
            '2026-12-08 10:00:01 Android path begin: fails 0 -> 1, armed=0\n'
            '2026-12-08 10:00:02 bide status left_s=30 token=MATCH pets_waited=0\n'
            '2026-12-08 10:00:03 export rc=0 left_s=29 TZWDT RESULT rc=0 EXPORTED token=UNVERIFIED\n'
            '2026-12-08 10:00:03 waiting 29 s for the next stock watchdog pet, then exporting at once\n'
            '2026-12-08 10:00:32 export rc=0 left_s=478 TZWDT RESULT rc=0 EXPORTED token=MATCH\n'
            '2026-12-08 10:00:38 wake 1: brightness=100 panel reset line=0x00000003\n'
            '2026-12-08 10:00:42 armed=0: rehearsal finished. handoff-loader handoff would have been called here\n')
        flows = perf.chooser_parse(log.splitlines(True))
        self.assertEqual([f.outcome for f in flows], ['rehearsal'])
        rows, m = perf.chooser_report(flows)
        steps = [(r[2], r[4]) for r in rows if r[2] != 'outcome']
        self.assertIn(('watchdog-pet-wait', 29), steps)
        self.assertEqual([s for s in steps if s[0] == 'export'], [('export', 0), ('export', 0)])
        self.assertEqual(m['chooser.watchdog_pet_wait_s'], (29.0, 1))

    def test_boot_time(self):
        self.assertEqual(str(perf.qnx_boot_time('Mon_Dec__7_01:17:02_2026')), '2026-12-07 01:17:02')
        self.assertIsNone(perf.qnx_boot_time(''))

    def test_no_raw_text_in_output(self):
        os.makedirs(WORK, exist_ok=True)
        log = os.path.join(WORK, 'boot.log')
        with open(log, 'w') as handle:
            handle.write(CHOOSER_LOG)
        out = os.path.join(WORK, 'chooser')
        shutil.rmtree(out, ignore_errors=True)
        with open(os.devnull, 'w') as null:
            old, sys.stdout = sys.stdout, null
            try:
                perf.chooser(log, out)
            finally:
                sys.stdout = old
        text = open(os.path.join(out, 'chooser-steps.csv')).read() + open(os.path.join(out, 'chooser-metrics.csv')).read()
        for raw in ('bfefb000', 'handoff-loader', 'Dec_07', 'pid='):
            self.assertNotIn(raw, text)


class CompareTest(unittest.TestCase):
    def test_compare(self):
        a, b = os.path.join(WORK, 'cmp-a'), os.path.join(WORK, 'cmp-b')
        for folder, value, sched in ((a, 2500, 'noop'), (b, 2000, 'deadline')):
            shutil.rmtree(folder, ignore_errors=True)
            os.makedirs(folder)
            with open(os.path.join(folder, 'launch-1.txt'), 'w') as handle:
                handle.write('PERF env key=kind value=launch\nPERF env key=io.scheduler value=%s\n' % sched)
                handle.write('PERF launch app=home mode=cold run=1 state=COLD total_ms=%d wait_ms=1 status=ok\n' % value)
            perf.summarize(folder, quiet=True)
        with open(os.devnull, 'w') as null:
            old, sys.stdout = sys.stdout, null
            try:
                rows, differ = perf.compare(a, b)
            finally:
                sys.stdout = old
        row = [r for r in rows if r[0] == 'launch.home.cold_median_ms'][0]
        self.assertEqual(row[5], -500)
        self.assertAlmostEqual(row[6], -20.0)
        self.assertIn(('io.scheduler', 'noop', 'deadline'), differ)


# ------------------------------------------------------------------------------------------------
# The phone-side scripts against a fake phone

SECRET = ('builder@buildhost', 'planted-mac-0211', 'HomeNetworkName', 'com.example.privateapp')

STUBS = {
    'getprop': r'''
if [ $# -eq 0 ]; then
	printf '%s\n' '[ro.boottime.init]: [1500000000]' '[ro.boottime.init.first_stage]: [900]' \
		'[ro.boottime.zygote]: [14200000000]' '[ro.boottime.q20-keys]: [61000000000]' \
		'[ro.serialno]: [Q-2-0-X]' '[wifi.ssid]: [HomeNetworkName]'
	exit 0
fi
case $1 in
ro.build.version.release) echo 12 ;;
vendor.q20.gfx) echo adreno ;;
dalvik.vm.dex2oat-threads) echo 1 ;;
sys.boot_completed) echo 1 ;;
esac
''',
    'dmesg': r'''
cat <<'EOF'
[    0.000000] Linux version 3.4.113 (builder@buildhost) (gcc version 4.9) #1 SMP PREEMPT
[    0.500000] bcmdhd: MAC address planted-mac-0211
[    1.200000] Freeing init memory: 284K
[    1.500000] init: init first stage started!
[    3.100000] init: init second stage started!
[    9.000000] init: processing action (late-fs && property:vendor.q20.data=sd) from (/vendor/etc/init/hw/init.classic.rc:238)
[    9.400000] init: Command 'mount_all /vendor/etc/fstab.classic --late' action=late-fs && property:vendor.q20.data=sd (/vendor/etc/init/hw/init.classic.rc:239) took 2300ms and succeeded
[    9.500000] init: Service 'exec 4 (/system/bin/sh /vendor/bin/q20-boot.sh data-check)' (pid 300) exited with status 0 waiting took 1.250000 seconds
[   59.000000] init: processing action (sys.boot_completed=1) from (/system/etc/init/hw/init.rc:1100)
[  130.500000] lowmemorykiller: Killing 'm.example.privateapp' (4321), adj 900,
[  130.600000] lowmemorykiller: Killing 'droid.launcher3' (4322), adj 600,
[  131.000000] lowmemorykiller: send sigkill to 4400 (ndroid.contacts), adj 906, size 5000
EOF
''',
    'logcat': r'''
case "$*" in
*events*)
	cat <<'EOF'
    17.100   500   500 I boot_progress_start: 17050
    17.300   500   500 I boot_progress_preload_start: 17290
    27.300   500   500 I boot_progress_preload_end: 27310
    55.500   900   920 I boot_progress_enable_screen: 55500
    56.000   400   400 I sf_stop_bootanim: 56000
   131.000   900   950 I am_kill: [0,4500,com.example.privateapp,900,stop com.example.privateapp due to x]
   131.200   900   950 I am_kill: [0,4501,org.lineageos.jelly,905,empty #17]
   100.000   900   950 I am_kill: [0,4502,org.lineageos.etar,905,empty #18]
EOF
	;;
*main*)
	cat <<'EOF'
    20.100   500   500 D Zygote32Timing: ZygotePreload took to complete: 9800ms
    44.000   900   900 I SystemServerTiming: UpdatePackagesIfNeeded took to complete: 4100ms
    44.100   900   900 I SystemServerTiming: TinyStep took to complete: 3ms
    57.200   900   950 I ActivityTaskManager: Displayed com.android.launcher3/.uioverrides.QuickstepLauncher: +2s100ms
    58.000   900   950 I ActivityTaskManager: Displayed com.example.privateapp/.Main: +1s1ms
    58.500   900   950 I wpa_supplicant: wlan0: Associated with planted-mac-0211 ssid HomeNetworkName
EOF
	;;
esac
''',
    'am': r'''
d=$FAKE_STATE
case $1 in
force-stop) rm -f "$d/running.$2" ;;
start)
	comp=
	while [ $# -gt 0 ]; do [ "$1" = -n ] && comp=$2; shift; done
	pkg=${comp%%/*}
	if [ -e "$d/running.$pkg" ]; then state=HOT; t=400; else state=COLD; t=2500; : > "$d/running.$pkg"; fi
	printf 'Starting: Intent { cmp=%s }\nStatus: ok\nLaunchState: %s\nActivity: %s\nTotalTime: %s\nWaitTime: %s\nComplete\n' "$comp" "$state" "$comp" "$t" "$((t + 20))"
	;;
esac
''',
    'cmd': r'''
case "$1 $2" in
"package resolve-activity")
	for a in "$@"; do last=$a; done
	case "$*" in
	*category.HOME*) printf 'priority=0\ncom.android.launcher3/.uioverrides.QuickstepLauncher\n' ;;
	*) case $last in
	   com.android.settings) printf 'priority=0\ncom.android.settings/.Settings\n' ;;
	   com.android.calculator2) printf 'priority=0\ncom.android.calculator2/.Calculator\n' ;;
	   com.example.privateapp) printf 'priority=0\ncom.example.privateapp/.Main\n' ;;
	   *) echo 'No activity found' ;;
	   esac ;;
	esac ;;
"settings get") echo 0 ;;
esac
''',
    'dumpsys': r'''
case $1 in
power) echo '  mWakefulness=Awake' ;;
meminfo) printf '%s\n' 'time,100,200' 'proc,native,surfaceflinger,300,20000,N/A,e' 'proc,cached,com.example.privateapp,4500,90000,N/A,e' 'proc,cached,org.lineageos.jelly,4501,50000,N/A,e' 'ram,1834000,600000,1200000' 'lostram,30000' 'oom,cached,140000' ;;
gfxinfo) printf '%s\n' 'Total frames rendered: 0' 'Janky frames: 0 (0.00%)' '90th percentile: 24ms' ;;
package) [ "$2" = dexopt ] && printf '  [%s]\n    path: /x/base.apk\n      arm: [status=speed-profile] [reason=install]\n' "$3" ;;
esac
''',
    'input': 'echo "$*" >> "$FAKE_STATE/input.log"\n',
    'wm': ':\n',
    # Sleeps take no time; a measurement may leave a hook that changes the fake phone instead. The
    # hook learns the measurement's shell from SLEEP_CALLER.
    'sleep': 'SLEEP_CALLER=$PPID\nexport SLEEP_CALLER\n[ -x "$FAKE_STATE/on_sleep" ] && "$FAKE_STATE/on_sleep"\n'
             'exit 0\n',
    'pidof': 'echo 321\n',
}


def read(path):
    with open(path) as handle:
        return handle.read()


def write(path, text, mode=0o644):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as handle:
        handle.write(text)
    os.chmod(path, mode)


def fake_phone(root):
    files = {
        'proc/uptime': '120.50 200.00\n',
        'proc/loadavg': '1.50 1.20 1.00 2/400 5000\n',
        'proc/stat': 'cpu  100 0 100 1000 0 0 0 0 0 0\ncpu0 50 0 50 500 0 0 0 0 0 0\n'
                     'cpu1 50 0 50 500 0 0 0 0 0 0\nintr 1 2 3\n',
        'proc/meminfo': 'MemTotal:        1834000 kB\nMemFree:          400000 kB\nCached:           600000 kB\n'
                        'Active(anon):     300000 kB\nAnonPages:        500000 kB\nSwapTotal:        524284 kB\n'
                        'SwapFree:         500000 kB\n',
        'proc/vmstat': 'nr_free_pages 100000\npswpin 10\npswpout 20\npgmajfault 300\npgscan_kswapd_normal 5\n'
                       'unrelated_counter 7\n',
        'proc/swaps': 'Filename\t\t\t\tType\t\tSize\tUsed\tPriority\n/dev/block/zram0  partition\t524284\t24284\t-1\n',
        'proc/cmdline': 'q20_smp=boot q20_gpu_mhz=192 androidboot.serialno=Q-2-0-X '
                        'androidboot.wifimacaddr=planted-mac-0211 androidboot.q20.gfx=adreno nohlt\n',
        'proc/mounts': '/dev/block/mmcblk0p4 /data ext4 rw,nosuid,nodev,noatime,barrier=1,data=ordered 0 0\n',
        'proc/300/stat': '300 (surfaceflinger) S 1 300 0 0 -1 0 0 0 0 0 120 30 0 0 20 0 1 0 50 0 0\n',
        'proc/4500/stat': '4500 (m.example.privateapp) S 1 300 0 0 -1 0 0 0 0 0 70 10 0 0 20 0 1 0 50 0 0\n',
        'proc/sys/vm/swappiness': '100\n',
        'proc/sys/vm/page-cluster': '0\n',
        'proc/sys/vm/drop_caches': '',
        'sys/block/mmcblk0/queue/scheduler': 'noop [deadline] cfq\n',
        'sys/block/mmcblk0/queue/nr_requests': '128\n',
        'sys/block/mmcblk0/bdi/read_ahead_kb': '128\n',
        'sys/block/zram0/disksize': '536870912\n',
        'sys/block/zram0/comp_algorithm': 'lzo [lz4]\n',
        'sys/block/zram0/orig_data_size': '25000000\n',
        'sys/block/zram0/compr_data_size': '9000000\n',
        'sys/module/lowmemorykiller/parameters/minfree': '18432,23040,27648,32256,36864,46080\n',
        'sys/module/lowmemorykiller/parameters/adj': '0,100,200,250,900,950\n',
        'sys/devices/system/cpu/cpu0/cpuidle/state0/name': 'WFI\n',
        'sys/devices/system/cpu/cpu0/cpuidle/state0/usage': '10\n',
        'sys/devices/system/cpu/cpu0/cpuidle/state0/time': '5000\n',
        'sys/devices/system/cpu/cpu1/online': '1\n',
        'sys/class/power_supply/battery/type': 'Battery\n',
        'sys/class/power_supply/battery/capacity': '80\n',
        'sys/class/power_supply/battery/voltage_now': '4000000\n',
        'sys/class/power_supply/battery/current_now': '-300000\n',
        'sys/class/power_supply/battery/current_avg': '-310000\n',
        'sys/class/power_supply/battery/charge_counter': '2000000\n',
        'sys/class/power_supply/battery/charge_full': '2400000\n',
        'sys/class/power_supply/battery/status': 'Discharging\n',
        'sys/class/power_supply/battery/temp': '300\n',
        'sys/class/power_supply/usb/type': 'USB\n',
        'sys/class/power_supply/usb/online': '0\n',
        'sys/class/thermal/thermal_zone0/type': 'tsens_tz_sensor0\n',
        'sys/class/thermal/thermal_zone0/temp': '44\n',
        'sys/power/wake_lock': 'q20_android_no_suspend\n',
        # what the screen driver counted before the measurement; the ui script clears it
        'sys/devices/platform/q20-fb/flip_hist':
            'gap_ms    <13 13-15.5 15.5-18   18-21   21-29   29-37   37-54  54-104   >=104\n'
            'count       9       9       9       9       9       9       9       9       9\n'
            'moving=81 late=54 (18 ms and more, 66.7%) max_us=999000 idle_gaps=99\n',
    }
    for name, text in files.items():
        write(os.path.join(root, name), text)
    os.makedirs(os.path.join(root, 'data', 'local', 'tmp'), exist_ok=True)


# The wakeups measurement: two snapshots, 10 s apart, of /proc as Linux 3.4 prints it on this
# phone (two CPUs), and a tracing folder with a trace excerpt. In the window system_server's
# Binder:900_3 and surfaceflinger's RenderEngine wake each other across the CPUs, logd's writer
# and a kworker are busy, a private app ("other") has a busy runtime thread and a busy own thread;
# PowerManagerSer and the process 5100 end, Thread-12 and the process 5000 (logcat) start.

WK_IRQS = (  # number, controller, handler, start counts, increase in the window
    (18, 'GIC', 'gp_timer', (3051220, 2954821), (2000, 1900)),
    (20, 'GIC', 'debug_timer', (0, 0), (0, 0)),
    (32, 'GIC', 'msm_dmov', (1234, 0), (2, 0)),
    (134, 'GIC', 'msm_otg, msm_hsusb', (100500, 0), (300, 0)),
    (291, 'msmgpio', 'q20_keypad', (50000, 0), (250, 0)),
    (300, 'msmgpio', 'q20_holster', (7000, 0), (20, 0)),
)
WK_IPIS = (  # name, start counts, increase
    ('CPU start interrupts', (0, 1), (0, 0)),
    ('Timer broadcast interrupts', (0, 0), (0, 0)),
    ('Rescheduling interrupts', (4500000, 4600000), (4500, 4550)),
    ('Function call interrupts', (2000, 3000), (10, 5)),
    ('Single function call interrupts', (300, 200), (1, 0)),
    ('CPU stop interrupts', (0, 0), (0, 0)),
    ('CPU backtrace', (0, 0), (0, 0)),
)
# per CPU: schedstat (yld, sched_count, goidle, ttwu, ttwu_local, run ns, wait ns, slices), domain
# wake_remote; and its increase
WK_SCHED = (
    ((0, 9000000, 3000000, 5000000, 2000000, 1234567890123, 98765432100, 8000000), 400000,
     (0, 10000, 4000, 9000, 4500, 1250000000, 200000000, 8000), 4500),
    ((0, 8000000, 2800000, 4800000, 2100000, 1134567890123, 88765432100, 7000000), 410000,
     (0, 9500, 3900, 9200, 4700, 1300000000, 210000000, 7900), 4500),
)
# per CPU: nr_events, idle_calls, idle_sleeps, idle_sleeptime ns, and their increase
WK_TICK = (((900000, 2500000, 800000, 100000000000), (2000, 5000, 1500, 8750000000)),
           ((850000, 2400000, 790000, 99000000000), (1900, 4900, 1480, 8700000000)))
WK_HRTIMERS = {
    'start': (('tick_sched_timer', 'hrtimer_wakeup', 'hrtimer_wakeup', 'hrtimer_wakeup', 'sched_rt_period_timer'),
              ('tick_sched_timer', 'hrtimer_wakeup', 'hrtimer_wakeup', 'it_real_fn')),
    'end': (('tick_sched_timer', 'hrtimer_wakeup', 'hrtimer_wakeup', 'hrtimer_wakeup', 'hrtimer_wakeup',
             'watchdog_timer_fn', '<bf012345>'),
            ('tick_sched_timer', 'hrtimer_wakeup', 'hrtimer_wakeup')),
}
# pid, tid, name, start (voluntary, involuntary, run ns) or None, end the same or None
WK_THREADS = (
    (1, 1, 'init', (1000, 50, 5000000000), (1001, 50, 5001000000)),
    (200, 200, 'kworker/0:1', (500000, 10, 90000000000), (501000, 10, 90020000000)),
    (210, 210, 'ksoftirqd/0', (40000, 0, 2000000000), (40300, 0, 2003000000)),
    (300, 300, 'surfaceflinger', (90000, 900, 80000000000), (90010, 900, 80000500000)),
    (300, 320, 'RenderEngine', (70000, 3000, 60000000000), (70600, 3020, 60040000000)),
    (640, 640, 'logd', (5000, 10, 1000000000), (5000, 10, 1000000000)),
    (640, 650, 'logd.writer', (300000, 400, 30000000000), (301200, 400, 30060000000)),
    (900, 900, 'system_server', (80000, 2000, 400000000000), (80005, 2000, 400001000000)),
    (900, 950, 'Binder:900_3', (123456, 789, 50000000000), (127356, 889, 50080000000)),
    (900, 960, 'android.bg', (20000, 100, 9000000000), (20050, 100, 9002000000)),
    (900, 975, 'PowerManagerSer', (3000, 10, 1000000000), None),
    (900, 980, 'Thread-12', None, (40, 0, 3000000)),
    (4500, 4500, 'm.example.privateapp', (60000, 600, 70000000000), (60200, 600, 70010000000)),
    (4500, 4510, 'HeapTaskDaemon', (10000, 30, 8000000000), (10700, 30, 8030000000)),
    (4500, 4520, 'SecretSyncThrea', (5000, 5, 4000000000), (5800, 5, 4050000000)),
    (5000, 5000, 'logcat', None, (60, 2, 40000000)),
    (5100, 5100, 'sh', (12, 1, 2000000), None),
)
WK_TRACE = """\
# tracer: nop
#
# entries-in-buffer/entries-written: 26/26   #P:2
#
#                              _-----=> irqs-off
#                             / _----=> need-resched
#                            | / _---=> hardirq/softirq
#                            || / _--=> preempt-depth
#                            ||| /     delay
#           TASK-PID   CPU#  ||||    TIMESTAMP  FUNCTION
#              | |       |   ||||       |         |
""" + ''.join(
    '          <idle>-0     [000] d.h2   131.%06d: irq_handler_entry: irq=18 name=gp_timer handler=msm_timer_interrupt\n'
    '          <idle>-0     [000] d.h4   131.%06d: sched_wakeup: comm=Binder:900_3 pid=950 prio=120 success=1 '
    'target_cpu=000\n' % (i * 1000, i * 1000 + 20) for i in range(4)) + ''.join(
    '    Binder:900_3-950   [000] d..3   131.%06d: sched_wakeup: comm=RenderEngine pid=320 prio=112 success=1 '
    'target_cpu=001\n' % (i * 1000 + 300) for i in range(6)) + ''.join(
    '  HeapTaskDaemon-4510  [001] d..3   132.%06d: sched_wakeup: comm=m.example.privateapp pid=4500 prio=120 '
    'success=1 target_cpu=000\n' % (i * 1000) for i in range(3)) + ''.join(
    '     kworker/1:2-777   [001] d..3   132.%06d: sched_wakeup: comm=Signal Catcher pid=4600 prio=120 success=1 '
    'target_cpu=001\n' % (i * 1000 + 500) for i in range(2)) + (
    '     logd.writer-650   [000] d..3   132.900000: sched_wakeup: comm=m.example.privateapp pid=4999 prio=120 '
    'success=1 target_cpu=001\n') + ''.join(
    '          <idle>-0     [000] d.h2   132.%06d: irq_handler_entry: irq=291 name=q20_keypad handler=gpio_keys\n'
    % (i * 7000) for i in range(2))


def wk_interrupts(phase):
    later = phase == 'end'
    out = ['           CPU0       CPU1       ']
    for number, chip, action, start, grow in WK_IRQS:
        counts = [s + (g if later else 0) for s, g in zip(start, grow)]
        out.append('%3d: ' % number + ''.join('%10u ' % c for c in counts) + ' %8s' % chip + '  ' + action)
    for i, (name, start, grow) in enumerate(WK_IPIS):
        counts = [s + (g if later else 0) for s, g in zip(start, grow)]
        out.append('IPI%u: ' % i + ''.join('%10u ' % c for c in counts) + ' ' + name)
    out.append('Err: %10u' % 0)
    return '\n'.join(out) + '\n'


def wk_schedstat(phase):
    out = ['version 15', 'timestamp %d' % (4294940000 + (1000 if phase == 'end' else 0))]
    for cpu, (values, remote, grow, grow_remote) in enumerate(WK_SCHED):
        if phase == 'end':
            values = [v + g for v, g in zip(values, grow)]
            remote += grow_remote
        out.append('cpu%d %d 0 %d %d %d %d %d %d %d' % ((cpu,) + tuple(values)))
        out.append('domain0 00000003 ' + ' '.join(['0'] * 33) + ' %d 7 0' % remote)
    return '\n'.join(out) + '\n'


def wk_stat(phase):
    k = 1 if phase == 'end' else 0
    return ('cpu  %d 0 %d %d 0 0 %d 0 0 0\n' % (5000 + 120 * k, 3000 + 130 * k, 90000 + 1750 * k, 100 + k) +
            'cpu0 %d 0 %d %d 0 0 %d 0 0 0\n' % (2500 + 60 * k, 1500 + 65 * k, 45000 + 875 * k, 50 + k) +
            'cpu1 %d 0 %d %d 0 0 0 0 0 0\n' % (2500 + 60 * k, 1500 + 65 * k, 45000 + 875 * k) +
            'intr %d 0 0 %d\n' % (10000000 + 20000 * k, 3051220 + 2000 * k) +
            'ctxt %d\nbtime 1765000000\nprocesses %d\nprocs_running 1\nprocs_blocked 0\n'
            % (9876543 + 20000 * k, 12345 + 5 * k) +
            'softirq %d 0 %d 10 20 30 0 40 %d 50 %d\n'
            % (500000 + 3000 * k, 200000 + 1000 * k, 150000 + 500 * k, 149850 + 1500 * k))


def wk_timer_list(phase):
    now = 130500000000 if phase == 'end' else 120500000000
    out = ['Timer List Version: v0.6', 'HRTIMER_MAX_CLOCK_BASES: 3', 'now at %d nsecs' % now]
    for cpu, (start, grow) in enumerate(WK_TICK):
        values = [s + (g if phase == 'end' else 0) for s, g in zip(start, grow)]
        out += ['', 'cpu: %d' % cpu]
        for base, clock in enumerate(('ktime_get', 'ktime_get_real', 'ktime_get_boottime')):
            out += [' clock %d:' % base, '  .base:       c0d1e%03x' % base, '  .index:      %d' % base,
                    '  .resolution: 1 nsecs', '  .get_time:   %s' % clock, '  .offset:     0 nsecs', 'active timers:']
            if base == 0:
                for i, callback in enumerate(WK_HRTIMERS[phase][cpu]):
                    out += [' #%d: <c0d2%04x>, %s, S:01' % (i, i, callback),
                            ' # expires at %d-%d nsecs [in 1000000 to 1000000 nsecs]' % (now + 1000000, now + 1000000)]
        for key, value in (('expires_next', '%d nsecs' % (now + 1000000)), ('hres_active', '1'),
                           ('nr_events', values[0]), ('nr_retries', '3'), ('nr_hangs', '0'),
                           ('max_hang_time', '0 nsecs'), ('nohz_mode', '2'), ('idle_tick', '%d nsecs' % now),
                           ('tick_stopped', '1'), ('idle_jiffies', '4294940000'), ('idle_calls', values[1]),
                           ('idle_sleeps', values[2]), ('idle_entrytime', '%d nsecs' % now),
                           ('idle_waketime', '%d nsecs' % now), ('idle_exittime', '%d nsecs' % now),
                           ('idle_sleeptime', '%d nsecs' % values[3]), ('iowait_sleeptime', '5000000 nsecs'),
                           ('last_jiffies', '4294940000'), ('next_jiffies', '4294940001'),
                           ('idle_expires', '%d nsecs' % now)):
            out.append('  .%-15s: %s' % (key, value))
        out.append('jiffies: 4294940000')
    out += ['', '', 'Tick Device: mode:     1', 'Broadcast device', 'Clock Event Device: <NULL>',
            'tick_broadcast_mask: 00000000', 'tick_broadcast_oneshot_mask: 00000000', '']
    for cpu in range(2):
        out += ['', 'Tick Device: mode:     1', 'Per CPU device: %d' % cpu, 'Clock Event Device: gp_timer',
                ' max_delta_ns:   134217727', ' min_delta_ns:   1000', ' mult:           140737',
                ' shift:          32', ' mode:           3', ' next_event:     %d nsecs' % now,
                ' set_next_event: msm_timer_set_next_event', ' set_mode:       msm_timer_set_mode',
                ' event_handler:  hrtimer_interrupt', ' retries:        0']
    return '\n'.join(out) + '\n'


def wk_proc(root, phase):
    """The /proc files of one snapshot under root (threads of the other snapshot are not touched)."""
    for name, text in (('interrupts', wk_interrupts(phase)), ('schedstat', wk_schedstat(phase)),
                       ('stat', wk_stat(phase)), ('timer_list', wk_timer_list(phase)),
                       ('uptime', '%s 200.00\n' % ('130.50' if phase == 'end' else '120.50'))):
        write(os.path.join(root, 'proc', name), text)
    for pid, tid, name, start, end in WK_THREADS:
        values = end if phase == 'end' else start
        task = os.path.join(root, 'proc', str(pid), 'task', str(tid))
        if values is None:
            shutil.rmtree(task, ignore_errors=True)
            continue
        vol, nvol, run = values
        write(os.path.join(task, 'status'),
              'Name:\t%s\nState:\tS (sleeping)\nTgid:\t%d\nPid:\t%d\nPPid:\t1\nTracerPid:\t0\n'
              'Uid:\t1000\t1000\t1000\t1000\nThreads:\t3\nCpus_allowed:\t3\nCpus_allowed_list:\t0-1\n'
              'voluntary_ctxt_switches:\t%d\nnonvoluntary_ctxt_switches:\t%d\n' % (name, pid, tid, vol, nvol))
        write(os.path.join(task, 'schedstat'), '%d %d %d\n' % (run, run // 50, vol + nvol))


def fake_wakeups(root, state, trace=True, kill=False, busy=False):
    """The start snapshot under root; the sleep hook turns it into the end snapshot (the window),
    then (the trace's 2 s) fills the trace when the events and tracing_on were enabled."""
    wk_proc(root, 'start')
    wk_proc(os.path.join(state, 'end'), 'end')
    if trace:
        tr = os.path.join(root, 'sys', 'kernel', 'debug', 'tracing')
        for name, text in (('trace', 'stale line from before\n'), ('tracing_on', '0\n'),
                           ('set_event', 'sched:sched_switch\n' if busy else ''), ('current_tracer', 'nop\n'),
                           ('events/sched/sched_wakeup/enable', '0\n'),
                           ('events/irq/irq_handler_entry/enable', '0\n'),
                           ('per_cpu/cpu0/stats', 'entries: 20\noverrun: 0\ncommit overrun: 0\n'),
                           ('per_cpu/cpu1/stats', 'entries: 6\noverrun: 2\ncommit overrun: 0\n')):
            write(os.path.join(tr, name), text)
        write(os.path.join(state, 'trace.txt'), WK_TRACE)
    write(os.path.join(state, 'on_sleep'), '#!/bin/sh\n'
          's=$FAKE_STATE\n'
          't=$PERF_ROOT/sys/kernel/debug/tracing\n'
          'if [ ! -e "$s/window.done" ]; then\n'
          '\tcp -R "$s/end/." "$PERF_ROOT/"\n'
          '\trm -rf "$PERF_ROOT/proc/900/task/975" "$PERF_ROOT/proc/5100"\n'
          '\t: > "$s/window.done"\n'
          'else\n'
          '\techo "$(cat "$t/events/sched/sched_wakeup/enable") $(cat "$t/events/irq/irq_handler_entry/enable")'
          ' $(cat "$t/tracing_on") $(wc -c < "$t/trace" | tr -d " ")" > "$s/trace.seen"\n'
          '\tif [ "$(cat "$t/events/sched/sched_wakeup/enable")" = 1 ] && [ "$(cat "$t/tracing_on")" = 1 ] && \\\n'
          '\t\t[ ! -s "$t/trace" ]; then cp "$s/trace.txt" "$t/trace"; fi\n'
          '\t%s\n'
          'fi\n' % ('kill -TERM "$SLEEP_CALLER"' if kill else ':'), 0o755)


def tracing_state(root):
    """The fake tracing folder after a run: (sched_wakeup enable, irq_handler_entry enable,
    tracing_on, trace contents)."""
    tr = os.path.join(root, 'sys', 'kernel', 'debug', 'tracing')
    return tuple(read(os.path.join(tr, name)) for name in (
        'events/sched/sched_wakeup/enable', 'events/irq/irq_handler_entry/enable', 'tracing_on', 'trace'))


def shells():
    wanted = os.environ.get('PERF_TEST_SHELLS', 'sh ksh dash mksh').split()
    return [s for s in wanted if shutil.which(s)]


class PhoneScriptTest(unittest.TestCase):
    """Runs every measurement as run.sh --print composes it, under each host shell."""

    def setUp(self):
        self.base = os.path.join(WORK, 'phone')
        shutil.rmtree(self.base, ignore_errors=True)
        self.bin = os.path.join(self.base, 'bin')
        for name, body in STUBS.items():
            write(os.path.join(self.bin, name), '#!/bin/sh\n' + body, 0o755)

    def run_measurement(self, shell, measurement, settings=(), wait_for=None, fake=None, rc=0, tag=''):
        """fake: arguments of fake_wakeups; rc: the exit status expected; tag: a variant's folder.
        The fake phone's folder is left in self.root."""
        root = self.root = os.path.join(self.base, shell, measurement + tag)
        state = os.path.join(root, 'state')
        fake_phone(root)
        os.makedirs(state, exist_ok=True)
        if measurement == 'wakeups':
            fake_wakeups(root, state, **(fake or {}))
        if measurement == 'cpu':
            # during the window: surfaceflinger and the app use CPU time, so does cpu0
            write(os.path.join(state, 'on_sleep'), '#!/bin/sh\n'
                  'r=$PERF_ROOT\n'
                  'echo "300 (surfaceflinger) S 1 300 0 0 -1 0 0 0 0 0 220 50 0 0 20 0 1 0 50 0 0" > $r/proc/300/stat\n'
                  'echo "4500 (m.example.privateapp) S 1 3 0 0 -1 0 0 0 0 0 75 10 0 0 20 0 1 0 50 0 0" > $r/proc/4500/stat\n'
                  'printf "cpu  200 0 150 1650 0 0 0 0 0 0\\ncpu0 100 0 100 800 0 0 0 0 0 0\\n" > $r/proc/stat\n', 0o755)
        if measurement == 'ui':
            # The screen driver counts again from zero after the script has written to the file,
            # as on the phone. The fake file is an ordinary one, so the hook stands in for the
            # driver: once the file holds the script's 0, the swipes' counts are there. No file
            # mode keeps the script from writing, so the test is the same for root.
            write(os.path.join(state, 'on_sleep'), '#!/bin/sh\n'
                  'h=$PERF_ROOT/sys/devices/platform/q20-fb/flip_hist\n'
                  'read -r first < "$h"\n'
                  '[ "$first" = 0 ] || exit 0\n'
                  'printf "%s\\n" '
                  '"gap_ms    <13 13-15.5 15.5-18   18-21   21-29   29-37   37-54  54-104   >=104" '
                  '"count       1     300     253      40      20      10       5       3       7" '
                  '"moving=632 late=78 (18 ms and more, 12.3%) max_us=212000 idle_gaps=7" > "$h"\n', 0o755)
        script = os.path.join(root, 'composed.sh')
        composed = subprocess.run(['sh', os.path.join(PERF, 'run.sh'), '--print', measurement] + list(settings),
                                  capture_output=True, text=True, check=True).stdout
        with open(script, 'w') as handle:
            handle.write(composed)
        env = dict(os.environ, PERF_ROOT=root, FAKE_STATE=state, PERF_SLEEP=os.path.join(self.bin, 'sleep'),
                   PATH=self.bin + os.pathsep + os.environ['PATH'])
        done = subprocess.run([shell, script], capture_output=True, text=True, env=env, timeout=120)
        self.assertEqual(done.returncode, rc, done.stderr)
        output = done.stdout
        if wait_for:
            # the battery sampler runs detached; then collect what it wrote
            deadline = time.time() + 60
            path = os.path.join(root, 'data', 'local', 'tmp', 'bb2droid-perf', 'battery.txt')
            while time.time() < deadline:
                if os.path.exists(path) and wait_for in open(path).read():
                    break
                time.sleep(0.2)
            collect = composed.replace(': "${PERF_BATT_MODE:=start}"', ': "${PERF_BATT_MODE:=collect}"')
            with open(script, 'w') as handle:
                handle.write(collect)
            output += subprocess.run([shell, script], capture_output=True, text=True, env=env, timeout=60).stdout
        for secret in SECRET + ('Q-2-0-X',):
            self.assertNotIn(secret, output, '%s %s' % (shell, measurement))
        lines = output.splitlines()
        self.assertTrue(lines)
        for line in lines:
            self.assertTrue(line.startswith('PERF '), line)
            for word in line.split()[2:]:
                self.assertIn('=', word, line)
        folder = os.path.join(root, 'result')
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, '%s-1.txt' % measurement), 'w') as handle:
            handle.write(output)
        return output, perf.summarize(folder, quiet=True)

    def test_all(self):
        found = shells()
        self.assertTrue(found, 'no shell to run the phone scripts')
        for shell in found:
            with self.subTest(shell=shell, measurement='boot'):
                out, m = self.run_measurement(shell, 'boot')
                self.assertEqual(m['boot.kernel_done_s'], 1.2)
                self.assertEqual(m['boot.completed_s'], 59.0)
                self.assertEqual(m['boot.launcher_shown_s'], 57.2)
                self.assertEqual(m['boot.data_check_s'], 1.25)
                self.assertIn('component=other', out)
                self.assertNotIn('TinyStep', out)
                self.assertIn('PERF env key=cmdline.nohlt value=1', out)
                self.assertIn('PERF env key=io.scheduler value=deadline', out)
                self.assertIn('PERF env key=zram.algorithm value=lz4', out)
            with self.subTest(shell=shell, measurement='launch'):
                out, m = self.run_measurement(shell, 'launch', ['PERF_RUNS=2',
                                                                'PERF_APPS=com.android.settings home com.missing.app'])
                self.assertEqual(m['launch.com.android.settings.cold_median_ms'], 2500)
                self.assertEqual(m['launch.com.android.settings.warm_median_ms'], 400)
                self.assertEqual(m['launch.home.cold_median_ms'], 2500)
                self.assertIn('status=missing', out)
                self.assertIn('PERF env key=dexopt.com.android.settings value=speed-profile', out)
            with self.subTest(shell=shell, measurement='memory'):
                out, m = self.run_measurement(shell, 'memory', ['PERF_ROUNDS=2',
                                                                'PERF_APPS=com.android.settings com.example.privateapp'])
                self.assertEqual(m['switch.launches'], 4)
                self.assertEqual(m['kills.kernel'], 3)
                self.assertEqual(m['kills.am'], 2)
                self.assertEqual(m['mem.cached_processes_end'], 2)
                self.assertIn('name=droid.launcher3', out)
                self.assertIn('name=ndroid.contacts', out)
                self.assertIn('kb=20000', out)
                self.assertIn('reason=empty', out)
            with self.subTest(shell=shell, measurement='cpu'):
                out, m = self.run_measurement(shell, 'cpu', ['PERF_WINDOW=1'])
                self.assertIn('PERF cpu phase=start cpu=0 online=1 governor=none', out)
                self.assertIn('PERF cpuidle phase=end cpu=0 state=WFI', out)
                self.assertIn('PERF proc name=surfaceflinger ticks=120', out)
                self.assertIn('PERF proc name=other ticks=5', out)
                self.assertEqual(m['cpu.all_busy_pct'], 18.8)
            with self.subTest(shell=shell, measurement='ui'):
                out, m = self.run_measurement(shell, 'ui', ['PERF_UI_SWIPES=2'])
                self.assertEqual(m['ui.late_pct'], 12.3)         # the swipes' counts, not the older ones
                self.assertEqual(m['ui.frames'], 632)
                self.assertEqual(m['ui.gfx_frames'], 0)
            with self.subTest(shell=shell, measurement='battery'):
                out, m = self.run_measurement(shell, 'battery', ['PERF_BATT_MODE=start', 'PERF_BATT_SECONDS=3',
                                                                 'PERF_BATT_INTERVAL=1'], wait_for='state=done')
                self.assertIn('state=started', out)
                self.assertEqual(m['battery.samples'], 4)
                self.assertEqual(m['battery.drain_avg_ma'], 310.0)
                self.assertEqual(m['battery.usb_online_samples'], 0)
            with self.subTest(shell=shell, measurement='wakeups'):
                self.check_wakeups(shell)

    def scratch_left(self):
        folder = os.path.join(self.root, 'data', 'local', 'tmp', 'bb2droid-perf', 'tmp')
        return sorted(n for n in os.listdir(folder) if n.startswith('wk.')) if os.path.isdir(folder) else []

    def check_wakeups(self, shell):
        out, m = self.run_measurement(shell, 'wakeups', ['PERF_WAKEUPS_TRACE=1'])
        # the trace was on during its 2 s (the stale buffer cleared first), and everything is back
        seen = read(os.path.join(self.root, 'state', 'trace.seen')).split()
        self.assertEqual(seen, ['1', '1', '1', '0'])
        self.assertEqual(tracing_state(self.root), ('0\n', '0\n', '0\n', ''))
        self.assertEqual(self.scratch_left(), [])
        for private in ('privateapp', 'SecretSyncThrea', 'c0d2', 'bf012345'):
            self.assertNotIn(private, out)
        self.assertEqual(m['wakeups.window_s'], 10)
        self.assertEqual(m['wakeups.ipi_resched_per_s'], 905)
        self.assertEqual(m['wakeups.cpu0_cross_wakeups_per_s'], 450)
        self.assertEqual(m['wakeups.cpu1_run_pct'], 13)
        self.assertEqual(m['wakeups.cpu0_idle_pct'], 87.5)
        self.assertEqual(m['wakeups.ctxt_per_s'], 2000)
        self.assertEqual((m['wakeups.threads_new'], m['wakeups.threads_gone']), (2, 2))
        self.assertEqual(m['wakeups.trace_cross_cpu_pct'], 62.5)
        a = perf.wakeups_analyse(recs(out))
        self.assertEqual([(r['id'], r['per_s']) for r in a['irqs'][:4]],
                         [('IPI2', 905), ('18', 390), ('134', 30), ('291', 25)])
        self.assertEqual([(t['tid'], t['proc'], t['name'], t['per_s']) for t in a['threads'][:6]],
                         [('950', 'system_server', 'Binder:900_3', 400), ('650', 'logd', 'logd.writer', 120),
                          ('200', 'kworker/0:1', 'kworker/0:1', 100), ('4520', 'other', 'other', 80),
                          ('4510', 'other', 'HeapTaskDaemon', 70), ('320', 'surfaceflinger', 'RenderEngine', 62)])
        self.assertEqual(sorted(t['name'] for t in a['threads'] if t['new']), ['Thread-12', 'logcat'])
        self.assertEqual(a['threads'][0]['cpu_pct'], 0.8)
        self.assertEqual([(e['callback'], e['n']) for e in a['hrtimers'][:2]],
                         [('hrtimer_wakeup', 6), ('tick_sched_timer', 2)])
        self.assertEqual([(w['name'], w['n'], w['cross_pct']) for w in a['wakers']],
                         [('Binder:900_3', 6, 100), ('idle', 4, 0), ('HeapTaskDaemon', 3, 100),
                          ('kworker/1:2', 2, 0), ('logd.writer', 1, 100)])
        self.assertEqual([(w['proc'], w['name']) for w in a['wakees'][:5]],
                         [('surfaceflinger', 'RenderEngine'), ('system_server', 'Binder:900_3'), ('other', 'other'),
                          ('unknown', 'Signal_Catcher'), ('unknown', 'other')])
        self.assertEqual([(r['irq'], r['per_s']) for r in a['trace_irqs']], [('18', 2), ('291', 1)])
        self.assertEqual(a['clockevt'], {'broadcast': 'none', '0': 'gp_timer', '1': 'gp_timer'})
        report = perf.wakeups_report(a, 'wakeups-1.txt')
        self.assertIn('Rescheduling_interrupts', report[3])
        self.assertTrue(report[-1].startswith('  ') and 'q20_keypad' in report[-1], report[-1])
        for name in ('wakeups-irq.csv', 'wakeups-cpu.csv', 'wakeups-hrtimer.csv', 'wakeups-threads.csv',
                     'wakeups-trace.csv'):
            self.assertTrue(os.path.exists(os.path.join(self.root, 'result', name)), name)

    def test_wakeups_trace_cases(self):
        """The trace stopped by a signal, a tracing folder in use, none, and the trace off."""
        found = shells()
        self.assertTrue(found, 'no shell to run the phone scripts')
        for shell in found:
            with self.subTest(shell=shell, case='signal'):
                out, _ = self.run_measurement(shell, 'wakeups', ['PERF_WAKEUPS_TRACE=1'], fake={'kill': True}, rc=1,
                                              tag='-signal')
                self.assertEqual(read(os.path.join(self.root, 'state', 'trace.seen')).split(),
                                 ['1', '1', '1', '0'])
                self.assertEqual(tracing_state(self.root), ('0\n', '0\n', '0\n', ''))
                self.assertEqual(self.scratch_left(), [])
                self.assertNotIn('PERF trace ', out)
        shell = found[0]
        for case, fake, settings, line in (
                ('busy', {'busy': True}, ['PERF_WAKEUPS_TRACE=1'],
                 'PERF trace status=skipped reason=tracing_in_use where=debugfs'),
                ('none', {'trace': False}, ['PERF_WAKEUPS_TRACE=1'], 'PERF trace status=skipped reason=no_tracing_folder'),
                ('off', {}, [], 'PERF trace status=skipped reason=off')):
            with self.subTest(shell=shell, case=case):
                out, m = self.run_measurement(shell, 'wakeups', settings, fake=fake, tag='-' + case)
                self.assertEqual([l for l in out.splitlines() if l.startswith('PERF trace ')], [line])
                if case != 'none':
                    # untouched: the stale buffer is still there
                    self.assertEqual(tracing_state(self.root), ('0\n', '0\n', '0\n', 'stale line from before\n'))
                self.assertEqual(self.scratch_left(), [])
                self.assertEqual(m['wakeups.ipi_resched_per_s'], 905)
                self.assertNotIn('wakeups.trace_wakeups_per_s', m)


class RunShTest(unittest.TestCase):
    def run_sh(self, *args):
        return subprocess.run(['sh', os.path.join(PERF, 'run.sh')] + list(args), capture_output=True, text=True)

    def test_refusals(self):
        self.assertEqual(self.run_sh('--print', 'nothing').returncode, 2)
        self.assertEqual(self.run_sh('--print', 'boot', 'PERF_X=$(reboot)').returncode, 2)
        self.assertEqual(self.run_sh('--print', 'boot', 'PERF_X="a"').returncode, 2)
        self.assertEqual(self.run_sh('--print', 'boot', 'OTHER=1').returncode, 2)
        self.assertEqual(self.run_sh('--print', 'boot', 'PERF_ROOT=/tmp').returncode, 2)
        self.assertEqual(self.run_sh('../x', 'boot').returncode, 2)

    def test_print(self):
        done = self.run_sh('--print', 'launch', 'PERF_RUNS=3', 'PERF_APPS=com.android.settings home')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn(': "${PERF_RUNS:=3}"', done.stdout)
        self.assertIn(': "${PERF_APPS:=com.android.settings home}"', done.stdout)
        self.assertIn('perf_env launch', done.stdout)
        done = self.run_sh('--print', 'wakeups', 'PERF_WAKEUPS_S=30', 'PERF_WAKEUPS_TRACE=1')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn(': "${PERF_WAKEUPS_S:=30}"', done.stdout)
        self.assertIn('wk_capture start', done.stdout)


class StaticTest(unittest.TestCase):
    """What the phone's shell and toybox may lack, and what must not be printed."""

    def scripts(self):
        folder = os.path.join(PERF, 'phone')
        return [os.path.join(folder, n) for n in sorted(os.listdir(folder)) if n.endswith('.sh')]

    def test_portable(self):
        import re
        for path in self.scripts():
            text = open(path).read()
            body = '\n'.join(l for l in text.splitlines() if not l.lstrip().startswith('#'))
            for pattern, why in ((r'\bawk\b', 'awk is not assumed on the phone'), (r'\[\[', 'not POSIX'),
                                 (r'^\s*function\s', 'not POSIX'), (r'\blocal\s', 'not POSIX'),
                                 (r'/system/bin/', 'commands are taken from PATH'),
                                 (r'/proc/version\b', 'carries the build user and host'),
                                 (r'ro\.serialno|androidboot\.serialno|wifimacaddr', 'identifiers')):
                self.assertIsNone(re.search(pattern, body, re.M), '%s: %s' % (os.path.basename(path), why))
            for shell in shells():
                done = subprocess.run([shell, '-n', path], capture_output=True, text=True)
                self.assertEqual(done.returncode, 0, '%s -n %s: %s' % (shell, path, done.stderr))


if __name__ == '__main__':
    os.makedirs(WORK, exist_ok=True)
    unittest.main()
