# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""The other side of imsd's host test: fake_call.py's P-CSCF and called party, which here also
takes a registration made again from the start (new ports, new SAs), can end the registration
(NOTIFY "terminated", 403 to a REGISTER inside the SAs), takes more than one call, and is the
caller of calls to the phone: INVITE over UDP or TCP with or without the QoS preconditions of
RFC 3312, PRACK, UPDATE, ACK, CANCEL, BYE, the INVITE sent again. Never copied to a phone.
"""

import queue
import re
import struct

import fake_call
import fake_ims
from fake_call import AT, FAR, RT
from fake_ims import LOOPBACK, fake_modem, params

CALLER = fake_modem.planted(8, 10)                    # the number that calls the phone, made at run time
CALLER_CONTACT = 'sip:caller%s%s:5064' % (AT, FAR)


def qos(kind, state, strength='mandatory'):
    """The precondition lines of a caller's offer. kind: 'segmented' or 'e2e'; state: what the
    caller's own resources are ('none' or 'sendrecv')."""
    if kind == 'e2e':
        return ['a=curr:qos e2e ' + state, 'a=des:qos %s e2e sendrecv' % strength]
    return ['a=curr:qos local ' + state, 'a=curr:qos remote none', 'a=des:qos %s local sendrecv' % strength,
            'a=des:qos optional remote sendrecv']


class DaemonNet(fake_call.CallNet):
    """rtcp: False sends no RTCP back. Everything the test asks of this side while it runs goes
    through do(function), which runs it in this side's thread."""

    privacy = None

    def __init__(self, *args, rtcp=True, **kw):
        super().__init__(*args, **kw)
        self.rtcp_back = rtcp
        self.jobs = queue.Queue()
        self.initials = 0
        self.holds = []              # the direction lines of the INVITEs inside a call
        self.mt = None               # the call to the phone: a dict
        self.mt_serial = 0
        self.rr_mt = ['<sip:edge%s%s:%d;lr;pcscf1>' % (AT, LOOPBACK, self.port_ps), '<sip:mid%s%s:5070;lr>' % (AT, FAR)]

    def do(self, function):
        self.jobs.put(function)

    def tick(self):
        while True:
            try:
                self.jobs.get_nowait()()
            except queue.Empty:
                break
        super().tick()

    # --- the registration, made again ---------------------------------------------------------
    def handle(self, req, where, transport, src_port, send):
        if (req.first.startswith('REGISTER ') and where == 'unprotected' and self.client is not None and
                req.one('expires') != '0' and 'auts' not in req.one('authorization')):
            if self.down is not None and self.down in self.conns:
                self.close_tcp(self.down)
            self.client, self.registered, self.pending, self.nc, self.sub = None, False, False, 1, None
            self.sas_at_protected = self.down = None
            self.spi_pc += 0x100
            self.spi_ps += 0x100
            self.new_call()
        if req.first.startswith('REGISTER ') and where == 'unprotected' and req.one('expires') != '0':
            self.initials += 'auts' not in req.one('authorization')
        return super().handle(req, where, transport, src_port, send)

    def register_again(self, req, transport, src_port, send):
        if self.again == '403' and req.one('expires') != '0':
            self.seen.append(('refused', transport, src_port))
            self.nc += 1
            return send(self.reply(req, 403, 'Forbidden'))
        return super().register_again(req, transport, src_port, send)

    def end_registration(self):
        """NOTIFY of the reg event: the registration is terminated."""
        call_id, tag, contact = self.sub
        body = ('<?xml version="1.0"?>\n<reginfo xmlns="urn:ietf:params:xml:ns:reginfo" version="1" state="full">\n'
                '<registration aor="%s" id="a7" state="terminated">\n<contact id="c1" state="terminated" '
                'event="deactivated"><uri>%s</uri></contact>\n</registration>\n</reginfo>\n' % (self.impu, contact)).encode()
        self.to_phone(self.request('NOTIFY', contact, call_id, '<%s>;tag=subnet' % self.impu,
                                   '<%s>;tag=%s' % (self.impu, tag),
                                   ['Event: reg', 'Subscription-State: terminated;reason=deactivated',
                                    'Contact: <sip:%s:5070>' % FAR, 'Content-Type: application/reginfo+xml'], body),
                      self.notify_over)

    # --- more than one call from the phone ----------------------------------------------------
    def new_call(self):
        self.invite = self.inv_send = self.inv_conn = None
        self.mt = None
        self.from_uri = None
        self.__dict__.pop('reinvite', None)

    def on_invite(self, req, send):
        if ';tag=' not in req.one('to'):
            return super().on_invite(req, send)
        self.log[-1] = 'INVITE-inside'               # hold and resume: this side's direction is the other one
        self.in_dialog(req, 'INVITE inside the call')
        self.reinvite = req
        lines = req.body.decode().split('\r\n')
        way = [x for x in lines if x in ('a=sendrecv', 'a=sendonly', 'a=recvonly', 'a=inactive')]
        self.check(len(way) == 1 and len([x for x in lines if x.startswith('a=rtpmap:')]) == 2,
                   'INVITE inside the call: one direction, the agreed codec and the telephone-event')
        self.holds.append(way[0] if way else '')
        back = {'a=sendonly': 'a=recvonly', 'a=recvonly': 'a=sendonly'}.get(self.holds[-1], self.holds[-1] or 'a=sendrecv')
        if self.call == 'refuse-hold':
            return send(self.reply(req, 488, 'Not Acceptable Here'))
        answer = self.sdp_answer().replace(b'a=sendrecv', back.encode())
        if self.mt is not None:                      # the caller's answer: its own Contact, the proxies as recorded
            pt = (self.pt, self.dtmf_pt)
            answer = self.offer(way=back)
            self.pt, self.dtmf_pt = pt
            lines = ['Contact: <%s>' % CALLER_CONTACT] + ['Record-%s: %s' % (RT, r) for r in self.rr_mt]
            return send(self.reply(req, 200, 'OK', lines + ['Content-Type: application/sdp'], answer, tag='caller1'))
        send(self.reply(req, 200, 'OK', self.answer_lines(), answer))

    def in_dialog(self, req, what):
        if self.mt is None:
            return super().in_dialog(req, what)
        self.check(req.first.split(' ')[1] == CALLER_CONTACT, what + ': Request-URI is not the caller\'s Contact')
        self.check(req.get(RT.lower()) == self.rr_mt, what + ': the proxies are not the recorded ones, in order')
        self.check(req.one('to') == self.mt['from'], what + ': To')
        self.check(req.one('from') == '<%s>;tag=%s' % (self.impu, self.mt.get('tag')), what + ': From')
        self.check(req.one('call-id') == self.mt['call_id'], what + ': Call-ID')

    def on_ack(self, req, send):
        if self.mt is not None:
            return self.in_dialog(req, 'ACK')
        if self.invite is not None:
            return super().on_ack(req, send)
        self.check(False, 'ACK without a call')

    def on_rtcp(self, s):
        if self.rtcp_back:
            return super().on_rtcp(s)
        self.rtcp.append(s.recvfrom(4096)[0])

    # --- a call to the phone ------------------------------------------------------------------
    def offer(self, more=(), wb=True, way='a=sendrecv'):
        """The caller's offer: AMR-WB and AMR, both payload formats, as a network sends it."""
        lines = ['v=0', 'o=- 7 7 IN IP4 ' + LOOPBACK, 's=-', 'c=IN IP4 ' + LOOPBACK, 't=0 0',
                 'm=audio %d RTP/AVP %s97 98 100' % (self.media.getsockname()[1], '104 110 102 ' if wb else ''),
                 'b=AS:41', 'b=RS:0', 'b=RR:2500']
        if wb:
            lines += ['a=rtpmap:104 AMR-WB/16000', 'a=fmtp:104 mode-change-capability=2;max-red=0',
                      'a=rtpmap:110 AMR-WB/16000', 'a=fmtp:110 octet-align=1;mode-change-capability=2;max-red=0',
                      'a=rtpmap:102 telephone-event/16000', 'a=fmtp:102 0-15']
        lines += ['a=rtpmap:97 AMR/8000', 'a=fmtp:97 mode-change-capability=2;max-red=0',
                  'a=rtpmap:98 AMR/8000', 'a=fmtp:98 octet-align=1;mode-change-capability=2;max-red=0',
                  'a=rtpmap:100 telephone-event/8000', 'a=fmtp:100 0-15', 'a=ptime:20', 'a=maxptime:240', way]
        self.pt, self.dtmf_pt = (104, 102) if wb else (97, 100)
        return ('\r\n'.join(lines + list(more)) + '\r\n').encode()

    def mt_request(self, method, cseq=None, extra=(), body=b'', branch=None, in_dialog=True):
        m = self.mt
        if cseq is None:
            m['cseq'] += 1
            cseq = m['cseq']
        self.mt_serial += 1
        to = '<%s>' % self.impu + (';tag=' + m['tag'] if in_dialog and m.get('tag') else '')
        lines = ['%s %s SIP/2.0' % (method, m['uri']),
                 'Via: SIP/2.0/%s %s:%d;branch=%s' % (m['over'].upper(), LOOPBACK, self.port_ps,
                                                      branch or 'z9hG4bKmt%d' % self.mt_serial),
                 'Via: SIP/2.0/UDP %s:5070;branch=z9hG4bKfar%d' % (FAR, self.mt_serial),
                 'Max-Forwards: 66', 'From: ' + m['from'], 'To: ' + to, 'Call-ID: ' + m['call_id'],
                 'CSeq: %d %s' % (cseq, method)] + list(extra)
        if body:
            lines.append('Content-Type: application/sdp')
        lines.append('Content-Length: %d' % len(body))
        raw = ('\r\n'.join(lines) + '\r\n\r\n').encode() + body
        self.to_phone(raw, m['over'])
        return raw

    def mt_invite(self, over='udp', body=None, extra=(), identity='asserted', call_id=None,
                  supported='100rel,precondition,timer'):
        """INVITE to the phone's registered contact. identity: 'asserted' (P-Asserted-Identity with a
        tel and a sip URI), 'from' (the number in From only), 'hidden' (Privacy: id, an anonymous From)."""
        number = '+' + CALLER
        frm = '<sip:%s%s%s;user=phone>;tag=caller1' % (number, AT, fake_ims.DOMAIN)
        more = ['Contact: <%s>' % CALLER_CONTACT] + ['Record-%s: %s' % (RT, r) for r in self.rr_mt]
        if identity == 'asserted':
            more += ['P-Asserted-Identity: "Caller" <sip:%s%s%s;user=phone>, <tel:%s>' % (number, AT, fake_ims.DOMAIN, number)]
        if identity == 'hidden':
            frm = '"Anonymous" <sip:anonymous%sanonymous.invalid>;tag=caller1' % AT
            more += ['Privacy: id', 'P-Asserted-Identity: <tel:%s>' % number]
        more += ['Allow: INVITE,ACK,CANCEL,BYE,UPDATE,PRACK', 'Supported: ' + supported,
                 'Accept-Contact: *;' + fake_call.ICSI]
        self.mt_serial += 1
        self.mt = {'uri': self.sub[2], 'over': over, 'from': frm, 'cseq': 20, 'answers': len(self.answers),
                   'call_id': call_id or 'mt-%d-%s' % (self.mt_serial, FAR), 'branch': 'z9hG4bKinv%d' % self.mt_serial}
        self.mt['raw'] = self.mt_request('INVITE', 20, more + list(extra), self.offer() if body is None else body,
                                         self.mt['branch'], in_dialog=False)

    def mt_again(self):
        self.to_phone(self.mt['raw'], self.mt['over'])

    def mt_answers(self):
        """(status, the answer) of every answer of the phone to the INVITE and what followed it."""
        out = []
        for a in self.answers[self.mt['answers']:]:
            if a.one('call-id') == self.mt['call_id']:
                out.append((int(a.first.split()[1]), a.one('cseq').split()[1], a))
        return out

    def mt_learn(self):
        """The phone's tag, from its first answer that has one."""
        for code, method, a in self.mt_answers():
            tag = params(a.one('to')).get('tag')
            if method == 'INVITE' and code > 100 and tag:
                self.mt['tag'] = tag
                return a
        return None

    def mt_prack(self, body=b''):
        answer = [a for code, method, a in self.mt_answers() if method == 'INVITE' and a.get('rseq')][-1]
        self.mt_learn()
        self.mt_request('PRACK', extra=['RAck: %s 20 INVITE' % answer.one('rseq')], body=body)

    def mt_update(self, body):
        self.mt_learn()
        self.mt_request('UPDATE', extra=['Contact: <%s>' % CALLER_CONTACT], body=body)

    def mt_ack(self):
        self.mt_learn()
        refused = [code for code, method, _ in self.mt_answers() if method == 'INVITE' and code >= 300]
        self.mt_request('ACK', 20, branch=self.mt['branch'] if refused else None)

    def mt_cancel(self):
        self.mt_request('CANCEL', 20, branch=self.mt['branch'], in_dialog=False)

    def mt_bye(self):
        self.mt_learn()
        self.mt_request('BYE', extra=['Reason: Q.850;cause=16;text="normal"'])

    def mt_hold(self, way):
        self.mt_learn()
        self.mt_request('INVITE', extra=['Contact: <%s>' % CALLER_CONTACT], body=self.offer(way=way))

    def events(self):
        """(event code, end bit, duration) of each telephone-event packet the phone sent."""
        return [(p[12], p[13] >> 7, struct.unpack('>H', p[14:16])[0]) for p in self.rtp
                if len(p) == 16 and p[1] & 0x7F == self.dtmf_pt]

    def sound_packets(self):
        return [p for p in self.rtp if p[1] & 0x7F == self.pt]


def sdp_of(answer):
    return [x for x in answer.body.decode().split('\r\n') if x]


def chosen(answer):
    """(codec name, octet-align) of the one codec of an SDP answer."""
    lines = sdp_of(answer)
    m = re.match(r'm=audio \d+ RTP/AVP (\d+)', [x for x in lines if x.startswith('m=')][0])
    pt = m.group(1)
    name = [x for x in lines if x.startswith('a=rtpmap:%s ' % pt)][0].split(' ')[1]
    fmtp = [x for x in lines if x.startswith('a=fmtp:%s ' % pt)]
    return name, 1 if fmtp and 'octet-align=1' in fmtp[0] else 0
