#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Host tests of ims-call: built for the computer (cc -DIMS_REG_HOST) against fake_ims.py's card
and DNS server and fake_call.py's P-CSCF and called party on loopback.

    python3 -I tools/ims-probe/hosttest/test_ims_call.py WORKDIR

WORKDIR receives the host build and the scratch files (under call/). No phone, no Docker.
"""

import os
import re
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import math  # noqa: E402
import wave  # noqa: E402

import fake_call  # noqa: E402
import fake_ims  # noqa: E402
import milenage  # noqa: E402
import test_ims_reg  # noqa: E402
from fake_ims import fake_modem  # noqa: E402

TOOL = MEDIA = None
SET1, SET2 = milenage.TEST_SETS
NUMBER = '+' + fake_modem.planted(2, 11)          # the called number, made at run time
LOCAL = '0' + fake_modem.planted(4, 9)
NO_DATA = b'\x7c'


def tone(t):
    return 9000 * math.sin(2 * math.pi * 440 * t) + 5000 * math.sin(2 * math.pi * 1000 * t)


def speech(t):
    """Voiced sound with a moving pitch and two formants in syllables: 1.2 s of it, then 0.8 s of silence
    (media_test.c has the same)."""
    if t % 2.0 >= 1.2:
        return 0.0
    f0 = 120 + 15 * math.sin(2 * math.pi * 0.7 * t)
    phase = 2 * math.pi * (120 * t - 15 / (2 * math.pi * 0.7) * math.cos(2 * math.pi * 0.7 * t))
    v, h = 0.0, 1
    while h * f0 < 3400:
        f = h * f0
        v += (1 / (1 + ((f - 600) / 250) ** 2) + 0.6 / (1 + ((f - 1700) / 350) ** 2)) * math.sin(h * phase)
        h += 1
    return 1800 * v * (0.55 + 0.45 * math.sin(2 * math.pi * 4 * t))


SOUNDS = {}


def sound(kind, rate, seconds=4):
    """The samples of a signal, 16 bit little-endian, one channel."""
    key = (kind, rate, seconds)
    if key not in SOUNDS:
        f = speech if kind == 'speech' else tone
        SOUNDS[key] = struct.pack('<%dh' % (rate * seconds), *[int(f(i / rate)) for i in range(rate * seconds)])
    return SOUNDS[key]


def wav_bytes(pcm, rate, channels=1):
    if channels == 2:                      # the same sound in both channels
        pcm = b''.join(pcm[i:i + 2] * 2 for i in range(0, len(pcm), 2))
    return (b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVEfmt ' +
            struct.pack('<IHHIIHH', 16, 1, channels, rate, rate * 2 * channels, 2 * channels, 16) +
            b'data' + struct.pack('<I', len(pcm)) + pcm)


def secrets():
    return test_ims_reg.secrets() + [NUMBER[1:], LOCAL, 'callee', 'scscf', 'orig', fake_call.FAR, 'phone-context',
                                     'net1', 'subnet', 'probe']


class CallTest(unittest.TestCase):
    setUp = test_ims_reg.RegTest.setUp
    tearDown = test_ims_reg.RegTest.tearDown
    write_env = test_ims_reg.RegTest.write_env
    stop = test_ims_reg.RegTest.stop
    lines_in = test_ims_reg.RegTest.lines_in
    check_policy = test_ims_reg.RegTest.check_policy

    # --- the other side and the program --------------------------------------------------------
    def start(self, card=None, **net):
        image = fake_modem.Image(os.path.join(self.dir, 'smem.bin'), os.path.join(self.dir, 'ipc.bin'))
        self.card = fake_ims.Card(image, self.uim, **(card or {}))
        self.pcscf = fake_call.CallNet(self.card, self.xlog, fake_ims.IMPI, fake_ims.IMPU_ISIM, **net)
        self.dns = fake_ims.Dns(self.pcscf.port)
        for t in (self.card, self.pcscf, self.dns):
            t.start()

    def command(self, *args):
        return [TOOL, '-d', 'unix:' + self.uim, '-e', self.env, '--dns-port', str(self.dns.port), '--xfrm-log', self.xlog,
                '--rtnl-log', self.rlog, '-P', str(self.pcscf.port)] + list(args)

    def check_output(self, rc, out, err):
        self.assertEqual(err, b'')
        self.assertGreaterEqual(rc, 0, 'ended by a signal: ' + out)
        lines = out.splitlines()
        self.assertTrue(lines, 'no output')
        for line in lines:
            self.assertTrue(line.startswith('IMSC '), line)
        self.assertTrue(lines[-1].startswith('IMSC RESULT rc=%d ' % rc), out)
        self.assertIsNone(re.search(r'\d{7}', out), 'a run of seven digits')
        self.assertIsNone(re.search(r'\d+\.\d+\.\d+\.\d+', out), 'an address')
        self.assertNotIn('@', out)
        for value in secrets():
            self.assertNotIn(value.lower(), out.lower())

    def file(self, name, data):
        path = os.path.join(self.dir, name)
        with open(path, 'wb') as f:
            f.write(data)
        return path

    def run_tool(self, *args, rc=0, timeout=90, **net):
        self.start(**net)
        try:
            p = subprocess.run(self.command(*args), stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
        finally:
            self.stop()
        out = p.stdout.decode('ascii')
        with open(os.path.join(self.dir, 'output.txt'), 'w') as f:      # kept for reading after a failure
            f.write(out)
        self.check_output(p.returncode, out, p.stderr)
        self.assertEqual(self.pcscf.errors, [], out)
        self.assertEqual(p.returncode, rc, out)
        return out

    def call(self, *args, number=NUMBER, **net):
        net.setdefault('target', 'tel:' + number)
        return self.run_tool('-c', self.file('number', number.encode() + b'\n'), *args, **net)

    def stages(self):
        return [s for s, _, _ in self.pcscf.seen]

    def answers(self):
        return [int(a.first.split()[1]) for a in self.pcscf.answers]

    def check_sent(self, frames, wb, octet, per=1, least=20, blocked=()):
        """What the called party received: RTP version 2, one payload type, sequence numbers and
        timestamps in step, and as payloads the file's frames in order, again from its start."""
        packets = self.pcscf.rtp
        self.assertGreaterEqual(len(packets), least)
        seq0, ts0, ssrc0 = struct.unpack('>HII', packets[0][2:12])
        step = (320 if wb else 160) * per
        for k, pkt in enumerate(packets):
            seq, ts, ssrc = struct.unpack('>HII', pkt[2:12])
            self.assertEqual((pkt[0], pkt[1], seq, ts, ssrc),
                             (0x80, self.pcscf.pt | (0x80 if k == 0 else 0), (seq0 + k) & 0xFFFF,
                              (ts0 + k * step) & 0xFFFFFFFF, ssrc0))
            want = [frames[(k * per + j) % len(frames)] for j in range(per)]
            want = [NO_DATA if (f[0] >> 3) & 15 in blocked else f for f in want]
            self.assertEqual(pkt[12:], fake_call.pack(want, wb, octet), 'packet %d' % k)
        return len(packets)

    def check_received(self, path, frames, wb, per, packets):
        """-r FILE: the storage format of what came back, byte for byte the file sent, again from
        its start for as long as the call lasted."""
        with open(path, 'rb') as f:
            got = f.read()
        head = b'#!AMR-WB\n' if wb else b'#!AMR\n'
        self.assertTrue(got.startswith(head))
        _, back = fake_call.storage_frames(got)
        self.assertGreaterEqual(len(back), (packets - 5) * per)
        self.assertLessEqual(len(back), packets * per)
        self.assertEqual(got, head + b''.join(frames[k % len(frames)] for k in range(len(back))))

    # --- the registration, kept ------------------------------------------------------------------
    def test_registration_kept_and_refreshed(self):
        out = self.run_tool('-l', '4', grant=4, grant_again=600000)
        self.assertEqual(self.stages(), ['initial', 'protected', 'refresh', 'deregister'])
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE'])
        self.assertEqual(self.answers(), [200])
        notify = self.pcscf.answers[0]
        self.assertEqual(notify.get('via'), ['SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bKnet1' % self.pcscf.port_ps,
                                             'SIP/2.0/UDP %s:5070;branch=z9hG4bKfar1' % fake_call.FAR])
        self.assertEqual((notify.one('cseq'), notify.one('call-id')), ('1 NOTIFY', self.pcscf.sub[0]))
        self.assertEqual(self.card.auth_results, ['ok'])
        ds = fake_ims.xfrm_read(self.xlog)
        self.assertEqual([d['type'] for d in ds], ['newsa'] * 4 + ['newpolicy'] * 4 + ['delpolicy'] * 4 + ['delsa'] * 4)
        self.assertEqual(ds[0]['lft'][5], 60 + 300 + 45 + 4 + 120)        # the SAs outlast the whole run
        self.check_policy()
        self.lines_in(out, 'IMSC options call=no length_s=4 wait_s=45 send_file=no receive_file=no',
                      'IMSC kept transport=tcp listen=udp_tcp proxies_given=1 expires=4',
                      'IMSC subscribe status=200 word=ok', 'IMSC answer stage=refresh status=200 word=ok',
                      'IMSC registered expires=600000 expires_from=contact contacts=1 associated_uris=0 rspauth=absent',
                      'IMSC refresh outcome=ok status=200 sas=kept',
                      'IMSC kept requests_received=1 answers_received=2 notify=1 register_again=1 ack_again=0',
                      'IMSC deregister outcome=ok', 'IMSC cleanup states_removed=4 policies_removed=4 remove_errors=0',
                      'IMSC RESULT rc=0 registered')
        self.assertRegex(out, r'IMSC notify event=reg state=active bytes=\d+ over=udp\n')
        self.assertRegex(out, r'IMSC send stage=refresh transport=tcp protected=yes sas=in_use bytes=\d+ cseq=3 expires=600000\n')

    def test_new_challenge_moves_to_new_sas(self):
        out = self.run_tool('-l', '4', grant=4, grant_again=600000, again='401', notify='tcp')
        self.assertEqual(self.stages(), ['initial', 'protected', 'refresh', 'reauth', 'deregister'])
        self.assertEqual(self.card.auth_results, ['ok', 'ok'])
        self.assertEqual(self.pcscf.sas_at_reauth, {'newsa': 8, 'newpolicy': 6, 'updpolicy': 2})
        ports = [p for _, _, p in self.pcscf.seen]
        self.assertEqual(ports[2], ports[1])                # the REGISTER inside the SAs in use
        self.assertNotEqual(ports[3], ports[1])             # the answer to the challenge: the new client port
        self.assertEqual(ports[4], ports[3])                # and so the de-REGISTER
        ds = fake_ims.xfrm_read(self.xlog)
        self.assertEqual([d['type'] for d in ds],
                         ['newsa'] * 4 + ['newpolicy'] * 4 + ['newsa'] * 4 + ['newpolicy', 'updpolicy'] * 2 +
                         ['delpolicy'] * 2 + ['delsa'] * 4 + ['delpolicy'] * 4 + ['delsa'] * 4)
        c, p, lo = self.pcscf.client, self.pcscf, fake_ims.LOOPBACK
        _, ck, ik, _, _ = milenage.Milenage(SET1['k'], SET1['opc']).f2345(SET2['rand'])
        plan = [(p.spi_ps, c['port-c'], p.port_ps), (p.spi_pc, c['port-s'], p.port_pc),
                (c['spi-c'], p.port_ps, c['port-c']), (c['spi-s'], p.port_pc, c['port-s'])]
        for sa, pol, (spi, sport, dport) in zip(ds[8:12], ds[12:16], plan):
            self.assertEqual((sa['spi'], sa['dst'], sa['src'], sa['auth'], sa['enc']),
                             (spi, lo, lo, ('hmac(sha1)', 160, 96, ik + bytes(4)), ('cbc(aes)', 128, ck)))
            self.assertEqual((pol['sel']['sport'], pol['sel']['dport'], pol['tmpl']['spi'], pol['tmpl']['reqid']),
                             (sport, dport, spi, sa['reqid']))
        self.assertEqual([d['spi'] for d in ds[18:22]], [d['spi'] for d in ds[0:4]])        # the old SAs go
        self.assertEqual([d['sel'] for d in ds[16:18]], [ds[4]['sel'], ds[6]['sel']])       # and their own policies
        self.assertEqual([d['spi'] for d in ds[26:30]], [d['spi'] for d in ds[8:12]])
        self.assertEqual([d['sel'] for d in ds[22:26]], [d['sel'] for d in ds[12:16]])
        self.assertEqual(p.accepted.count('protected'), 2)  # a new connection from the new port
        self.lines_in(out, 'IMSC answer stage=refresh status=401 word=unauthorized',
                      'IMSC cleanup of=old_sas states_removed=4 policies_removed=2 remove_errors=0',
                      'IMSC refresh outcome=ok status=200 sas=new', 'IMSC reconnect reason=new_sas outcome=connected',
                      'IMSC cleanup states_removed=8 policies_removed=6 remove_errors=0', 'IMSC RESULT rc=0 registered')
        self.assertRegex(out, r'IMSC notify event=reg state=active bytes=\d+ over=tcp\n')
        self.assertRegex(out, r'IMSC send stage=refresh transport=tcp protected=yes sas=new bytes=\d+ cseq=4 expires=600000\n')

    def test_requests_of_the_network_are_answered(self):
        out = self.run_tool('-l', '2', notify='tcp', probes=('OPTIONS', 'MESSAGE', 'PING', 'INVITE', 'BYE', 'INFO'))
        self.assertEqual(self.answers(), [200, 200, 405, 501, 486, 481, 481])
        options = self.pcscf.answers[1]
        self.assertEqual(options.one('allow'), 'INVITE,ACK,CANCEL,BYE,NOTIFY,UPDATE,OPTIONS,PRACK,INFO')
        self.assertRegex(options.one('to'), r'^<%s>;tag=[0-9a-f]{12}$' % re.escape(fake_ims.IMPU_ISIM))
        self.assertEqual(len(options.get('via')), 2)
        self.lines_in(out, 'IMSC request method=options answered=200 over=tcp',
                      'IMSC request method=not_allowed answered=405 over=tcp',
                      'IMSC request method=other answered=501 over=tcp', 'IMSC request method=invite answered=486 over=tcp',
                      'IMSC request method=bye answered=481 over=tcp', 'IMSC request method=info answered=481 over=tcp')

    def test_not_registered(self):
        out = self.call(rc=20, mode='forbidden')
        self.assertEqual(self.pcscf.log, [])
        self.lines_in(out, 'IMSC registration outcome=failed code=7 reason=rejected', 'IMSC RESULT rc=20 not_registered')
        self.check_policy()

    # --- calls -----------------------------------------------------------------------------------
    def test_call_octet_aligned_amr_wb(self):
        data = fake_call.make_file(True, [2] * 30 + [9, 15, 15, 9] + [0, 1, 2] * 4)
        _, frames = fake_call.storage_frames(data)
        back = os.path.join(self.dir, 'back.amr')
        out = self.call('-l', '2', '-s', self.file('speech.awb', data), '-r', back, '-A', 'Probe/1 (test)',
                        agent='Probe/1 (test)', dtmf=True)
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK', 'BYE'])
        self.assertEqual(self.stages(), ['initial', 'protected', 'deregister'])
        n = self.check_sent(frames, True, 1, least=60)
        self.assertLessEqual(n, 110)
        self.check_received(back, frames, True, 1, n)
        self.assertGreaterEqual(len(self.pcscf.rtcp), 1)
        last = self.pcscf.rtcp[-1]
        self.assertEqual((last[0] & 0xC0, last[1], last[4:8]), (0x80, 200, self.pcscf.rtp[0][8:12]))   # a sender report
        self.assertIn(bytes([0x81, 203, 0, 1]) + self.pcscf.rtp[0][8:12], last)                       # and BYE
        self.lines_in(out, 'IMSC send_file read=ok codec=amr-wb frames=46',
                      'IMSC sdp answer=ok codec=amr-wb payload_type=116 octet_align=1 mode_set=not_given ptime=20 '
                      'maxptime=120 telephone_event=119 rtcp=yes', 'IMSC bye status=200 word=ok',
                      'IMSC RESULT rc=0 ok')
        self.assertRegex(out, r'IMSC invite transport=tcp bytes=\d+ sdp_bytes=\d+ uri=tel global_number=yes proxies=2\n')
        self.assertRegex(out, r'IMSC call provisional=180 word=ringing ms=\d+ sdp=no reliable=no\n')
        self.assertRegex(out, r'IMSC call outcome=answered status=200 ms=\d+ sdp=yes ack_sent=yes\n')
        self.assertRegex(out, r'IMSC rtp sent=%d sent_kb=\d+ source=file file_loops=[12] blocked_by_mode_set=0 '
                              r'blocked_by_cmr=0 send_errors=0\n' % n)
        self.assertRegex(out, r'IMSC rtp received=\d+ lost=0 late=0 jitter_ms=\d+ first_packet_ms=\d+ '
                              r'payload_types=116,119,99 modes=0,1,2,9,15 cmr=none dtmf=1 other_payload_type=1 '
                              r'other_source=0 malformed=0 before_answer=0 frames_filled=0 rtcp_sent=\d rtcp_received=\d\n')

    def test_call_bandwidth_efficient_amr_two_frames_a_packet(self):
        data = fake_call.make_file(False, [7] * 20 + [8, 15] + [0, 2, 4, 7] * 3, seed=5)
        _, frames = fake_call.storage_frames(data)
        back = os.path.join(self.dir, 'back.amr')
        out = self.call('-l', '2', '-s', self.file('speech.amr', data), '-r', back, codec='nb', octet=0, ptime=40,
                        nb_only=True, mode_set=(0, 2, 4, 7))
        n = self.check_sent(frames, False, 0, per=2, least=30)
        self.check_received(back, frames, False, 2, n)
        self.lines_in(out, 'IMSC send_file read=ok codec=amr frames=34',
                      'IMSC sdp answer=ok codec=amr payload_type=117 octet_align=0 mode_set=0,2,4,7 ptime=40 maxptime=120 '
                      'telephone_event=120 rtcp=yes', 'IMSC RESULT rc=0 ok')
        self.assertRegex(out, r' payload_types=117 modes=0,2,4,7,8,15 cmr=none ')

    def test_call_bandwidth_efficient_amr_wb(self):
        data = fake_call.make_file(True, [0, 1, 2, 9, 15, 2, 2], seed=9)
        _, frames = fake_call.storage_frames(data)
        back = os.path.join(self.dir, 'back.awb')
        out = self.call('-l', '1', '-s', self.file('speech.awb', data), '-r', back, octet=0)
        n = self.check_sent(frames, True, 0, least=25)
        self.check_received(back, frames, True, 1, n)
        self.lines_in(out, 'IMSC sdp answer=ok codec=amr-wb payload_type=115 octet_align=0 mode_set=not_given ptime=20 '
                           'maxptime=120 telephone_event=119 rtcp=yes', 'IMSC RESULT rc=0 ok')

    def test_mode_set_and_codec_mode_request_are_honoured(self):
        # Mode 8 is not in the offered set 0,1,2: its frames leave as NO_DATA. The other side then asks for
        # mode 1 at most (CMR), so the frames of mode 2 leave as NO_DATA too once the first packet came back.
        data = fake_call.make_file(True, [8, 1, 0, 1], seed=3)
        _, frames = fake_call.storage_frames(data)
        out = self.call('-l', '1', '-s', self.file('speech.awb', data), cmr=1)
        self.check_sent(frames, True, 1, least=25, blocked=(8,))
        m = re.search(r'blocked_by_mode_set=(\d+) blocked_by_cmr=(\d+) ', out)
        self.assertGreater(int(m.group(1)), 5)
        self.assertEqual(int(m.group(2)), 0)
        self.assertRegex(out, r' modes=0,1,15 cmr=1 ')
        data = fake_call.make_file(True, [2, 1, 2, 0], seed=4)
        self.setUp()
        out = self.call('-l', '1', '-s', self.file('speech.awb', data), cmr=1)
        m = re.search(r'blocked_by_mode_set=(\d+) blocked_by_cmr=(\d+) ', out)
        self.assertEqual(int(m.group(1)), 0)
        self.assertGreater(int(m.group(2)), 10)
        _, frames = fake_call.storage_frames(data)
        types = [(fake_call.unpack(p[12:], True, 1)[1][0][0] >> 3) & 15 for p in self.pcscf.rtp]
        self.assertEqual(types[0], 2)                               # before any request came
        self.assertEqual(set(types[10:]), {0, 1, 15})

    def test_call_without_a_file_sends_comfort_noise(self):
        out = self.call('-l', '2')
        packets = self.pcscf.rtp
        self.assertTrue(10 <= len(packets) <= 15, len(packets))     # one SID frame every 160 ms
        ts = [struct.unpack('>I', p[4:8])[0] for p in packets]
        self.assertEqual({(b - a) & 0xFFFFFFFF for a, b in zip(ts, ts[1:])}, {8 * 320})
        for p in packets:
            self.assertEqual(fake_call.unpack(p[12:], True, 1), (15, [bytes([9 << 3 | 4, 0, 0, 0, 0, 0x10])]))
        self.assertRegex(out, r'IMSC rtp sent=%d sent_kb=0 source=comfort_noise ' % len(packets))
        self.assertRegex(out, r' modes=9 ')
        self.lines_in(out, 'IMSC RESULT rc=0 ok')

    def test_call_answered_without_rtp(self):
        out = self.call('-l', '1', rc=23, echo=False)
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK', 'BYE'])
        self.assertRegex(out, r'IMSC rtp received=0 lost=0 late=0 jitter_ms=0 first_packet_ms=none payload_types=none ')
        self.lines_in(out, 'IMSC RESULT rc=23 answered_no_rtp')

    def test_call_busy(self):
        out = self.call(rc=21, call='busy')
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK-refusal'])
        self.assertEqual(self.pcscf.rtp, [])
        self.lines_in(out, 'IMSC call_reason header=reason value=#;cause=17;text="User busy"',
                      'IMSC call_reason header=warning value=399 # "Busy, number #, try # later"',
                      'IMSC RESULT rc=21 call_rejected')
        self.assertRegex(out, r'IMSC call outcome=rejected status=486 word=busy_here ms=\d+\n')
        self.assertNotIn('IMSC rtp', out)

    def test_call_local_number_and_sip_uri(self):
        for args, target in ((), 'tel:%s;phone-context=%s' % (LOCAL, fake_ims.DOMAIN)), \
                            (('-S',), 'sip:%s;phone-context=%s%s%s;user=phone' % (LOCAL, fake_ims.DOMAIN, fake_call.AT,
                                                                                 fake_ims.DOMAIN)):
            self.setUp()
            out = self.call(*args, number=LOCAL, rc=21, call='busy', target=target)
            self.assertRegex(out, r'IMSC invite transport=tcp bytes=\d+ sdp_bytes=\d+ uri=%s global_number=no proxies=2\n'
                             % target[:3])

    def test_call_not_answered_is_cancelled(self):
        out = self.call('-w', '5', rc=22, call='ring')
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'CANCEL', 'ACK-refusal'])
        self.lines_in(out, 'IMSC cancel status=200 word=ok', 'IMSC RESULT rc=22 no_answer')
        self.assertRegex(out, r'IMSC cancel sent=yes after_ms=50\d\d\n')
        self.assertRegex(out, r'IMSC call outcome=no_answer status=487 word=request_terminated ms=\d+\n')

    def test_call_without_any_ringing_is_given_up(self):
        out = self.call('-w', '5', rc=22, call='silent')
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'CANCEL', 'ACK-refusal'])   # 100 came: CANCEL may go
        self.lines_in(out, 'IMSC RESULT rc=22 no_answer')

    def test_call_reliable_provisional_answer(self):
        out = self.call('-l', '1', call='prack')
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'PRACK', 'ACK', 'BYE'])
        self.assertEqual(self.pcscf.pracks, 1)
        self.assertGreaterEqual(len(self.pcscf.rtp), 5)
        self.lines_in(out, 'IMSC prack sent=yes', 'IMSC prack status=200 word=ok', 'IMSC RESULT rc=0 ok')
        self.assertRegex(out, r'IMSC call provisional=183 word=progress ms=\d+ sdp=yes reliable=yes\n')
        self.assertRegex(out, r'IMSC call provisional=183 word=progress ms=\d+ sdp=yes reliable=yes repeated=yes\n')
        self.assertRegex(out, r'IMSC call outcome=answered status=200 ms=\d+ sdp=no ack_sent=yes\n')
        self.assertEqual(out.count('IMSC sdp answer=ok'), 1)

    def test_call_ended_by_the_other_side(self):
        out = self.call('-l', '20', call='bye', bye_after=1.0)
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK'])
        self.assertEqual(self.answers(), [200, 200])                # to the NOTIFY and to the BYE
        bye = self.pcscf.answers[1]
        self.assertEqual((bye.one('cseq').split()[1], len(bye.get('via'))), ('BYE', 2))
        self.lines_in(out, 'IMSC request method=bye answered=200 over=udp',
                      'IMSC call_reason header=reason value=#;cause=16;text="normal";fc=#', 'IMSC RESULT rc=0 ok')
        self.assertRegex(out, r'IMSC call ended_by=other_side after_answer_ms=1\d\d\d\n')

    def test_call_timer_refreshed_by_update(self):
        out = self.call('-l', '5', timer=4)
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK', 'UPDATE', 'UPDATE', 'BYE'])
        self.lines_in(out, 'IMSC timer refresh=update status=200 word=ok', 'IMSC RESULT rc=0 ok')
        self.assertRegex(out, r'IMSC call outcome=answered status=200 ms=\d+ sdp=yes ack_sent=yes timer_s=4 '
                              r'refresher=this_side refresh_by=update\n')

    def test_call_timer_refreshed_by_invite(self):
        out = self.call('-l', '3', timer=4, allow_update=False)
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK', 'INVITE-inside', 'ACK', 'BYE'])
        self.lines_in(out, 'IMSC timer refresh=reinvite status=200', 'IMSC RESULT rc=0 ok')
        self.assertRegex(out, r' refresher=this_side refresh_by=reinvite\n')

    def test_call_repeated_200_is_acknowledged_again(self):
        out = self.call('-l', '1', call='repeat')
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK', 'ACK', 'BYE'])
        acks = [r.raw for r in self.pcscf.requests if r.first.startswith('ACK ')]
        self.assertEqual(acks[0], acks[1])
        self.assertRegex(out, r'IMSC kept requests_received=1 answers_received=\d+ notify=1 register_again=0 ack_again=1\n')

    def test_call_tcp_connection_closed_after_the_ack(self):
        out = self.call('-l', '1', close='after-ack')
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK', 'BYE'])
        self.assertEqual(self.pcscf.accepted.count('protected'), 2)   # the BYE and the de-REGISTER came on a new one
        self.assertGreaterEqual(len(self.pcscf.rtp), 5)                # RTP went on meanwhile
        self.lines_in(out, 'IMSC tcp closed_by=peer waiting_for_an_answer=0',
                      'IMSC reconnect reason=closed_by_peer outcome=connected', 'IMSC bye status=200 word=ok',
                      'IMSC RESULT rc=0 ok')

    def test_call_tcp_connection_closed_while_ringing(self):
        out = self.call('-l', '1', close='ringing')
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'INVITE-again', 'ACK', 'BYE'])
        self.lines_in(out, 'IMSC tcp closed_by=peer waiting_for_an_answer=1',
                      'IMSC reconnect reason=closed_by_peer outcome=connected', 'IMSC RESULT rc=0 ok')

    def test_call_over_udp(self):
        data = fake_call.make_file(True, [2] * 10)
        _, frames = fake_call.storage_frames(data)
        out = self.call('-T', 'udp', '-l', '3', '-s', self.file('speech.awb', data), call='bye', bye_after=1.0)
        self.assertEqual([t for _, t, _ in self.pcscf.seen], ['udp'] * 3)
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK'])
        self.assertEqual(self.answers(), [200, 200])
        self.check_sent(frames, True, 1, least=30)
        self.lines_in(out, 'IMSC kept transport=udp listen=udp proxies_given=1 expires=600000',
                      'IMSC request method=bye answered=200 over=udp', 'IMSC RESULT rc=0 ok')
        self.assertRegex(out, r'IMSC notify event=reg state=active bytes=\d+ over=udp\n')

    def test_signal_ends_the_call_and_the_registration(self):
        self.start(target='tel:' + NUMBER)
        p = subprocess.Popen(self.command('-c', self.file('number', NUMBER.encode()), '-l', '60'),
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            deadline = time.time() + 30
            while time.time() < deadline and len(self.pcscf.rtp) < 20:
                time.sleep(0.05)
            p.send_signal(signal.SIGTERM)
            out, err = p.communicate(timeout=30)
        finally:
            p.kill()
            self.stop()
        out = out.decode('ascii')
        self.check_output(p.returncode, out, err)
        self.assertEqual(p.returncode, 11, out)
        self.assertEqual(self.pcscf.errors, [], out)
        self.assertEqual(self.pcscf.log, ['SUBSCRIBE', 'INVITE', 'ACK', 'BYE'])
        self.assertEqual(self.stages(), ['initial', 'protected', 'deregister'])
        self.assertEqual([d['type'] for d in fake_ims.xfrm_read(self.xlog)],
                         ['newsa'] * 4 + ['newpolicy'] * 4 + ['delpolicy'] * 4 + ['delsa'] * 4)
        self.check_policy()
        self.lines_in(out, 'IMSC signal stopping=bye', 'IMSC bye status=200 word=ok', 'IMSC deregister outcome=ok',
                      'IMSC RESULT rc=11 interrupted')

    # --- refusals --------------------------------------------------------------------------------
    def test_files_unusable(self):
        for args in (['-c', self.file('number', b'12ab\n')], ['-c', self.file('n2', b'+\n')],
                     ['-c', os.path.join(self.dir, 'absent')], ['-s', self.file('speech', b'RIFF....')],
                     ['-s', self.file('empty.amr', b'#!AMR\n')]):
            out = self.run_tool(*args, rc=3)
            self.assertEqual(self.card.requests, [])
            self.lines_in(out, 'IMSC RESULT rc=3 setup_failed')
            self.setUp()

    def test_usage(self):
        bad = [[], ['-l', '0'], ['-l', '3601'], ['-w', '4'], ['-w', '181'], ['-c', 'relative'], ['-s', 'relative'],
               ['-r', 'relative'], ['-l'], ['-c'], ['-6'], ['-p', '[::1]'], ['-S', 'extra'], ['-t', '4'], ['-T', 'sctp'], ['-b', '9'], ['-b'],
               ['-j', '19'], ['-j', '401'], ['-f', 'relative'], ['-a', 'extra'], ['-n', '1']]
        for args in bad:
            p = subprocess.run([TOOL] + args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
            out = p.stdout.decode()
            self.assertEqual(p.returncode, 2, (args, out))
            self.check_output(2, out, p.stderr)

    # --- sound encoded and decoded by the program ---------------------------------------------
    def compare(self, kind, rate, got, seconds=4):
        """media_test compare: how much of the reference is found in what the program wrote."""
        ref = self.file('ref-%s-%d.wav' % (kind, rate), wav_bytes(sound(kind, rate, seconds), rate))
        p = subprocess.run([MEDIA, 'compare', ref, got], stdout=subprocess.PIPE, timeout=120)
        m = re.match(r'blocks=(\d+) good=(\d+) worst=([\d.-]+) median=([\d.-]+) got_ms=(\d+)\n', p.stdout.decode())
        self.assertTrue(m, p.stdout)
        return int(m.group(1)), int(m.group(2)), float(m.group(4)), int(m.group(5))

    def numbers(self, out, line):
        """The key=value pairs of the one output line that starts with line."""
        found = [x for x in out.splitlines() if x.startswith('IMSC ' + line)]
        self.assertEqual(len(found), 1, out)
        return {k: (int(v) if v.isdigit() else v) for k, v in (w.split('=', 1) for w in found[0].split()[2:])}

    def sent_types(self, wb, octet):
        """The frame types of every packet the called party received, the markers, the timestamps."""
        types, marks, ts = [], [], []
        for p in self.pcscf.rtp:
            self.assertEqual(p[0], 0x80)
            self.assertEqual(p[1] & 0x7F, self.pcscf.pt)
            cmr, frames = fake_call.unpack(p[12:], wb, octet)
            self.assertEqual(cmr, 15)
            types.append([(f[0] >> 3) & 15 for f in frames])
            for f in frames:
                self.assertEqual(f[0] & 4, 4)                    # the quality bit
            marks.append(p[1] >> 7)
            ts.append(struct.unpack('>I', p[4:8])[0])
        seq = [struct.unpack('>H', p[2:4])[0] for p in self.pcscf.rtp]
        self.assertEqual([(b - a) & 0xFFFF for a, b in zip(seq, seq[1:])], [1] * (len(seq) - 1))
        return types, marks, ts

    def test_wav_octet_aligned_amr_wb_with_dtx(self):
        back = os.path.join(self.dir, 'back.wav')
        out = self.call('-l', '5', '-s', self.file('speech.wav', wav_bytes(sound('speech', 48000, 2), 48000)), '-r', back)
        self.lines_in(out, 'IMSC options call=yes length_s=5 wait_s=45 send_file=yes receive_file=yes',
                      'IMSC send_file read=ok format=wav rate=48000 channels=1 ms=2000', 'IMSC RESULT rc=0 ok')
        types, marks, ts = self.sent_types(True, 1)
        # 12.65 kbit/s while the voice sounds; in each pause a SID frame, then one every 160 ms, nothing between.
        flat = [t[0] for t in types]
        self.assertEqual(set(flat), {2, 9})
        self.assertTrue(140 <= flat.count(2) <= 200, flat.count(2))
        self.assertTrue(8 <= flat.count(9) <= 30, flat.count(9))
        self.assertEqual({(b - a) % 320 for a, b in zip(ts, ts[1:])}, {0})
        gaps = [(b - a) & 0xFFFFFFFF for a, b in zip(ts, ts[1:])]
        self.assertGreaterEqual(gaps.count(8 * 320), 6)
        # The marker: the first packet, and where speech starts again after a pause.
        self.assertEqual(marks[0], 1)
        self.assertTrue(2 <= sum(marks) <= 4, marks)
        for k in range(1, len(marks)):
            if marks[k]:
                self.assertEqual((flat[k - 1], flat[k]), (9, 2))
        self.assertRegex(out, r'IMSC rtp sent=%d sent_kb=\d+ source=wav file_loops=[23] ' % len(types))
        enc = self.numbers(out, 'encoded')
        self.assertEqual((enc['modes'], enc['dtx'], enc['speech'], enc['sid']), (2, 'yes', flat.count(2), flat.count(9)))
        self.assertEqual(enc['frames'], enc['speech'] + enc['sid'] + enc['not_sent'])
        self.assertTrue(235 <= enc['frames'] <= 255, enc)
        dec = self.numbers(out, 'decoded')
        self.assertEqual((dec['depth_ms'], dec['late'], dec['repeated'], dec['restarted'], dec['bad_quality']), (60, 0, 0, 0, 0))
        self.assertGreater(dec['comfort_noise'], 40)
        self.assertGreaterEqual(dec['speech'], flat.count(2) - 10)
        self.assertLessEqual(dec['concealed'], 6)
        blocks, good, median, ms = self.compare('speech', 16000, back, 2)
        self.assertGreaterEqual(blocks, 4)
        self.assertGreaterEqual(good, blocks - 1)
        self.assertGreater(median, 0.9)
        self.assertTrue(4500 <= ms <= 5100, ms)
        with wave.open(back) as w:
            self.assertEqual((w.getframerate(), w.getnchannels(), w.getsampwidth()), (16000, 1, 2))
            self.assertEqual(w.getnframes() * 2 + 44, os.path.getsize(back))

    def test_wav_bandwidth_efficient_amr_wb_highest_mode_without_dtx(self):
        back = os.path.join(self.dir, 'back.WAV')
        out = self.call('-l', '3', '-n', '-b', '8', '-s', self.file('tone.wav', wav_bytes(sound('tone', 44100, 2), 44100)),
                        '-r', back, octet=0)
        types, marks, ts = self.sent_types(True, 0)
        self.assertEqual({t[0] for t in types}, {8})                 # the answer has no mode set: every mode may be sent
        self.assertEqual(sum(marks), 1)
        self.assertEqual({(b - a) & 0xFFFFFFFF for a, b in zip(ts, ts[1:])}, {320})
        self.assertEqual(self.numbers(out, 'encoded')['dtx'], 'no')
        self.lines_in(out, 'IMSC send_file read=ok format=wav rate=44100 channels=1 ms=2000', 'IMSC RESULT rc=0 ok')
        blocks, good, median, ms = self.compare('tone', 16000, back, 2)
        self.assertGreaterEqual(good, blocks - 1)
        self.assertGreater(median, 0.95)

    def test_wav_amr_two_frames_a_packet_mode_set_and_request(self):
        # The answer's set 0,2,4,7: 12.2 kbit/s (mode 7) until the other side asks for mode 2 at most.
        back = os.path.join(self.dir, 'back.wav')
        wav = self.file('speech.wav', wav_bytes(sound('speech', 16000), 16000, channels=2))
        out = self.call('-l', '5', '-s', wav, '-r', back, codec='nb', octet=0, ptime=40, mode_set=(0, 2, 4, 7), cmr=2)
        self.lines_in(out, 'IMSC send_file read=ok format=wav rate=16000 channels=2 ms=4000',
                      'IMSC sdp answer=ok codec=amr payload_type=117 octet_align=0 mode_set=0,2,4,7 ptime=40 maxptime=120 '
                      'telephone_event=120 rtcp=yes', 'IMSC RESULT rc=0 ok')
        types, marks, ts = self.sent_types(False, 0)
        self.assertEqual({len(t) for t in types}, {2})
        self.assertEqual(types[0], [7, 7])
        self.assertLessEqual({x for t in types[5:] for x in t}, {2, 8, 15})
        self.assertGreater(sum(t.count(2) for t in types), 100)
        self.assertEqual({(b - a) % 320 for a, b in zip(ts, ts[1:])}, {0})
        self.assertEqual(self.numbers(out, 'encoded')['modes'], '2,7')
        with wave.open(back) as w:
            self.assertEqual((w.getframerate(), w.getnchannels()), (8000, 1))
        blocks, good, median, ms = self.compare('speech', 8000, back)
        self.assertGreaterEqual(good, blocks - 3)
        self.assertGreater(median, 0.85)

    def test_wav_mode_limited_by_the_answer_and_by_the_option(self):
        data = wav_bytes(sound('tone', 8000, 1), 8000)
        self.call('-l', '1', '-n', '-s', self.file('tone.wav', data), mode_set=(0, 1))     # 12.65 kbit/s is not in the set
        self.assertEqual({t[0] for t in self.sent_types(True, 1)[0]}, {1})
        self.setUp()
        self.call('-l', '1', '-n', '-b', '0', '-s', self.file('tone.wav', data))
        self.assertEqual({t[0] for t in self.sent_types(True, 1)[0]}, {0})
        self.setUp()
        self.call('-l', '1', '-n', '-s', self.file('tone.wav', data))                      # no set, no option: 12.65 kbit/s
        self.assertEqual({t[0] for t in self.sent_types(True, 1)[0]}, {2})

    def test_wav_lost_and_reordered_packets(self):
        back = os.path.join(self.dir, 'back.wav')
        out = self.call('-l', '3', '-n', '-s', self.file('tone.wav', wav_bytes(sound('tone', 16000, 2), 16000)), '-r', back,
                        drop=(30, 31, 60), swap=(40, 80), octet=0)
        self.assertRegex(out, r'IMSC rtp received=\d+ lost=3 late=2 ')
        dec = self.numbers(out, 'decoded')
        self.assertEqual((dec['concealed'], dec['late'], dec['repeated']), (3, 0, 0))   # the two late ones were in time to play
        self.assertGreaterEqual(dec['speech'], 130)
        blocks, good, median, ms = self.compare('tone', 16000, back)
        self.assertGreaterEqual(good, blocks - 1)
        # -j: the depth. (media_test.c has the frame that comes after its turn.)
        self.setUp()
        out = self.call('-l', '2', '-n', '-j', '130', '-s', self.file('tone.wav', wav_bytes(sound('tone', 16000, 2), 16000)),
                        '-r', back)
        dec = self.numbers(out, 'decoded')
        self.assertEqual((dec['depth_ms'], dec['before_first'], dec['concealed']), (140, 7, 0))

    def test_wav_files_unusable(self):
        pcm = sound('tone', 8000, 1)
        bad = {'wav_not_16_bit': wav_bytes(pcm, 8000)[:34] + b'\x08\x00' + wav_bytes(pcm, 8000)[36:],
               'wav_rate': wav_bytes(pcm, 7000), 'wav_empty': wav_bytes(b'', 8000), 'wav_no_data': wav_bytes(pcm, 8000)[:36],
               'not_wav': b'RIFF\x00\x00\x00\x00AVI '}
        for why, data in bad.items():
            out = self.run_tool('-s', self.file('bad.wav', data), rc=3)
            self.lines_in(out, 'IMSC send_file read=unusable reason=' + why, 'IMSC RESULT rc=3 setup_failed')
            self.assertEqual(self.card.requests, [])
            self.setUp()

    # --- the microphone and the earpiece (-a), on the card ims-audio.h simulates -----------------
    CONTROLS = [('SLIMBUS_0_RX Audio Mixer MultiMedia1', 1, 0), ('RX1 MIX1 INP1', 2, 0), ('DAC1 Switch', 1, 0),
                ('EAR PA Gain', 1, 0), ('RX1 Digital Volume', 64, 3), ('SLIM_0_TX Channels', 0, 1), ('DEC3 MUX', 2, 0),
                ('SLIM TX7 MUX', 3, 0), ('ADC4 Volume', 2, 0), ('DEC3 Volume', 94, 0), ('MultiMedia1 Mixer SLIM_0_TX', 1, 0)]

    def settings(self, *lines, rate=16000, channels=1, mic='speech'):
        self.played = os.path.join(self.dir, 'played.raw')
        self.ctl_log = os.path.join(self.dir, 'controls.log')
        pcm = sound(mic, rate) if mic else b''
        if channels == 2:
            pcm = b''.join(pcm[i:i + 2] * 2 for i in range(0, len(pcm), 2))
        text = ['# test', '', 'host_playback_file=' + self.played, 'host_control_log=' + self.ctl_log,
                'host_capture_file=' + self.file('mic.raw', pcm)] + list(lines)
        return self.file('audio.conf', ('\n'.join(text) + '\n').encode())

    def played_wav(self, rate=16000, channels=1):
        with open(self.played, 'rb') as f:
            pcm = f.read()
        if channels == 2:
            self.assertEqual(pcm[0::4] + pcm[1::4], pcm[2::4] + pcm[3::4])     # both channels the same
            pcm = b''.join(pcm[i:i + 2] for i in range(0, len(pcm), 4))
        return self.file('played.wav', wav_bytes(pcm, rate))

    def control_log(self):
        with open(self.ctl_log) as f:
            return f.read().splitlines()

    def test_live_microphone_and_earpiece(self):
        out = self.call('-l', '5', '-a', '-f', self.settings())
        self.lines_in(out, 'IMSC audio settings=file',
                      'IMSC audio playback=ok capture=ok controls_set=11 controls_failed=0 playback_rate=16000 '
                      'capture_rate=16000 period_ms=20 periods=4',
                      'IMSC audio stopped=yes controls_restored=11 controls_not_restored=0 controls_rewritten=0',
                      'IMSC RESULT rc=0 ok')
        for n, (name, now, was) in enumerate(self.CONTROLS):
            self.lines_in(out, 'IMSC audio_control n=%d side=%s result=ok was=%d now=%d'
                          % (n + 1, 'playback' if n < 5 else 'capture', was, now))
        # Every control set in the order of the list before a stream is opened, and set back in the other order.
        self.assertEqual(self.control_log(), ['set %s=%d' % (name, now) for name, now, _ in self.CONTROLS] +
                         ['set %s=%d' % (name, was) for name, _, was in reversed(self.CONTROLS)])
        self.assertRegex(out, r'IMSC rtp sent=\d+ sent_kb=\d+ source=microphone ')
        types, marks, ts = self.sent_types(True, 1)
        flat = [t[0] for t in types]
        self.assertEqual(set(flat), {2, 9})
        self.assertTrue(130 <= flat.count(2) <= 200, flat.count(2))
        play = self.numbers(out, 'audio playback=ok frames')
        cap = self.numbers(out, 'audio capture=ok frames')
        self.assertTrue(70000 <= play['frames'] <= 82000, play)
        self.assertTrue(70000 <= cap['frames'] <= 82000, cap)
        self.assertLessEqual(play['underruns'] + cap['overruns'], 2)
        self.assertEqual((play['errors'], cap['errors'], cap['held_down']), (0, 0, 0))
        self.assertGreater(cap['peak'], 5000)
        self.assertGreater(play['peak'], 5000)
        # What the microphone took went to the other side and, sent back, to the earpiece.
        blocks, good, median, ms = self.compare('speech', 16000, self.played_wav())
        self.assertGreaterEqual(good, 5)
        self.assertGreater(median, 0.85)

    def pcm_socket(self, rate, codec):
        # pcm_socket: the sound goes to the Android side over a Unix socket, not to the card - the
        # header line first, then S16 mono 20 ms frames both ways; no control is touched.
        path = '/tmp/pcm-%d.sock' % os.getpid()       # short: a Unix socket path is limited to ~100 bytes
        if os.path.exists(path):
            os.unlink(path)
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(path)
        srv.listen(1)
        got = {'head': None, 'down': 0}
        frame = sound('speech', rate)[:rate // 50 * 2]     # 20 ms

        def peer():
            srv.settimeout(30)
            conn, _ = srv.accept()
            f = conn.makefile('rwb', buffering=0)
            got['head'] = f.readline().decode()
            for _ in range(60):
                f.write(frame)                      # what the microphone would give
                data = f.read(rate // 50 * 2)        # 20 ms of the other side
                if not data:
                    break
                got['down'] += len(data)
            conn.close()

        t = threading.Thread(target=peer, daemon=True)
        t.start()
        try:
            out = self.call('-l', '5', '-a', '-f', self.settings('pcm_socket=' + path, rate=rate), codec=codec)
        finally:
            t.join(5)
            srv.close()
            os.unlink(path)
        self.lines_in(out, 'IMSC audio pcm=connected rate=%d' % rate, 'IMSC RESULT rc=0 ok')
        self.assertEqual(got['head'], 'pcm rate=%d channels=1 frame_ms=20 format=s16le\n' % rate)
        self.assertGreater(got['down'], 0)
        self.assertGreater(self.numbers(out, 'audio capture=pcm frames')['frames'], 0)
        self.assertFalse(os.path.exists(self.ctl_log))          # the card was never opened

    def test_outgoing_preconditions(self):
        # The network asks for preconditions in its reliable 183: after the PRACK the caller sends
        # an UPDATE saying its local resources are there; the callee then alerts and answers.
        out = self.call('-l', '5', call='precond')
        self.assertRegex(out, r'IMSC preconditions update=sent bytes=\d+\n')
        self.lines_in(out, 'IMSC preconditions status=200 word=ok', 'IMSC preconditions update=ok',
                      'IMSC RESULT rc=0 ok')
        self.assertEqual(self.pcscf.updates, 1)          # the precondition one only: no timer refresh

    def test_pcm_socket_instead_of_the_card(self):
        self.pcm_socket(16000, 'wb')

    def test_pcm_socket_narrowband(self):
        self.pcm_socket(8000, 'nb')

    def test_live_48_khz_two_channels_and_a_control_changed_by_another_program(self):
        conf = self.settings('playback_rate=48000', 'capture_rate=48000', 'playback_channels=2', 'capture_channels=2',
                             'periods=2', 'host_reset_at=60', 'echo_guard=yes', rate=48000, channels=2)
        out = self.call('-l', '4', '-a', '-f', conf, '-r', os.path.join(self.dir, 'back.wav'))
        self.lines_in(out, 'IMSC audio playback=ok capture=ok controls_set=11 controls_failed=0 playback_rate=48000 '
                           'capture_rate=48000 period_ms=20 periods=2',
                      'IMSC audio stopped=yes controls_restored=11 controls_not_restored=0 controls_rewritten=1')
        log = self.control_log()
        k = log.index('reset SLIMBUS_0_RX Audio Mixer MultiMedia1=0')
        self.assertEqual(log[k + 1], 'set SLIMBUS_0_RX Audio Mixer MultiMedia1=1')          # within a second
        self.assertGreater(self.numbers(out, 'audio capture=ok frames')['held_down'], 50)   # echo_guard
        blocks, good, median, ms = self.compare('speech', 48000, self.played_wav(48000, 2))
        self.assertGreaterEqual(good, 3)
        blocks, good, median, ms = self.compare('speech', 16000, os.path.join(self.dir, 'back.wav'))   # -r at the same time
        self.assertGreaterEqual(good, 3)

    def test_live_stream_busy_underrun_and_file_instead_of_microphone(self):
        # The capture stream is held by another program: the call goes on, silence is sent, the earpiece works.
        out = self.call('-l', '2', '-a', '-f', self.settings('host_busy=capture', 'host_underrun_at=40', 'restore=no'))
        self.lines_in(out, 'IMSC audio playback=ok capture=busy controls_set=11 controls_failed=0 playback_rate=16000 '
                           'capture_rate=16000 period_ms=20 periods=4',
                      'IMSC audio stopped=yes controls_restored=0 controls_not_restored=11 controls_rewritten=0',
                      'IMSC audio_error stream=capture errno=16', 'IMSC RESULT rc=0 ok')
        self.assertEqual(len(self.control_log()), 11)                                  # restore=no
        self.assertGreaterEqual(self.numbers(out, 'audio playback=ok frames')['underruns'], 1)
        self.assertLessEqual(self.numbers(out, 'encoded')['speech'], 8)                 # the encoder's first frames
        # Both busy: nothing is opened, the controls are still set back.
        self.setUp()
        conf = self.settings('host_busy=playback', 'capture=no')
        out = self.call('-l', '1', '-a', '-f', conf)
        self.lines_in(out, 'IMSC audio playback=busy capture=off controls_set=5 controls_failed=0 playback_rate=16000 '
                           'capture_rate=16000 period_ms=20 periods=4',
                      'IMSC audio stopped=yes controls_restored=5 controls_not_restored=0 controls_rewritten=0')
        # -a with -s: the file is sent, the microphone and its controls are not touched, the earpiece plays.
        self.setUp()
        wav = self.file('tone.wav', wav_bytes(sound('tone', 16000, 2), 16000))
        out = self.call('-l', '3', '-n', '-a', '-f', self.settings(mic=None), '-s', wav)
        self.lines_in(out, 'IMSC audio playback=ok capture=off controls_set=5 controls_failed=0 playback_rate=16000 '
                           'capture_rate=16000 period_ms=20 periods=4')
        self.assertEqual(len(self.control_log()), 10)
        blocks, good, median, ms = self.compare('tone', 16000, self.played_wav())
        self.assertGreaterEqual(good, blocks - 1)

    def test_live_controls_of_the_settings_file(self):
        # A list of the file's own replaces the built-in one; what cannot be set is reported and the rest is set.
        conf = self.settings('playback_control=DAC1 Switch=1', 'playback_control=EAR PA Gain=POS_9_DB',
                             'playback_control=No Such Control=1', 'capture_control=ADC4 Volume=7',
                             'capture_control=DEC3 MUX=ADC4')
        out = self.call('-l', '1', '-a', '-f', conf)
        self.lines_in(out, 'IMSC audio_control n=1 side=playback result=ok was=0 now=1',
                      'IMSC audio_control n=2 side=playback result=no_such_item',
                      'IMSC audio_control n=3 side=playback result=not_found',
                      'IMSC audio_control n=4 side=capture result=value_not_allowed',
                      'IMSC audio_control n=5 side=capture result=ok was=0 now=2',
                      'IMSC audio stopped=yes controls_restored=2 controls_not_restored=0 controls_rewritten=0')
        self.assertEqual(self.control_log(), ['set DAC1 Switch=1', 'set DEC3 MUX=2', 'set DEC3 MUX=0', 'set DAC1 Switch=0'])
        self.setUp()
        out = self.call('-l', '1', '-a', '-f', self.settings('playback_control=none'))
        self.lines_in(out, 'IMSC audio playback=ok capture=ok controls_set=0 controls_failed=0 playback_rate=16000 '
                           'capture_rate=16000 period_ms=20 periods=4')
        self.assertFalse(os.path.exists(self.ctl_log) and self.control_log())

    def test_live_settings_unusable(self):
        cases = [(['card=32'], 6), (['periods=1'], 6), (['colour=blue'], 6), (['playback=perhaps'], 6),
                 (['playback_control=NoValue'], 6), (['card=0', 'capture_rate=44100', 'period_ms=15'], 9),
                 (['playback_control=%s=1' % ('x' * 44)], 6)]
        for lines, at in cases:
            out = self.run_tool('-a', '-f', self.settings(*lines), rc=3)
            self.lines_in(out, 'IMSC audio settings=unusable line=%d' % at, 'IMSC RESULT rc=3 setup_failed')
            self.assertEqual(self.card.requests, [])
            self.setUp()
        out = self.run_tool('-a', '-f', os.path.join(self.dir, 'absent'), rc=3)
        self.lines_in(out, 'IMSC audio settings=unusable', 'IMSC RESULT rc=3 setup_failed')
        self.setUp()
        out = self.run_tool('-f', self.settings(), rc=3)                    # -f without -a
        self.lines_in(out, 'IMSC audio settings=file', 'IMSC RESULT rc=3 setup_failed')

    # --- the second writing of RFC 4867 used above ----------------------------------------------
    def test_payload_formats_of_the_test_itself(self):
        for wb, types in ((True, [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 14, 15]), (False, [0, 1, 2, 3, 4, 5, 6, 7, 8, 15])):
            _, frames = fake_call.storage_frames(fake_call.make_file(wb, types))
            for octet in (0, 1):
                for per in (1, 3):
                    for k in range(0, len(frames) - per + 1):
                        payload = fake_call.pack(frames[k:k + per], wb, octet, cmr=3)
                        self.assertEqual(fake_call.unpack(payload, wb, octet), (3, frames[k:k + per]))
        # RFC 4867 4.3.1: bandwidth-efficient, one AMR frame of 6.7 kbit/s (134 bits): 4 + 6 + 134 bits, 18 octets
        _, frames = fake_call.storage_frames(fake_call.make_file(False, [3]))
        self.assertEqual(len(fake_call.pack(frames, False, 0)), 18)
        self.assertEqual(fake_call.pack(frames, False, 0)[0], 0xF0 | 3 >> 1)
        # 4.4.1: octet-aligned, the same frame: CMR octet, ToC octet, 17 octets
        self.assertEqual(fake_call.pack(frames, False, 1)[:2], bytes([0xF0, 3 << 3 | 4]))
        self.assertEqual(len(fake_call.pack(frames, False, 1)), 19)


def main():
    global TOOL, MEDIA
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    work = os.path.abspath(sys.argv.pop(1))
    test_ims_reg.WORK = os.path.join(work, 'call')
    os.makedirs(test_ims_reg.WORK, exist_ok=True)
    TOOL = os.path.join(work, 'ims-call-host')
    cc = os.environ.get('CC', 'cc')
    codecs = os.path.join(work, 'codecs')                     # the speech codecs of third_party/, for the computer
    subprocess.run(['sh', os.path.join(TOP, 'codecs.sh'), TOP, codecs, cc, '-O2'], check=True)
    objects = sorted(os.path.join(codecs, n) for n in os.listdir(codecs) if n.endswith('.o'))
    flags = [cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-DIMS_REG_HOST']
    subprocess.run(flags + ['-o', TOOL, os.path.join(TOP, 'ims-call.c')] + objects + ['-lm'], check=True)
    MEDIA = os.path.join(work, 'media_test')
    subprocess.run(flags + ['-o', MEDIA, os.path.join(HERE, 'media_test.c')] + objects + ['-lm'], check=True)
    unittest.main(verbosity=2)


if __name__ == '__main__':
    main()
