# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""The other side of ims-call's host test: fake_ims.py's P-CSCF, which here also keeps the
registration (REGISTER again: 200, or a new challenge and new SAs), takes the reg event
subscription and sends NOTIFY, and is the called party of one call (100, 18x, PRACK, 200, ACK,
UPDATE, BYE, CANCEL) with an RTP port that sends back what it receives. Never copied to a phone.

Also here: the AMR and AMR-WB storage format and the two RTP payload formats of RFC 4867, written
a second time (in Python, on bit strings) so that the tests do not compare ims-call with itself.
"""

import re
import socket
import struct
import time

import fake_ims
from fake_ims import DOMAIN, LOOPBACK, SET1, SET2, params

AT = '@'
RT = 'Ro' + 'ute'                     # the header field that lists a request's proxies
SE = 'Sess' + 'ion-Expires'           # the header field of RFC 4028
ICSI = '+g.3gpp.icsi-ref="urn%3Aurn-7%3A3gpp-service.ims.icsi.mmtel"'
FAR = '192.0.2.7'                     # an address of the documentation range, for nodes that do not exist
CALLEE = 'sip:callee%s%s:5062' % (AT, FAR)
ALLOWED = ('INVITE', 'BYE', 'CANCEL', 'ACK', 'PRACK', 'UPDATE', 'INFO', 'REFER', 'NOTIFY', 'MESSAGE', 'OPTIONS')

NB_BITS = [95, 103, 118, 134, 148, 159, 204, 244, 39] + [0] * 7
WB_BITS = [132, 177, 253, 285, 317, 365, 397, 461, 477, 40] + [0] * 6


def frame_bytes(wb, ft):
    return ((WB_BITS if wb else NB_BITS)[ft] + 7) // 8


def storage_frames(data):
    """(wb, frames) of a storage-format file; each frame is its header octet and its data."""
    wb = data.startswith(b'#!AMR-WB\n')
    if not wb and not data.startswith(b'#!AMR\n'):
        raise AssertionError('not a storage-format file')
    i, frames = (9 if wb else 6), []
    while i < len(data):
        n = 1 + frame_bytes(wb, (data[i] >> 3) & 15)
        if i + n > len(data):
            raise AssertionError('a frame cut short')
        frames.append(data[i:i + n])
        i += n
    return wb, frames


def make_file(wb, types, seed=1):
    """A storage-format file with one frame per entry of types, its data made from seed, the bits
    after a frame's last one zero."""
    out = b'#!AMR-WB\n' if wb else b'#!AMR\n'
    for k, ft in enumerate(types):
        bits = (WB_BITS if wb else NB_BITS)[ft]
        data = bytearray((seed * 37 + k * 11 + j * 7 + 1) & 0xFF for j in range((bits + 7) // 8))
        if bits % 8:
            data[-1] &= 0xFF00 >> (bits % 8) & 0xFF
        out += bytes([ft << 3 | 4]) + bytes(data)
    return out


def pack(frames, wb, octet, cmr=15):
    """One RTP payload (RFC 4867 4.3 bandwidth-efficient, 4.4 octet-aligned) from storage frames."""
    if octet:
        toc = bytes((0x80 if k + 1 < len(frames) else 0) | (f[0] & 0x7C) for k, f in enumerate(frames))
        return bytes([cmr << 4]) + toc + b''.join(f[1:] for f in frames)
    bits = format(cmr, '04b')
    for k, f in enumerate(frames):
        bits += ('1' if k + 1 < len(frames) else '0') + format((f[0] >> 3) & 15, '04b') + str((f[0] >> 2) & 1)
    for f in frames:
        bits += ''.join(format(b, '08b') for b in f[1:])[:(WB_BITS if wb else NB_BITS)[(f[0] >> 3) & 15]]
    bits += '0' * (-len(bits) % 8)
    return int(bits, 2).to_bytes(len(bits) // 8, 'big')


def unpack(payload, wb, octet):
    """(cmr, storage frames) of one RTP payload."""
    table = WB_BITS if wb else NB_BITS
    if octet:
        cmr, i, toc = payload[0] >> 4, 1, []
        while True:
            toc.append(payload[i])
            i += 1
            if not toc[-1] & 0x80:
                break
        frames = []
        for t in toc:
            n = (table[(t >> 3) & 15] + 7) // 8
            frames.append(bytes([t & 0x7C]) + payload[i:i + n])
            i += n
        return cmr, frames
    bits = ''.join(format(b, '08b') for b in payload)
    cmr, i, toc = int(bits[:4], 2), 4, []
    while True:
        toc.append((int(bits[i + 1:i + 5], 2), int(bits[i + 5])))
        more = bits[i] == '1'
        i += 6
        if not more:
            break
    frames = []
    for ft, q in toc:
        n = table[ft]
        chunk = bits[i:i + n] + '0' * (-n % 8)
        frames.append(bytes([ft << 3 | q << 2]) + (int(chunk, 2).to_bytes(len(chunk) // 8, 'big') if n else b''))
        i += n
    return cmr, frames


QOS_OFFER = ['a=curr:qos local none', 'a=curr:qos remote none', 'a=des:qos mandatory local sendrecv',
             'a=des:qos mandatory remote sendrecv', 'a=conf:qos remote sendrecv']
QOS_ANSWER = b'a=curr:qos local none\r\na=curr:qos remote none\r\na=des:qos mandatory local sendrecv\r\n' \
             b'a=des:qos mandatory remote sendrecv\r\n'
QOS_READY = b'a=curr:qos remote sendrecv\r\n'


def offer_lines(nb_only=False):
    """The media lines ims-call's offer must have, in order (after its c= and t= lines)."""
    wb = ['a=rtpmap:115 AMR-WB/16000', 'a=fmtp:115 octet-align=0; mode-change-capability=2; mode-set=0,1,2',
          'a=rtpmap:116 AMR-WB/16000', 'a=fmtp:116 octet-align=1; mode-change-capability=2; mode-set=0,1,2']
    nb = ['a=rtpmap:117 AMR/8000', 'a=fmtp:117 octet-align=0; mode-change-capability=2; mode-set=0,2,4,7',
          'a=rtpmap:118 AMR/8000', 'a=fmtp:118 octet-align=1; mode-change-capability=2; mode-set=0,2,4,7']
    common = ['b=AS:49', 'b=RS:0', 'b=RR:0', 'a=sendrecv', 'a=ptime:20', 'a=maxptime:240']
    if nb_only:
        return ['RTP/AVP 117 118 120'] + common + nb + ['a=rtpmap:120 telephone-event/8000'] + QOS_OFFER
    return (['RTP/AVP 115 116 117 118 119 120'] + common + wb + nb +
            ['a=rtpmap:119 telephone-event/16000', 'a=rtpmap:120 telephone-event/8000'] + QOS_OFFER)


class CallNet(fake_ims.Pcscf):
    """call: what the called party does: 'answer', 'busy', 'ring' (180 and nothing more), 'prack'
    (a reliable 183 with the SDP, sent twice; the 200 has no SDP), 'bye' (answers, then sends BYE
    after bye_after seconds), 'repeat' (the 200 twice), 'silent' (100 only).
    target: the Request-URI the INVITE must have. codec 'wb' or 'nb', octet, mode_set, ptime: the
    answer's payload format. echo: RTP is sent back. cmr: the codec mode request written into what
    is sent back. timer: the 200's timer in seconds, this side of the test being the refresher;
    allow_update False leaves UPDATE out of the 200's Allow. notify: 'udp' or 'tcp', how the
    NOTIFY of the reg event reaches the phone. grant, grant_again: the expires of the 200 to the
    first protected REGISTER and to a later one. again: '200' or '401', the answer to a REGISTER
    inside the SAs. close: 'after-ack' or 'ringing', when the protected TCP connection is closed.
    probes: requests sent to the phone after the NOTIFY (method names). drop: the numbers of the RTP
    packets (0 is the first) that are not sent back. swap: the numbers of the packets that are sent
    back after the one that follows them."""

    from_uri = None          # the From URI of the phone's requests when it is not the IMPU (fake_mt.py)
    privacy = 'none'         # the INVITE's Privacy (None: it has none)

    def __init__(self, *args, call='answer', target=None, codec='wb', octet=1, mode_set=None, ptime=20, echo=True,
                 cmr=None, timer=None, allow_update=True, notify='udp', grant=None, grant_again=None, again='200',
                 close=None, bye_after=1.0, probes=(), nb_only=False, dtmf=False, drop=(), swap=(), **kw):
        super().__init__(*args, **kw)
        self.call, self.target, self.codec, self.octet, self.mode_set = call, target, codec, octet, mode_set
        self.ptime, self.echo, self.cmr, self.timer, self.allow_update = ptime, echo, cmr, timer, allow_update
        self.notify_over, self.grant, self.grant_again, self.again = notify, grant, grant_again, again
        self.close, self.bye_after, self.probes, self.nb_only, self.dtmf = close, bye_after, probes, nb_only, dtmf
        self.given = '<sip:orig%sscscf.%s;lr>' % (AT, DOMAIN)       # what the 200 gives for new requests
        self.extra_200 = ['Service-%s: %s' % (RT, self.given)]
        self.rr = ['<sip:%s:5060;lr>' % FAR, '<sip:mid%s%s:5070;lr;ft=a1>' % (AT, FAR),
                   '<sip:edge%s%s:%d;lr;pcscf0>' % (AT, LOOPBACK, self.port_ps)]
        self.drop, self.swap, self.held = set(drop), set(swap), None
        self.media, self.media_rtcp = self.media_pair()
        self.extra[self.media] = self.on_rtp
        self.extra[self.media_rtcp] = self.on_rtcp
        self.timers = []         # (when, function)
        self.log = []            # the methods received, in order
        self.answers = []        # answers of the phone to this side's requests
        self.rtp, self.rtcp = [], []
        self.nc = 1              # the nonce count of the last REGISTER with the challenge in use
        self.pending = False     # a new challenge has left and its REGISTER has not come yet
        self.sas_at_reauth = None
        self.invite = self.inv_send = self.inv_conn = None
        self.close_next = False
        self.down = None
        self.sub = None          # the subscription: call-id, the phone's tag, its contact
        self.ue_tag = self.ue_contact = None
        self.updates = self.pracks = self.byes = 0
        self.serial = 0

    def media_pair(self):
        for _ in range(50):
            a = self.bind(socket.SOCK_DGRAM, 0)
            port = a.getsockname()[1]
            try:
                if port % 2:
                    raise OSError('odd')
                return a, self.bind(socket.SOCK_DGRAM, port + 1)
            except OSError:
                a.close()
        raise OSError('no two ports free')

    def after(self, delay, function):
        self.timers.append((time.monotonic() + delay, function))

    def tick(self):
        now = time.monotonic()
        ready = [t for t in self.timers if t[0] <= now]
        self.timers = [t for t in self.timers if t[0] > now]
        for _, function in ready:
            function()

    # --- the registration, kept ---------------------------------------------------------------
    def handle(self, req, where, transport, src_port, send):
        if req.first.startswith('REGISTER ') and where == 'protected' and self.registered:
            self.requests.append(req)
            return self.register_again(req, transport, src_port, send)
        return super().handle(req, where, transport, src_port, send)

    def client_set(self, req, stage):
        sets = []
        for e in req.one('security-client').split(','):
            p = dict(kv.split('=', 1) for kv in e.strip().split(';')[1:])
            sets.append({k: int(p[k]) for k in ('spi-c', 'spi-s', 'port-c', 'port-s')})
        self.check(len(sets) == 4 and all(s == sets[0] for s in sets), stage + ': Security-Client entries')
        return sets[0]

    def register_again(self, req, transport, src_port, send):
        expires = int(req.one('expires'))
        stage = 'deregister' if expires == 0 else 'reauth' if self.pending else 'refresh'
        self.seen.append((stage, transport, src_port))
        c = self.client
        new = self.client_set(req, stage)
        self.check(req.first == 'REGISTER sip:%s SIP/2.0' % self.home, stage + ': request line')
        self.check(req.one('security-verify') == self.security_server(), stage + ': Security-Verify')
        self.check(src_port == c['port-c'], stage + ': sent from the protected client port in use')
        self.check(re.fullmatch(r'SIP/2\.0/%s 127\.0\.0\.1:%d;branch=z9hG4bK[0-9a-f]{16};rport'
                                % (transport.upper(), c['port-s']), req.one('via')) is not None, stage + ': Via')
        self.check(req.get('user-agent') == ([] if self.agent is None else [self.agent]), stage + ': User-Agent')
        self.nc += 1
        self.check_digest(req, stage, self.challenges[-1][1], '%08x' % self.nc)
        if stage == 'reauth':
            self.check(new == c, stage + ': Security-Client is not the set of the REGISTER before')
            self.pending = False
            self.sas_at_reauth = fake_ims.xfrm_counts(self.xfrm_log)
        else:
            self.check(new['port-s'] == c['port-s'] and new['port-c'] != c['port-c'] and new['spi-c'] != new['spi-s']
                       and not {new['spi-c'], new['spi-s']} & {c['spi-c'], c['spi-s']}, stage + ': not a new set')
        if stage == 'deregister':
            return send(self.reply(req, 200, 'OK'))
        if stage == 'refresh' and self.again == '401':
            # a new challenge and new SPIs on the same two ports, as a network does
            self.pending, self.client, self.nc = True, new, 0
            self.spi_pc += 0x100
            self.spi_ps += 0x100
            sqn = (int.from_bytes(SET1['sqn'], 'big') + 32).to_bytes(6, 'big')
            self.nonce = self.new_challenge(SET2['rand'], sqn)
            return send(self.reply(req, 401, 'Unauthorized', [
                'WWW-Authenticate: Digest realm="%s",nonce="%s",algorithm=AKAv1-MD5,qop="auth",opaque="%s"'
                % (self.home, self.nonce, fake_ims.OPAQUE), 'Security-Server: ' + self.security_server()]))
        uri = req.one('contact').split(';+sip')[0]
        return send(self.reply(req, 200, 'OK', ['Contact: %s;expires=%d' % (uri, self.grant_again or expires)]))

    # --- requests of the phone other than REGISTER, and its answers -------------------------------
    def handle_other(self, req, where, transport, src_port, send):
        if req.first.startswith('SIP/2.0 '):
            self.answers.append(req)
            return
        method = req.first.split(' ')[0]
        c = self.client or {}
        self.requests.append(req)
        self.log.append(method)
        self.check(where == 'protected' and src_port == c.get('port-c'),
                   method + ': not from the protected client port to the protected server port')
        self.check(re.fullmatch(r'SIP/2\.0/%s 127\.0\.0\.1:%d;branch=z9hG4bK[0-9a-f]{16};rport'
                                % (transport.upper(), c.get('port-s', 0)), req.get('via')[0]) is not None, method + ': Via')
        agreed = method not in ('ACK', 'CANCEL')
        self.check(req.get('security-verify') == ([self.security_server()] if agreed else []) and
                   req.get('require') == (['sec-agree'] if agreed else []) and
                   req.get('proxy-require') == (['sec-agree'] if agreed else []), method + ': security agreement')
        self.check(req.get('user-agent') == ([] if self.agent is None else [self.agent]), method + ': User-Agent')
        self.check(req.one('max-forwards') == '70', method + ': Max-Forwards')
        self.check(req.one('from').startswith('<%s>;tag=' % (self.from_uri or self.impu)), method + ': From')
        self.check(int(req.one('content-length')) == len(req.body), method + ': Content-Length')
        self.transport = transport
        handler = getattr(self, 'on_' + method.lower(), None)
        if handler is None:
            self.check(False, 'unexpected request ' + method)
            return send(self.reply(req, 501, 'Not Implemented'))
        return handler(req, send)

    def after_request(self, conn, kind, req):
        if req.first.startswith('INVITE ') and ';tag=' not in req.one('to'):
            self.inv_conn = conn
        if self.close_next:
            self.close_next = False
            self.close_tcp(conn)
            return True
        return False

    def preloaded(self):
        first = '<sip:%s:%d;lr%s>' % (LOOPBACK, self.port_ps, ';transport=TCP' if self.transport == 'tcp' else '')
        return [first, self.given]

    def in_dialog(self, req, what):
        self.check(req.first.split(' ')[1] == CALLEE, what + ': Request-URI is not the Contact of the called party')
        self.check(req.get(RT.lower()) == self.rr[::-1], what + ': the proxies are not the recorded ones, reversed')
        self.check(req.one('to') == '<%s>;tag=callee1' % self.target, what + ': To')
        self.check(req.one('call-id') == self.invite.one('call-id'), what + ': Call-ID')

    def to_phone(self, raw, over):
        """A request of the network to the phone's protected server port."""
        port = self.client['port-s']
        if over == 'udp':
            self.pc.sendto(raw, (LOOPBACK, port))
            return
        s = self.down
        if s is None or s not in self.conns:         # one connection from the P-CSCF's protected client port
            s = self.down = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            s.bind((LOOPBACK, self.port_pc))
            s.connect((LOOPBACK, port))
            self.conns[s] = ('to-phone', b'')
        s.sendall(raw)

    def request(self, method, uri, call_id, frm, to, extra=(), body=b''):
        self.serial += 1
        lines = ['%s %s SIP/2.0' % (method, uri),
                 'Via: SIP/2.0/UDP %s:%d;branch=z9hG4bKnet%d' % (LOOPBACK, self.port_ps, self.serial),
                 'Via: SIP/2.0/UDP %s:5070;branch=z9hG4bKfar%d' % (FAR, self.serial),
                 'Max-Forwards: 68', 'From: ' + frm, 'To: ' + to, 'Call-ID: ' + call_id,
                 'CSeq: %d %s' % (self.serial, method)] + list(extra) + ['Content-Length: %d' % len(body)]
        return ('\r\n'.join(lines) + '\r\n\r\n').encode() + body

    # --- the reg event ------------------------------------------------------------------------
    def on_subscribe(self, req, send):
        self.check(req.first == 'SUBSCRIBE %s SIP/2.0' % self.impu, 'SUBSCRIBE: Request-URI')
        self.check(req.one('to') == '<%s>' % self.impu, 'SUBSCRIBE: To')
        self.check(req.one('event') == 'reg' and req.one('accept') == 'application/reginfo+xml' and
                   req.one('expires') == '600000', 'SUBSCRIBE: Event, Accept, Expires')
        self.check(req.get(RT.lower()) == self.preloaded(), 'SUBSCRIBE: the proxies')
        contact = re.match(r'<([^>]+)>', req.one('contact'))
        self.check(contact is not None and ICSI in req.one('contact'), 'SUBSCRIBE: Contact')
        self.sub = (req.one('call-id'), params(req.one('from'))['tag'], contact.group(1) if contact else '')
        send(self.reply(req, 200, 'OK', ['Expires: 600000', 'Contact: <sip:%s:5070>' % FAR], tag='subnet'))
        self.after(0.1, self.send_notify)

    def send_notify(self):
        call_id, tag, contact = self.sub
        body = ('<?xml version="1.0"?>\n<reginfo xmlns="urn:ietf:params:xml:ns:reginfo" version="0" state="full">\n'
                '<registration aor="%s" id="a7" state="active">\n<contact id="c1" state="active" event="registered">'
                '<uri>%s</uri></contact>\n</registration>\n</reginfo>\n' % (self.impu, contact)).encode()
        raw = self.request('NOTIFY', contact, call_id, '<%s>;tag=subnet' % self.impu, '<%s>;tag=%s' % (self.impu, tag),
                           ['Event: reg', 'Subscription-State: active;expires=600000', 'Contact: <sip:%s:5070>' % FAR,
                            'Content-Type: application/reginfo+xml'], body)
        self.to_phone(raw, self.notify_over)
        for k, method in enumerate(self.probes):
            self.after(0.2 + 0.1 * k, lambda m=method: self.to_phone(self.request(
                m, contact, 'probe-%s' % m.lower(), '<sip:%s>;tag=probe' % FAR, '<%s>' % self.impu), self.notify_over))

    # --- the call -----------------------------------------------------------------------------
    def dialog_lines(self):
        return ['Contact: <%s>' % CALLEE] + ['Record-%s: %s' % (RT, r) for r in self.rr]

    def inv_reply(self, code, reason, extra=(), body=b''):
        self.inv_send(self.reply(self.invite, code, reason, extra, body, tag='callee1'))

    def sdp_answer(self):
        wb = self.codec == 'wb'
        pt = {(True, 1): 116, (True, 0): 115, (False, 1): 118, (False, 0): 117}[(wb, self.octet)]
        dtmf = 119 if wb else 120
        fmtp = ('octet-align=1;' if self.octet else '') + 'mode-change-capability=2'
        if self.mode_set is not None:
            fmtp += ';mode-set=' + ','.join(str(m) for m in self.mode_set)
        rate = 16000 if wb else 8000
        lines = ['v=0', 'o=- 1 1 IN IP4 ' + LOOPBACK, 's=-', 'c=IN IP4 ' + LOOPBACK, 't=0 0',
                 'm=audio %d RTP/AVP %d %d' % (self.media.getsockname()[1], pt, dtmf), 'b=AS:41', 'b=RS:0', 'b=RR:2500',
                 'a=rtpmap:%d %s/%d' % (pt, 'AMR-WB' if wb else 'AMR', rate), 'a=fmtp:%d %s' % (pt, fmtp),
                 'a=rtpmap:%d telephone-event/%d' % (dtmf, rate), 'a=fmtp:%d 0-15' % dtmf, 'a=ptime:%d' % self.ptime,
                 'a=maxptime:120', 'a=sendrecv']
        self.pt, self.dtmf_pt = pt, dtmf
        return ('\r\n'.join(lines) + '\r\n').encode()

    def check_invite(self, req):
        c = self.client
        self.check(req.first == 'INVITE %s SIP/2.0' % self.target, 'INVITE: Request-URI')
        self.check(req.one('to') == '<%s>' % self.target, 'INVITE: To')
        self.check(req.get(RT.lower()) == self.preloaded(), 'INVITE: the proxies')
        tcp = ';transport=tcp' if self.transport == 'tcp' else ''
        self.check(re.fullmatch(r'<sip:[^@>]+@127\.0\.0\.1:%d%s>;%s;\+sip\.instance="<urn:[^>]+>"'
                                % (c['port-s'], tcp, re.escape(ICSI)), req.one('contact')) is not None, 'INVITE: Contact')
        want = {'accept-contact': '*;' + ICSI, 'p-preferred-identity': '<%s>' % self.impu,
                'p-preferred-service': 'urn:urn-7:3gpp-service.ims.icsi.mmtel', 'p-early-media': 'supported',
                'supported': 'timer, 100rel, precondition', SE.lower(): '1800', 'min-se': '90',
                'allow': 'INVITE,ACK,CANCEL,BYE,NOTIFY,UPDATE,OPTIONS,PRACK,INFO',
                'accept': 'application/sdp,application/3gpp-ims+xml', 'content-type': 'application/sdp'}
        for name, value in want.items():
            self.check(req.get(name) == [value], 'INVITE: ' + name)
        self.check(req.get('privacy') == ([] if self.privacy is None else [self.privacy]), 'INVITE: Privacy')
        sdp = req.body.decode().split('\r\n')
        self.check(sdp[-1] == '' and sdp[0] == 'v=0' and re.fullmatch(r'o=- \d+ \d+ IN IP4 127\.0\.0\.1', sdp[1])
                   is not None and sdp[2:6] == ['s=-', 'c=IN IP4 ' + LOOPBACK, 'b=AS:49', 't=0 0'], 'INVITE: SDP head')
        m = re.fullmatch(r'm=audio (\d+) (.*)', sdp[6])
        self.check(m is not None and [m.group(2)] + sdp[7:-1] == offer_lines(self.nb_only), 'INVITE: SDP media')
        self.phone_rtp = int(m.group(1)) if m else 0
        self.ue_tag = params(req.one('from'))['tag']
        self.ue_contact = re.match(r'<([^>]+)>', req.one('contact')).group(1)

    def on_invite(self, req, send):
        if ';tag=' in req.one('to'):                 # inside the call: the refresh of the timer
            self.log[-1] = 'INVITE-inside'
            self.in_dialog(req, 'INVITE inside the call')
            self.check(req.one(SE.lower()) == '%d;refresher=uac' % self.timer, 'INVITE inside the call: the timer')
            self.reinvite = req
            return send(self.reply(req, 200, 'OK', self.answer_lines(), self.sdp_answer()))
        branch = params(req.get('via')[0])['branch']
        if self.invite is not None:                  # sent again on a new connection
            self.log[-1] = 'INVITE-again'
            self.check(branch == self.branch and req.raw == self.invite.raw, 'INVITE sent again is not the same')
            self.inv_send = send
            return
        self.invite, self.inv_send, self.branch = req, send, branch
        self.check_invite(req)
        self.inv_reply(100, 'Trying')
        if self.call == 'silent':
            return
        if self.call == 'busy':
            return self.after(0.1, lambda: self.inv_reply(486, 'Busy Here', [
                'Reason: Q.850;cause=17;text="User busy"',
                'Warning: 399 node7.example.net "Busy, number %s, try 12345 later"' % fake_ims.PHONE]))
        if self.call == 'prack':
            reliable = self.dialog_lines() + ['Require: 100rel', 'RSeq: 7', 'Content-Type: application/sdp']
            self.after(0.1, lambda: self.inv_reply(183, 'In Progress', reliable, self.sdp_answer()))
            self.after(0.2, lambda: self.inv_reply(183, 'In Progress', reliable, self.sdp_answer()))
        if self.call == 'precond':      # 183 with preconditions; 180 and 200 only after the UPDATE
            reliable = self.dialog_lines() + ['Require: 100rel, precondition', 'RSeq: 7',
                                              'Content-Type: application/sdp']
            self.after(0.1, lambda: self.inv_reply(183, 'In Progress', reliable,
                                                  self.sdp_answer() + QOS_ANSWER))
            return
        self.after(0.3, lambda: self.inv_reply(180, 'Ringing', self.dialog_lines()))
        if self.close == 'ringing':
            self.after(0.5, lambda: self.close_tcp(self.inv_conn))
        if self.call != 'ring':
            self.after(0.9, self.answer)

    def answer_lines(self):
        lines = self.dialog_lines() + ['Accept-Contact: *;' + ICSI]
        lines += ['Allow: ' + m for m in ALLOWED if m != 'UPDATE' or self.allow_update]
        if self.timer:
            lines += ['%s: %d;refresher=uac' % (SE, self.timer), 'Require: timer']
        return lines + ['Content-Type: application/sdp']

    def answer(self):
        lines = self.answer_lines()
        if self.call == 'prack':                     # the SDP went in the 183
            self.inv_reply(200, 'OK', lines[:-1])
        else:
            self.inv_reply(200, 'OK', lines, self.sdp_answer())
        if self.call == 'repeat':
            self.after(0.3, lambda: self.inv_reply(200, 'OK', lines, self.sdp_answer()))
        if self.call == 'bye':
            self.after(self.bye_after, self.send_bye)

    def send_bye(self):
        raw = self.request('BYE', self.ue_contact, self.invite.one('call-id'), '<%s>;tag=callee1' % self.target,
                           '<%s>;tag=%s' % (self.impu, self.ue_tag), ['Reason: Q.850;cause=16;text="normal";fc=8202'])
        self.to_phone(raw, 'udp')

    def on_ack(self, req, send):
        branch = params(req.get('via')[0])['branch']
        self.check(req.one('cseq').split()[0] in (self.invite.one('cseq').split()[0],
                                                  getattr(self, 'reinvite', self.invite).one('cseq').split()[0]),
                   'ACK: CSeq number')
        if branch == self.branch:                    # for a final answer that is not 2xx
            self.log[-1] = 'ACK-refusal'
            self.check(req.first == 'ACK %s SIP/2.0' % self.target and req.get(RT.lower()) == self.preloaded() and
                       req.one('to') == '<%s>;tag=callee1' % self.target, 'ACK of a refusal: URI, proxies, To')
            return
        self.in_dialog(req, 'ACK')
        if self.close == 'after-ack':
            self.close, self.close_next = None, True

    def on_prack(self, req, send):
        self.pracks += 1
        self.in_dialog(req, 'PRACK')
        self.check(req.one('rack') == '7 %s INVITE' % self.invite.one('cseq').split()[0], 'PRACK: RAck')
        send(self.reply(req, 200, 'OK'))

    def on_update(self, req, send):
        self.updates += 1
        self.in_dialog(req, 'UPDATE')
        if req.body:                    # the caller's preconditions: its local resources are there
            self.check(b'a=curr:qos local sendrecv' in req.body, 'UPDATE: the local precondition')
            send(self.reply(req, 200, 'OK', ['Content-Type: application/sdp'], self.sdp_answer() + QOS_READY))
            self.after(0.1, lambda: self.inv_reply(180, 'Ringing', self.dialog_lines()))
            self.after(0.2, self.answer)
            return
        self.check(req.one(SE.lower()) == '%d;refresher=uac' % self.timer and req.one('supported') == 'timer',
                   'UPDATE: the timer')
        self.check(req.one('contact').startswith('<' + self.ue_contact + '>'), 'UPDATE: Contact')
        send(self.reply(req, 200, 'OK', ['%s: %d;refresher=uac' % (SE, self.timer), 'Require: timer',
                                         'Contact: <%s>' % CALLEE]))

    def on_bye(self, req, send):
        self.byes += 1
        self.in_dialog(req, 'BYE')
        send(self.reply(req, 200, 'OK'))

    def on_cancel(self, req, send):
        self.check(params(req.get('via')[0])['branch'] == self.branch and req.first == 'CANCEL %s SIP/2.0' % self.target
                   and req.one('to') == '<%s>' % self.target and req.get(RT.lower()) == self.preloaded() and
                   req.one('cseq') == self.invite.one('cseq').replace('INVITE', 'CANCEL'), 'CANCEL: not the INVITE\'s')
        send(self.reply(req, 200, 'OK', tag='callee1'))
        self.inv_reply(487, 'Request Terminated')

    # --- media --------------------------------------------------------------------------------
    def on_rtp(self, s):
        data, peer = s.recvfrom(4096)
        self.rtp.append(data)
        if not self.echo:
            return
        out = data
        if self.cmr is not None:
            out = data[:12] + bytes([self.cmr << 4 | data[12] & 0x0F]) + data[13:]
        k = len(self.rtp) - 1
        if k in self.swap:
            self.held = out
        elif k not in self.drop:
            s.sendto(out, peer)
            if self.held is not None:
                s.sendto(self.held, peer)
                self.held = None
        if self.dtmf and len(self.rtp) == 3:         # one telephone-event packet and one of an unknown type
            s.sendto(data[:1] + bytes([self.dtmf_pt]) + data[2:12] + bytes([1, 10, 0, 160]), peer)
            s.sendto(data[:1] + bytes([99]) + data[2:12] + b'\x00\x00', peer)

    def on_rtcp(self, s):
        data, peer = s.recvfrom(4096)
        self.rtcp.append(data)
        s.sendto(b'\x80\xc9\x00\x01' + struct.pack('>I', 0x51515151), peer)
