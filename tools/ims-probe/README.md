<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# ims-probe: one IMS registration attempt

A developer tool, published as is and unsupported. Nothing in Android depends on it. It answers one
question on the phone: with the IMS packet data call up, does the network accept an IMS (VoLTE)
registration from this phone, and if not, where does it stop? It registers once, reports the
outcome, de-registers and removes everything it set up. It does not keep a registration, place
calls or handle any request from the network.

`ims-call` (below, "ims-call: one call") goes one step further with the same code: it stays
registered, places one voice call, sends and receives RTP, ends the call and de-registers.
`imsd` ("imsd: the daemon") is that program made to stay: registered until it is stopped, calls
in both directions, driven over a control socket.

| File | Purpose |
|---|---|
| `ims-reg.c` | The program: its `main` and option text. Static 32-bit ARM build for the phone; `-DIMS_REG_HOST` builds it for a computer |
| `ims-common.h` | All of the registration (card, DNS, SIP, AKA, XFRM, rtnetlink, output), included by `ims-reg.c` and `ims-call.c` |
| `ims-call.c` | The second program: the registration kept, one call, RTP |
| `imsd.c` | The third program: `ims-call.c` with another `main`: the registration kept and made again, the control socket, calls to the phone |
| `build.sh` | Builds `out/ims-reg`, `out/ims-call` and `out/imsd` with the NDK (r23c, bionic linked in statically), each twice, and checks the two are the same bytes |
| `hosttest/run.sh` | The host test (macOS and Linux) |
| `hosttest/test_ims_reg.py` | The tests: the host build against `hosttest/fake_ims.py` |
| `hosttest/fake_ims.py` | The other side on loopback: the card (and NAS get system info for `-N`) behind the simulated QMUX device of `tools/modem-sim/hosttest/fake_modem.py`, a DNS server, a P-CSCF |
| `hosttest/test_ims_call.py` | The tests of `ims-call`: the host build against `hosttest/fake_call.py` |
| `hosttest/fake_call.py` | `fake_ims.py`'s P-CSCF extended: REGISTER again, the reg event, the called party, an RTP port that sends back what it gets; RFC 4867 written a second time for the comparisons |
| `hosttest/test_imsd.py` | The tests of `imsd`: the host build, driven over its socket, against `hosttest/fake_mt.py` |
| `hosttest/fake_mt.py` | `fake_call.py`'s P-CSCF extended: a registration made again, ended or refused; more than one call; the caller of calls to the phone (preconditions, PRACK, UPDATE, CANCEL) |
| `hosttest/milenage.py` | AES-128 and Milenage (TS 35.206) for the simulated card and network, checked against TS 35.208 test sets 1 and 2 |

## On the phone

Root shell, with the IMS packet data call up on its own QMUX device and interface, started by
qmi-query (`tools/modem-sim/qmi-query.c`) with its settings written to their own file, and the
internet interface rmnet0 up (see the limitation below):

```sh
qmi-query data -d /dev/smdcntl1 -a APN -I -f 4 -i rmnet1 -H 600 -o /data/local/modem/qmi-ims.env &
ims-reg -d /dev/smdcntl2 -e /data/local/modem/qmi-ims.env -i rmnet1 -t 60
```

(APN: the carrier's IMS APN. `-I` starts the call on a non-persistent profile that asks the
network for the P-CSCF by PCO, as stock BB10 does, and writes the addresses to the settings file
as `PCSCF4`, `PCSCF6` and `PCSCF_FQDN`; it needs the boot word `q20_modem_allow=ims`. Without
`-I` the call is started by APN name and the network gives no P-CSCF.) The kernel must let UIM authenticate (0x0034) through on
`/dev/smdcntl2`; until it does, the run stops at AKA with `IMSR uim write=failed errno=1` and
`rc=10 refused`. After a run that was killed (SIGKILL), `ims-reg -C -i rmnet1` removes the policy
rule and table entry it left; its SAs and policies expire by themselves (below).

| Option | Meaning | Default |
|---|---|---|
| `-d DEV` | The QMUX device for UIM, `/dev/smdcntlN` only | `/dev/smdcntl2` |
| `-e FILE` | The IMS call's settings file (STATE, IFACE, IPV4, IPV6, DNS4, MTU; PCSCF4, PCSCF6, PCSCF_FQDN from `qmi-query data -I`), a plain name in `/data/local/modem/` | `/data/local/modem/qmi-data.env` |
| `-i IFACE` | The IMS call's interface; must match the file's IFACE | `rmnet1` |
| `-p IPV4[:PORT]` | The P-CSCF; skips the search below (the PCO addresses too, and the EF_P-CSCF read) | search, port from SRV or `-P` |
| `-p IPV6`, `-p [IPV6]:PORT` | The same with an IPv6 P-CSCF: the run goes over IPv6 (below) | |
| `-P PORT` | The SIP port, 1 to 65535, of a P-CSCF that comes without one: the PCO's addresses and names, the EF_P-CSCF entries, the A answer of the DNS search, `-p` with an address only. A port in `-p` or from SRV is used as it is | 5060 |
| `-6` | Register over IPv6 with the first `PCSCF6` address of the settings file (no falling back to IPv4) | IPv4 |
| `-T udp\|tcp` | Transport. Without it: UDP, TCP when a request is longer than 1300 bytes (RFC 3261 18.1.1), when DNS offers only TCP or after a 513 | auto |
| `-t S` | The whole run, 5 to 600 s; de-REGISTER and clean-up get a few seconds more | 60 |
| `-x S` | Expires asked for, 60 to 600000 (a 423 is followed once with its Min-Expires) | 600000 |
| `-m FILE` | A file whose first line is the IMEI: `+sip.instance` becomes the IMEI URN. Without it a random UUID URN | UUID |
| `-u` | USIM only: no card status, no ISIM; identity from the IMSI, AKA in the 3G context | ISIM when present |
| `-N` | Send P-Access-Network-Info with the serving LTE cell (below) in every REGISTER | off |
| `-k` | Keep the registration: no de-REGISTER (the SAs, policies, rule and table entry are still removed) | de-REGISTER |
| `-A TEXT` | Add `User-Agent: TEXT` to every REGISTER (1 to 128 printable ASCII characters) | no User-Agent |
| `-D DOMAIN` | Use DOMAIN instead of the card's home domain: in the Request-URI, in the realm and uri of the first Authorization, in the IMPU of From and To after the `@` (the user part and the IMPI stay), and for the DNS questions | the card's |
| `-v` | Add the header field names of every answer, its status line and the values that explain a refusal (below) | off |
| `-C` | Only remove a policy rule and table entry left by a killed run, then exit (one rule per call: repeat until `rule=absent`); `-C -6` for what an IPv6 run left | |

One run, in order:

1. **Identity** from the ISIM: IMPI (EF 6F02), home domain (EF 6F03), first IMPU (EF 6F04, record
   1); also the ISIM service table (EF_IST 6F07, printed as flags only) and the P-CSCF addresses
   (EF_P-CSCF 6F09, TS 31.103 4.2.8: linear fixed, so read record 1, 2, ...; read transparent only
   when the card answers that the structure is wrong). Without an ISIM, or when its files cannot be
   read: the IMPI, temporary IMPU and home domain from the USIM's IMSI (EF 6F07) and network code
   length (EF_AD 6FAD), TS 23.003.
2. **Uplink**: for the length of the run, a policy rule `from <IMS address> lookup 9050 pref 9050`
   and in table 9050 one default entry through the IMS interface (rtnetlink). Android's own rules
   would otherwise send packets from the IMS address out of rmnet0. Sockets are bound to the IMS
   address only, never to an interface (see the limitation).
3. **P-CSCF**, the first that gives one: the P-CSCF the network gave by PCO, from the settings
   file (`PCSCF4`: the first IPv4 address as it is, port 5060 or `-P`; then the `PCSCF_FQDN` names by an A
   question; `PCSCF6` is counted only unless `-6` is given; with a `PCSCF4` address
   EF_P-CSCF is not read and no DNS server is needed); the EF_P-CSCF entries in record order (an IPv4 entry as
   it is, four octets or dotted text; an FQDN by an A question; IPv6 entries are skipped), port
   5060 or `-P`; the home domain by DNS NAPTR, SRV, A (RFC 3263); the 3GPP default domain
   (`ims.mncXXX.mccYYY.3gppnetwork.org` from the IMSI) when the home domain came from the ISIM and
   differs. DNS goes to the IMS call's DNS servers.
4. **REGISTER** without protection with sec-agree (TS 24.229, TS 33.203, RFC 3329). With `-N`,
   just before it: a NAS client of its own on the same QMUX device, NAS get system info (0x004D,
   no TLVs), the client released at once. From the LTE system info (TLV 0x19: cell ID, MCC, MNC
   and TAC, each with its valid flag) every REGISTER of the run then carries
   `P-Access-Network-Info: 3GPP-E-UTRAN-FDD; utran-cell-id-3gpp=<MCC><MNC><TAC><ECI>` (TS 24.229
   7.2A.4; TAC as 4 and the 28-bit cell ID as 7 lowercase hex digits). Without a usable LTE cell
   the run goes on without the header. The header makes each REGISTER about 80 bytes longer, so
   the first REGISTER can pass 1300 bytes and go over TCP; `-T udp` keeps it on UDP.
5. On **401**: AKA on the card (IMS AKA context on the ISIM, 3G context on the USIM; one sync
   failure answered with `auts`), the digest response with RES as the password (RFC 3310), four
   ESP transport-mode SAs and four policies through XFRM netlink, then REGISTER again, protected,
   from the protected client port to the P-CSCF's protected server port. The SAs are in place
   before this second REGISTER leaves (TS 33.203 7.2).
6. On **200** a de-REGISTER over the same SAs; then everything is removed and closed. Over TCP
   the de-REGISTER uses the connection the 200 came on when it is still open. A P-CSCF may close
   that connection right after its answer: the program then opens a new one from the protected
   client port to the protected server port (the SAs belong to the ports, not to a connection,
   TS 33.203 7.1) and sends the request there, once. The same holds for any request on a TCP
   connection kept from an earlier one.

### Limitation: the downlink arrives on rmnet0

The modem sends the IMS call's downlink on DMUX channel 0, so answers from the DNS servers and the
P-CSCF (ESP included) arrive on the rmnet0 interface while the uplink leaves on rmnet1. Linux
delivers them by address, which is why the program never binds a socket to an interface and its
XFRM policies name no interface. So rmnet0 must be up, and a strict reverse-path filter on rmnet0
(`rp_filter` 1) may drop the answers: the `iface` line reports both.

## Output

One item per line, `IMSR <step> key=value ...`, the last line `IMSR RESULT rc=<n> <word>`. A
successful run on the host test:

```
IMSR start timeout_s=60 transport=auto pcscf_given=no usim_only=no keep=no
IMSR env state=up iface=match ipv4=yes dns_servers=2 mtu=1400
IMSR card status=ok apps=2 usim=yes isim=yes
IMSR identity source=isim impu_scheme=sip
IMSR ist bytes=2 pcscf_address=no gba=yes pcscf_local_breakout=no sm_over_ip=no
IMSR pcscf_ef read=absent records=0 fqdn=0 ipv4=0 ipv6=0 other=0
IMSR identity instance=uuid_urn aka_app=isim
IMSR policy outcome=ok pref=9050 table=9050
IMSR sockets bound=ok protected_port_c=59985 protected_port_s=56461
IMSR dns source=home_domain naptr=noerror naptr_records=3 naptr_usable=2 srv=noerror srv_records=2 a=not_asked a_records=1 queries=2 retries=0 ms=1
IMSR pcscf source=home_domain found_by=naptr transport=udp port=57791
IMSR send stage=initial transport=udp protected=no bytes=1246 cseq=1 expires=600000
IMSR answer stage=initial status=401 word=unauthorized ms=1 retransmits=0 provisional=0
IMSR challenge www_authenticate=1 algorithm=akav1-md5 qop=auth nonce_bytes=35 server_data=yes opaque=yes realm=home_domain
IMSR secagree server_offers=1 chosen=ipsec-3gpp alg=hmac-sha-1-96 ealg=aes-cbc server_port_c=54852 server_port_s=52353
IMSR aka app=isim context=ims outcome=ok res_bytes=8 ms=0
IMSR xfrm outcome=ok states=4 policies=4 mode=transport auth=hmac-sha-1-96 enc=aes-cbc ms=0
IMSR send stage=protected transport=tcp tcp_because=size protected=yes bytes=1531 cseq=2 expires=600000
IMSR answer stage=protected status=200 word=ok ms=1 retransmits=0 provisional=0
IMSR registered expires=600000 expires_from=contact contacts=2 associated_uris=2 rspauth=ok
IMSR send stage=deregister transport=tcp protected=yes bytes=1536 cseq=3 expires=0
IMSR answer stage=deregister status=200 word=ok ms=0 retransmits=0 provisional=0
IMSR deregister outcome=ok
IMSR cleanup states_removed=4 policies_removed=4 remove_errors=0
IMSR policy_cleanup rule=removed table_entry=removed
IMSR uim release=ok other_packets=9
IMSR counts sip_ignored=0 dns_queries=2 total_ms=3 registered=yes deregistered=yes kept=no
IMSR RESULT rc=0 registered
```

On the phone a line follows `env`: `IMSR iface present=yes rp_filter=N downlink_iface=rmnet0
downlink_up=yes downlink_rp_filter=N all_rp_filter=N`. The `pcscf` line says where the P-CSCF came
from (`pco` or `isim_ef` with `entry=ipv4|fqdn`, `home_domain`, `default_domain`, `option`;
`none` when nothing gave one), each DNS attempt has its own `dns` line with its `source`. When the
settings file has P-CSCF lines that are not empty, `IMSR pco pcscf4=N pcscf6=N fqdn=N ipv6=none|not_used`
gives their counts, never the addresses.

When a request could not be sent or its answer not read, the `answer` line says where and why:
`IMSR answer stage=<stage> status=send_failed step=connect|send|receive error=<errno name> ms=N ...`
(`error=closed_by_peer` when the other side closed the TCP connection; `errno=N` for a number
without a name here). When a kept TCP connection had to be replaced, a line
`IMSR reconnect stage=<stage> reason=closed_by_peer|send_failed|receive_failed outcome=connected|failed`
comes before the `answer` line: the close was seen before the request was written, at the write,
or while waiting for the answer.

With `-N` a line `IMSR pani sent=yes|no reason=<word>` comes before the first `send` line
(without `-N` there is no such line and nothing else changes):

| Word | Meaning |
|---|---|
| `ok` | `sent=yes`: every REGISTER carries the header |
| `no_nas_client` | The modem gave no NAS client (refused, or no answer within 3 s) |
| `no_answer` | No answer to get system info within 3 s (or the kernel refused it: a `nas write=failed` line) |
| `no_lte_info` | Get system info failed, or its answer has no LTE system info (TLV 0x19) or one shorter than 29 bytes |
| `field_invalid` | Cell ID, network ID or TAC marked not valid, the MCC or MNC not digits, or a cell ID wider than 28 bits |

None of these stops the run. `IMSR nas release=failure|no_answer` is printed only when giving the
NAS client back fails.

Never printed or written anywhere: the IMSI, IMPI, IMPU, home domain, phone numbers, DNS names, IP
addresses (also those of EF_P-CSCF and the PCO), the card's AIDs, RAND, AUTN, RES, CK, IK, AUTS, nonces and
digest values, SPIs, the instance ID, the IMEI, the serving cell's MCC, MNC, TAC and cell ID, the
P-Access-Network-Info value, reason phrases and message bodies. Every printed
value is a word from the source or a number of at most six digits (a longer one prints as `#`).
With `-v`, header field names are printed only when made of letters and `-` (anything else prints
as `other`).

`-v` is the one exception to "a word from the source": it also prints text the server sent, for
reading a refusal. Per answer: `IMSR status stage=S code=N reason=<reason phrase>` and one
`IMSR header stage=S name=<name> ...` line per header field.

- `value=<text>` for Reason, Warning, Server, User-Agent, Retry-After, CSeq, Content-Length,
  Min-Expires, Expires, Require, Proxy-Require, Supported, Unsupported, Allow and Content-Type.
- `mechanisms=<name>/<alg>/<ealg>,...` for Security-Server.
- `scheme= algorithm= qop= stale=` for WWW-Authenticate and Proxy-Authenticate.
- `value=hidden bytes=N` for every other field (Via, From, To, Call-ID, Contact, P-Associated-URI,
  Path, ...).

In a printed text each word (cut at spaces, quotes, brackets, `;`, `,`, `=`, `/`) prints as `#` when
it could hold an identifier: it has `@`, seven digits in a row, a `.` inside it next to a letter (a
host name), three `.`, two `:`, a character outside printable ASCII or more than 64 characters. At
most 200 characters of a value print. A Warning's agent name therefore prints as `#`, its text
stays. Read a `-v` log before sharing it all the same: free text is the server's.

**IPv6.** With `-6` or an IPv6 `-p` the first REGISTER goes over IPv6, UDP or TCP: the sockets are
bound to the call's IPv6 address (`IPV6` of the settings file, which must be there), Via and
Contact carry it as `[address]`, the rule and table entry are IPv6 ones (`policy ... family=ipv6`),
Security-Client is as over IPv4. A 200 without a challenge is followed by the de-REGISTER. After a
401 the run prints the `challenge` and `secagree` lines and stops with
`IMSR ipv6 after_401=stopped reason=sas_over_ipv6_not_implemented` and rc 13: nothing is run on the
card and no SA is made (the SAs over IPv6 are not written). DNS is not asked on an IPv6 run, and
`PCSCF_FQDN` names and EF_P-CSCF IPv6 entries are not used. Not tried on the phone yet.

| rc | Word | Meaning |
|---|---|---|
| 0 | `registered` | 200 to the protected REGISTER (or to the first one, with `challenge=none`); `-C`: `cleaned` |
| 2 | `usage` | Bad arguments |
| 3 | `setup_failed` | Settings file, interface, sockets, the QMUX device, or the rule or table entry (`policy` line; `errno=17` on the table entry: left by a killed run, use `-C`) |
| 4 | `uim_failed` | No identity, or the card did not answer |
| 5 | `dns_failed` | No P-CSCF from the PCO, EF_P-CSCF, the home domain or the default domain |
| 6 | `no_answer` | No final answer in time (RFC 3261 timer F, or `-t`) |
| 7 | `rejected` | A final answer other than 401 and 200 (its `status` is on the `answer` line) |
| 8 | `aka_failed` | MAC failure, a second sync failure, or an answer of the card that cannot be used |
| 9 | `xfrm_failed` | An SA or policy could not be added (`errno` on the `xfrm` line) |
| 10 | `refused` | A message not on the allow-list (never sent), or the kernel refused it (EPERM) |
| 11 | `interrupted` | SIGINT, SIGTERM, SIGHUP or SIGQUIT |
| 12 | `protocol_error` | No AKAv1-MD5 challenge or no usable Security-Server in the 401 |
| 13 | `unsupported` | An IPv6 run got its 401: the SAs over IPv6 are not written |

## ims-call: one call

Registers as `ims-reg` does (same options, same lines with the prefix `IMSC`), then keeps the
registration and, with `-c`, places one call. Without `-c` it stays registered for `-l` seconds,
which shows the keeping alone. IPv4 only (`-6` and an IPv6 `-p` are usage errors).

```sh
ims-call -d /dev/smdcntl2 -e /data/local/modem/qmi-ims.env -i rmnet1 -t 60 \
    -c /data/local/modem/number.txt -s /data/local/modem/in.awb -r /data/local/modem/out.awb -l 20 -w 45
```

| Option | Meaning | Default |
|---|---|---|
| `-c FILE` | A file (absolute path) whose first line is the number to call: digits, with or without a leading `+`. The number is never printed | no call |
| `-l S` | Length of the call after the answer, 1 to 3600 s, then BYE; without `-c`, how long to stay registered | 20 |
| `-w S` | How long to wait for the answer, 5 to 180 s, then CANCEL | 45 |
| `-s FILE` | Speech to send, again from its start when it ends. Either an AMR-WB or AMR file in the storage format of RFC 4867 section 5 (`#!AMR-WB` or `#!AMR` first line), sent as it is (an AMR file makes the offer AMR only); or a WAV file (PCM, 16 bit, one or two channels, 8 to 48 kHz, at most 16 MB), encoded by the program for the codec the answer chose | comfort noise: one SID frame every 160 ms; with `-a` the microphone |
| `-r FILE` | A name that ends in `.wav`: the other side's speech, decoded, as a WAV file (16 bit, one channel, 16 kHz for AMR-WB, 8 kHz for AMR). Any other name: the frames received, in the storage format (a lost packet becomes NO_DATA frames) | not written |
| `-b MODE` | The highest codec mode to encode with, 0 to 8 (AMR-WB: 0 = 6.60, 1 = 8.85, 2 = 12.65 ... 8 = 23.85 kbit/s; AMR: 0 = 4.75 ... 7 = 12.2 kbit/s) | 2 for AMR-WB, 7 for AMR |
| `-j MS` | How long a received frame waits before it is played, 20 to 400 ms | 60 |
| `-n` | No discontinuous transmission: a speech frame every 20 ms also when the sound is silent | DTX |
| `-a` | Live sound: the microphone is sent and the other side is heard in the earpiece. See "Live sound" | off |
| `-f FILE` | Settings of `-a` (the sound card's devices, rates and controls) | the built-in ones |
| `-S` | Request-URI and To as a SIP URI with `user=phone` in the home domain instead of a `tel:` URI | `tel:` |

`-t` covers the registration only. A number without `+` is sent with `;phone-context=` the home
domain. `-A`, `-N`, `-m`, `-D`, `-T`, `-P`, `-p`, `-u`, `-x` and `-v` work as above and apply to
every request (`-N` and `-A` add their header fields to the INVITE and the others too).

**The registration, kept.** The four SAs stay, and every later request goes from the protected
client port to the P-CSCF's protected server port. Over TCP a connection the P-CSCF closed is
opened again from the same port when something has to be sent or an answer is still awaited (the
request is then sent again). The protected server port takes UDP datagrams and TCP connections
from the P-CSCF; a request arriving there is answered on the way it came (UDP: from the protected
client port to the port in its Via). After the 200 the program subscribes to the reg event
(RFC 3680) and answers each NOTIFY with 200. 600 s before the expiry (at half of it when it is
1200 s or less) it sends REGISTER again inside the SAs with a new Security-Client (new SPIs and a new
protected client port, TS 24.229 5.1.1.4.1). A 200 keeps the SAs in use. A 401 means AKA again:
four new SAs are added for the new ports and SPIs, the REGISTER with the response goes over them,
and after its 200 the old ones are removed. OPTIONS gets 200; UPDATE and INFO inside the call 200;
BYE inside the call 200 and ends it; any of these outside the call 481; a new INVITE 486; other
known methods 405; unknown ones 501.

**The call.** INVITE with an SDP offer: AMR-WB bandwidth-efficient and octet-aligned (mode-set
0,1,2), AMR the same (mode-set 0,2,4,7), telephone-event at both clock rates, `b=AS:49`, ptime 20,
maxptime 240. Provisional answers are reported; one with `Require: 100rel` gets PRACK (once per
RSeq). The 200 gets ACK, and every repetition of the 200 gets the same ACK again. When the 200 (or
a later 200 to a refresh) names this side as refresher of the RFC 4028 timer, the refresh goes
out at half the interval, as UPDATE when the other side allows it, else as INVITE with the same
SDP. No answer within `-w`: CANCEL, then ACK to the 487. A signal ends the call (BYE or CANCEL)
and the registration in order.

**RTP.** One UDP socket (an even port, RTCP on the next) on the IMS address, not inside the SAs,
under the same policy rule as everything else. The answer's payload type decides the payload
format (octet-aligned or bandwidth-efficient), `ptime` the frames per packet, `mode-set` which
frame types may leave from a storage-format file (others leave as NO_DATA); a codec mode request
(CMR) received lowers the highest mode sent the same way, since such a file is not encoded again.
Sent CMR is 15 (none).
RTCP sender reports 2 s after the answer and then every 5 s, and BYE at the end, unless the answer has both `b=RS:0` and
`b=RR:0`. Received packets are counted; telephone-event and unknown payload types
are counted apart. The downlink limitation above holds for RTP as well.

**Sound encoded and decoded by the program.** With a WAV file after `-s`, or the microphone of
`-a`, the program encodes: the sound is converted to the codec's sample rate (16 kHz for AMR-WB,
8 kHz for AMR) and each 20 ms become one frame. The mode is the highest one that is in the
answer's `mode-set` (an answer without one allows every mode), not above `-b`, and not above the
last CMR received; when nothing fits, the lowest mode of the set. The encoder's voice activity
detection decides between speech, SID and nothing (DTX; `-n` switches it off): a packet leaves
when one of its frames is speech or SID, the RTP timestamp goes on through the pauses, and the
marker bit is set on the first packet and where speech starts again. With a `.wav` name after
`-r`, or `-a`, the program decodes: received frames are put in the order of their timestamps and
one is played every 20 ms, `-j` after it arrived (the delay is set again from the next packet
after three turns with nothing to play, so it follows the network at the start of each stretch
of speech). A frame that did not arrive in time is concealed by the decoder (the last sound
repeated and faded); between two SID frames the decoder makes comfort noise; a speech frame
whose quality bit is clear counts as not arrived. Two more lines at the end of such a call:

```
IMSC encoded frames=250 speech=188 sid=10 not_sent=52 modes=2 dtx=yes
IMSC decoded frames=249 speech=184 sid=10 comfort_noise=52 concealed=0 before_first=3 late=0 repeated=0 bad_quality=0 passed_over=0 delay_moved=0 restarted=0 depth_ms=60
```

`not_sent`: frames of silence for which nothing left. `concealed`: frames the decoder had to
make up. `late`: frames that arrived after their turn. `passed_over`: frames dropped because more
than `-j` plus 240 ms were waiting. `delay_moved`: how often the delay was set again to another
value. `restarted`: jumps of the timestamps. The `rtp` line says `source=wav` or
`source=microphone`. The codecs are those of `third_party/` ([`third_party/README.md`](third_party/README.md)).

Lines beyond those of `ims-reg` (host test, a call answered and ended by this side):

```
IMSC options call=yes length_s=2 wait_s=45 send_file=yes receive_file=yes
IMSC send_file read=ok codec=amr-wb frames=46
IMSC kept transport=tcp listen=udp_tcp proxies_given=1 expires=600000
IMSC subscribe event=reg sent=yes bytes=905
IMSC subscribe status=200 word=ok
IMSC invite transport=tcp bytes=1873 sdp_bytes=640 uri=tel global_number=yes proxies=2
IMSC call provisional=100 word=trying ms=0 sdp=no reliable=no
IMSC notify event=reg state=active bytes=337 over=udp
IMSC call provisional=180 word=ringing ms=311 sdp=no reliable=no
IMSC sdp answer=ok codec=amr-wb payload_type=116 octet_align=1 mode_set=not_given ptime=20 maxptime=120 telephone_event=119 rtcp=yes
IMSC call outcome=answered status=200 ms=911 sdp=yes ack_sent=yes
IMSC bye sent=yes after_answer_ms=2001
IMSC bye status=200 word=ok
IMSC call ended_by=this_side after_answer_ms=2001
IMSC kept requests_received=1 answers_received=5 notify=1 register_again=0 ack_again=0
IMSC rtp sent=100 sent_kb=2 source=file file_loops=2 blocked_by_mode_set=0 blocked_by_cmr=0 send_errors=0
IMSC rtp received=100 lost=0 late=0 jitter_ms=0 first_packet_ms=1 payload_types=116 modes=0,1,2,9,15 cmr=none dtmf=0 other_payload_type=0 other_source=0 malformed=0 before_answer=0 frames_filled=0 rtcp_sent=1 rtcp_received=0
IMSC deregister outcome=ok
IMSC RESULT rc=0 ok
```

Other lines: `registration outcome=failed code=<ims-reg rc> reason=<its word>`; `call
outcome=rejected|no_answer|no_final_answer|failed status=`; `call_reason header=reason|warning
value=` (the Reason and Warning of a refusal or a BYE, with every word that has four or more
digits in a row, an address or a host name replaced by `#`); `prack`, `cancel`, `timer
refresh=update|reinvite status=`; `send`/`answer stage=refresh`, `refresh outcome= status=
sas=kept|new`, `cleanup of=old_sas`; `tcp closed_by=peer`, `reconnect reason= outcome=`; `request
method= answered= over=`; `signal stopping=`. Nothing printed holds the called number, an
identity, an address or a key; `-v` follows the rules above.

| rc | Word | Meaning |
|---|---|---|
| 0 | `ok` | The call was answered and RTP was received (without `-c`: `registered`, the registration was kept for `-l`) |
| 2, 3, 11 | | As above; 3 also for a `-c`, `-s` or `-f` file that cannot be used (`send_file read=unusable reason=`, `audio settings=unusable line=`), and for `-f` without `-a` |
| 20 | `not_registered` | The registration failed (the `registration` line has `ims-reg`'s code), or a REGISTER sent again was refused |
| 21 | `call_rejected` | A final answer of 300 or more to the INVITE (`status` on the `call` line, `call_reason` lines) |
| 22 | `no_answer` | No 200 within `-w` (CANCEL sent), or no answer at all to the INVITE |
| 23 | `answered_no_rtp` | Answered, but not one RTP packet of the agreed payload type arrived |
| 24 | `call_failed` | The INVITE could not be sent, or the 200 had no usable SDP answer (ACK and BYE are still sent) |

Deliberately left out, compared with what a stock phone sends: preconditions on outgoing calls
(RFC 3312; no `precondition` in Supported, no `a=curr`/`a=des`, no SDP capability negotiation
lines; the incoming side handles them), REFER and
MESSAGE in Allow, early media (RTP that arrives before the 200 is counted as `before_answer`
and dropped), call waiting, hold, DTMF sending, SRVCC, echo cancellation. Not tried on the phone yet: whether the
network accepts an INVITE without preconditions (BB10's VoLTE addon notes that a network
answering with `Require: precondition` needs them, else the outgoing call never alerts and
ends with a ringback timeout), whether RTP flows without the program doing
anything about the dedicated bearer, and the move to new SAs after a 401 inside the SAs.

## Live sound (`-a`)

Run on the phone in calls placed by `ims-call -a`: both sides were heard, the earpiece with
`RX1 Digital Volume` at its limit of 84 (the built-in 64 was too quiet to hear). During the call the program
captures the handset microphone, encodes it and sends it, and plays the decoded sound of the
other side on the earpiece. It needs a kernel with the sound card (the development kernel
started with `q20_audio=`; the release kernel has none).

Three ways were looked at:

1. **The sound card directly (chosen).** The program opens `/dev/snd/controlC0` and the two
   streams of `/dev/snd/pcmC0D0` and uses the ALSA ioctls of Linux 3.4, as `tools/audio-tone`
   does, which has played and recorded on this phone. It needs nothing that is not in the image,
   controls its own buffers (20 ms periods) and can report every step. Its weakness: the card
   has one front end for media (MultiMedia1, device 0) with one stream in each direction, and
   Android's audio service uses the same one. While Android plays or records, the stream is
   busy; when Android starts a stream during the call, its own open fails, and on the way it
   applies its speaker path and then resets `SLIMBUS_0_RX Audio Mixer MultiMedia1`, which would
   silence the earpiece. What the program does about it is below.
2. **Android's `tinycap`, `tinyplay`, `tinymix` through pipes.** Not possible: the images do not
   contain them (only `libtinyalsa.so`). They would open the same devices and meet the same
   conflict, with less control over the buffers.
3. **A helper inside Android** (a small program started with `app_process` that records and
   plays through AAudio or OpenSL ES in communication mode and passes PCM over a socket). Out of
   scope here. It is the way that does not compete with the audio service, and the way to take if
   (1) proves too fragile; this port's audio service has no path for communication mode yet
   (capture goes through the media path either way), so it needs work there too.

What `-a` does, in order:

1. Opens the control device and sets the controls of the settings, each read first (`audio_control
   n= side= result=ok was= now=`; a control that is not there or does not take the value is
   reported and the others are still set).
2. Opens the playback stream and the capture stream without blocking. `busy` (Android holds it),
   `absent`, `refused` or `failed` is reported on the `audio` line and the call goes on without
   that stream (an `audio_error stream= errno=` line has the error number): without the
   microphone silence is encoded, without the earpiece nothing is played.
   Each stream: S16_LE, the rate and channels of the settings, 20 ms periods, 4 periods, checked
   with HW_REFINE and set with one HW_PARAMS (the capture driver of this kernel does not survive a
   second one). Playback starts after two periods of silence; capture is started at once.
3. Every 20 ms: reads whole periods from the microphone (one per read, as the driver wants),
   converts them to the codec's rate and encodes one frame; decodes one frame of the other side,
   converts it and writes it. Nothing blocks: a full playback buffer drops the frame (`dropped`), an
   empty one (`underruns`) or a full capture buffer (`overruns`) is prepared again. Sending waits
   until 40 ms of microphone sound are there, so that the two clocks may drift by a frame.
4. Once a second reads the controls again and writes those that no longer have the value set
   (`controls_rewritten`): this undoes a reset by the audio service within a second.
5. At the end closes the streams, then writes every control back to the value read in step 1,
   the last one first (`controls_restored`). A program that is killed with SIGKILL cannot do
   this; the values are on its `audio_control` lines (`was=`).

With `-a` and `-s FILE` the file is sent instead of the microphone, the capture stream is not
opened and the microphone's controls are not touched: the earpiece alone can be tried first.
`-r` works at the same time.

**Echo.** There is no echo canceller: not in the program, and none in this path of the card (the
DSP's canceller belongs to circuit-switched calls). The other side hears itself as far as the
earpiece reaches the microphone: faint with the phone at the ear and the built-in earpiece level,
clear when the phone lies on a table or the level is raised, and late by the whole loop (network
both ways, `-j`, about 80 ms of buffers here). `echo_guard=yes` in the settings is a crude help: while
the other side's decoded sound is loud, and for 200 ms after, the microphone is lowered by 12 dB
(`held_down` counts the frames); talking at the same time then sounds quiet at the other side.

### Settings

The built-in settings are those of the BlackBerry Classic, from
`devices/classic/android/device/audio/mixer_paths.xml` (paths `deep-buffer-playback`, `handset`,
`audio-record`, `handset-mic`). `-f FILE` (absolute path) changes them: lines `key=value`, `#`
starts a comment line.

| Key | Meaning | Built in |
|---|---|---|
| `card` | Sound card number | 0 |
| `playback_device`, `capture_device` | PCM device numbers | 0, 0 |
| `playback_rate`, `capture_rate` | Rates of the streams, 8000 to 48000; the program converts to and from the codec's rate | 16000, 16000 |
| `playback_channels`, `capture_channels` | 1 or 2 (played: the same in both; captured: the first is used) | 1, 1 |
| `period_ms`, `periods` | Period 10 to 40 ms; 2, 4, 8 or 16 periods | 20, 4 |
| `playback`, `capture` | `yes` or `no`: use that stream and its controls | yes, yes |
| `pcm_socket` | Instead of the sound card: a Unix socket the call's sound goes over, S16 mono 20 ms frames both ways, one header line on connect. A path, or `@NAME` for an abstract socket (the Android side, `devices/classic/android/ims-service`) | (none) |
| `restore` | `yes` or `no`: write the controls back at the end | yes |
| `echo_guard` | `yes` or `no`, see above | no |
| `playback_control`, `capture_control` | `NAME=VALUE`, one line for each control, set in the order of the file. VALUE is a number, or for an enumerated control the name of an item. The first such line replaces the whole built-in list; `playback_control=none` leaves an empty list | below |

Built-in controls, in this order (`audio_control n=` counts them from 1):

```
playback_control=SLIMBUS_0_RX Audio Mixer MultiMedia1=1
playback_control=RX1 MIX1 INP1=RX1
playback_control=DAC1 Switch=1
playback_control=EAR PA Gain=POS_2_DB
playback_control=RX1 Digital Volume=64
capture_control=SLIM_0_TX Channels=One
capture_control=DEC3 MUX=ADC4
capture_control=SLIM TX7 MUX=DEC3
capture_control=ADC4 Volume=2
capture_control=DEC3 Volume=94
capture_control=MultiMedia1 Mixer SLIM_0_TX=1
```

Keep the limits of `mixer_paths.xml` when changing values: `RX1 Digital Volume` at most 84,
`DEC3 Volume` at most 104, `ADC4 Volume` at most 2, `EAR PA Gain` never `POS_6_DB`. If the
speaker sounds as well, add `playback_control=RX5 MIX1 INP1=ZERO` (with the whole list, since
the first line replaces it).

### Before the first live call

Read-only checks from the root shell, with `tools/audio-tone` at `/data/local/tmp/audio-tone`
(its `info`, `ctl list` and `ctl get` change nothing):

```sh
cat /proc/asound/cards                    # card 0 is there
cat /proc/asound/pcm                      # 00-00: MultiMedia1 ... : playback 1 : capture 1
ls -l /dev/snd                            # controlC0, pcmC0D0p, pcmC0D0c
cat /proc/asound/card0/pcm0p/sub0/status  # "closed": Android is not playing (it keeps the stream about 3 s)
cat /proc/asound/card0/pcm0c/sub0/status  # "closed": nothing records
cat /proc/cmdline                         # q20_audio= names play and capture
/data/local/tmp/audio-tone info
/data/local/tmp/audio-tone ctl list > /data/local/tmp/ctl.txt
for c in 'SLIMBUS_0_RX Audio Mixer MultiMedia1' 'RX1 MIX1 INP1' 'DAC1 Switch' 'EAR PA Gain' \
    'RX1 Digital Volume' 'SLIM_0_TX Channels' 'DEC3 MUX' 'SLIM TX7 MUX' 'ADC4 Volume' 'DEC3 Volume' \
    'MultiMedia1 Mixer SLIM_0_TX' 'RX5 MIX1 INP1'; do /data/local/tmp/audio-tone ctl get "$c"; done
dumpsys media.audio_flinger | grep -i -e standby -e 'Output thread'
```

Every control must exist with the item names used above (`RX1`, `POS_2_DB`, `One`, `ADC4`,
`DEC3`) and the values must fit its range; the values printed are what the program will write
back. Silence the phone first (no touch sounds, no notifications) so that Android does not open
the stream during the call. Then, in steps:

```sh
# (i) no sound card involved: a WAV file to the other side, the other side into a WAV file
ims-call -d /dev/smdcntl2 -e /data/local/modem/qmi-ims.env -i rmnet1 -t 60 \
    -c /data/local/modem/number.txt -s /data/local/modem/say.wav -r /data/local/modem/heard.wav -l 20 -w 45
# earpiece only: the file is sent, the other side is heard
ims-call -d /dev/smdcntl2 -e /data/local/modem/qmi-ims.env -i rmnet1 -t 60 \
    -c /data/local/modem/number.txt -s /data/local/modem/say.wav -a -l 20 -w 45
# (ii) live: microphone and earpiece, the other side also kept as a WAV file
ims-call -d /dev/smdcntl2 -e /data/local/modem/qmi-ims.env -i rmnet1 -t 60 \
    -c /data/local/modem/number.txt -a -r /data/local/modem/heard.wav -l 30 -w 45
```

If the capture stream does not take 16 kHz (recording at 16 kHz has not been tried on this
phone; 48 kHz has), use `-a -f /data/local/modem/audio.conf` with the line `capture_rate=48000`.

Lines of `-a` (host test, on the simulated card):

```
IMSC audio settings=file
IMSC audio_control n=1 side=playback result=ok was=0 now=1
IMSC audio playback=ok capture=ok controls_set=11 controls_failed=0 playback_rate=16000 capture_rate=16000 period_ms=20 periods=4
IMSC audio stopped=yes controls_restored=11 controls_not_restored=0 controls_rewritten=0
IMSC audio playback=ok frames=79680 dropped=0 underruns=0 errors=0 peak=16844
IMSC audio capture=ok frames=79680 dropped=0 overruns=0 errors=0 starved=0 peak=14911 held_down=0
```

`peak` is the highest sample value written or read (0 from the microphone: its path is not
set up or it has no bias); `starved`: times the microphone had no frame ready when one was due.

Not verified on the host, because the host test simulates the card: the real ioctl numbers
and structure layouts (checked at compile time for 32-bit ARM against the values
`tools/audio-tone` uses), whether this driver accepts 16 kHz capture, a playback and a capture
stream of MultiMedia1 open at the same time, whether PREPARE after an overrun is safe on the
capture stream, the levels, and how Android's audio service reacts.

## imsd: the daemon

`imsd` is `ims-call` made to run for as long as it is left running: it registers, keeps the
registration (and makes it again when it is lost), places and takes voice calls, one at a time,
and is told what to do over a Unix socket. It is the part an Android IMS service talks to; this
section is the contract of that socket. **Nothing of it has run on a phone**: all of the below is
from the host test (`hosttest/test_imsd.py`).

```sh
# root shell on the phone, the IMS data call up as for ims-reg (its settings in qmi-ims.env)
imsd -d /dev/smdcntl2 -e /data/local/modem/qmi-ims.env -i rmnet1 -m /data/local/modem/imei.txt \
     -u /data/local/modem/imsd.sock > /data/local/modem/imsd.log 2>&1 &
```

It takes the options of `ims-reg` (`-d -e -i -p -P -T -t -x -m -A -D -N -v`; `-t` is the time
one registration attempt may take) except `-k`, `-6` and `-u`, the options `-w -b -j -n -f` of
`ims-call`, and:

| Option | Meaning | Default |
|---|---|---|
| `-u PATH` | The control socket, a stream socket this program makes (absolute, under `/dev/socket/` or `/data/local/modem/`); mode 0660. A socket file an earlier run left is replaced; any other file there stops the start | `/data/local/modem/imsd.sock` |
| `-s NAME` | Instead of `-u`: the socket init made for the service (`socket NAME stream\|seqpacket ...` in its rc file), taken from the environment variable `ANDROID_SOCKET_NAME`. With a seqpacket socket one packet is one line | |
| `-O UID`, `-G GID` | Owner and group of the `-u` socket file; `-O` is also the user that may connect besides root and the program's own user | as the program |
| `-E LIST` | Numbers that are never called over IMS, separated by commas; `none` for no list | `112,911,119,110,999,000,08,118` |
| `-B S` | The wait before a registration is tried again, 1 to 600 s; doubled after each failure, at most 900 s | 5 |
| `-M S` | An answered call that gets neither RTP nor RTCP for this long is ended (`cause=media_timeout`); 0: never | 0 |
| `-U` | USIM only (`ims-reg`'s `-u`) | ISIM when present |
| `-X COMMAND` | Be a client instead: send the one command to the daemon at `-u`, print what the socket says for `-W` seconds (1 to 3600, default 3), each line as `IMSD < ...` with the value of every `number=` as `#`. `-c FILE` appends ` number=` and the number of the file's first line (for `dial`). rc 0: the command was accepted, 7: refused, 3: no daemon, 4: no answer | |
| `-C` | As `ims-reg -C` | |

### The socket

Up to 8 clients at once; each must be root, the program's own user or the user of `-O` (the
peer's credentials are checked). Everything is text: lines of printable ASCII ended by LF (a CR
before it is dropped), at most 512 octets; words are separated by spaces; a word is a name or
`key=value`. A client sends commands. The daemon sends, to the client that sent a command,
exactly one answer line, and to every client an event line for everything that changes.

```
ok cmd=<command> [id=<call>] [seq=<value>]
error cmd=<command|unknown> reason=<word> [seq=<value>]
```

`seq=` (1 to 16 letters and digits) may be added to any command and comes back in its answer,
also in a refusal; events never have one. A command has at most 8 words besides `seq=`. A line
that is no command gets `error cmd=unknown` with `reason=empty`, `bad_characters`,
`unknown_command` or `too_many_words`. A line longer than 512 octets gets
`error cmd=unknown reason=line_too_long` and the connection is closed; so is a client that
does not read (the daemon never waits for a client), and a ninth client. Values that come from
the network (`number=`) have every octet other than letters, digits and `+*#._-` written as
`%XX`.

When a client connects, and again for `status` (before its `ok`), it is sent the whole state:

```
registration state=registered reason=none expires=600000
datacall state=up
emergency numbers=112,911,119,110,999,000,08,118
call id=3 state=active direction=mo number=+15550100 presentation=allowed cause=none sip_status=0 remote_hold=off codec=amr-wb
audio output=earpiece volume=7 mute=off
```

(the `call` line only while there is a call). A client that connects again reads these and is
in step; a call is not ended because its client went away.

| Command | Does | `reason=` of a refusal |
|---|---|---|
| `dial number=N [clir=on\|off\|default]` | Starts a call; the answer has `id=`. N: digits, at most 32, with or without a leading `+` (as `ims-call -c`). `clir=on`: `Privacy: id` and an anonymous From; `off`: `Privacy: none`; `default` or nothing: no Privacy header | `bad_number`, `bad_clir`, `emergency_not_supported` (a number of `-E`: place it over the circuit-switched network), `not_registered`, `busy` (there is a call), `not_sent` (no RTP port, or the INVITE could not be written: nothing reached the network) |
| `answer id=N` | 200 to the call that rings | `no_id`, `no_such_call`, `bad_state` |
| `reject id=N [busy]` | 603 Decline, with `busy` 486 Busy Here | `no_id`, `no_such_call`, `bad_state` |
| `hangup id=N` | BYE; CANCEL before the answer; 603 for a call that rings | `no_id`, `no_such_call` |
| `dtmf id=N digits=D [duration=MS]` | RFC 4733 telephone-events in the RTP stream, one per digit (`0-9 * # A-D`, at most 36 waiting), each MS long (40 to 2000, default 160) with 80 ms between two | `bad_state` (not answered), `held`, `bad_digits`, `dtmf_not_negotiated` |
| `mute id=N on\|off` | Silence is encoded instead of the microphone | `bad_state_word` |
| `hold id=N`, `resume id=N` | INVITE inside the call with the agreed codec and `a=sendonly`, then `a=sendrecv`; the answer `ok` says it was sent, the event `state=held` or `state=active` that the other side accepted, `error id=N reason=hold_failed\|resume_failed sip_status=...` (an event) that it did not | `bad_state`, `busy` (the one before is not answered yet), `failed` |
| `audio output=earpiece\|speaker` | The sound card's output, now or for the next call | `bad_output`, `no_speaker_controls` |
| `volume level=0..7` | The volume of the output in use: its `... Digital Volume` control, 4 steps (about 4 dB) a level below 84 | `bad_level`, `no_volume_control` |
| `status` | The state, as above | |
| `register`, `deregister` | `deregister`: ends the call, de-REGISTERs, removes the SAs and stays that way (`reason=deregistered`) until `register` | |
| `set imei=DIGITS` | 14 or 15 digits: `+sip.instance` is the IMEI URN in every registration made after this (before `-m`) | `bad_imei` |
| `quit` | As SIGTERM | |

| Event | Fields |
|---|---|
| `registration` | `state=unregistered\|registering\|registered`; `expires=` the seconds the network granted (0 when not registered); `reason=`: `none`, `starting`, `ims_data_call_down`, `address_changed`, `interface_address_lost`, `sa_lifetime`, `terminated_by_network` (NOTIFY of the reg event), `refresh_failed` (the REGISTER again was refused or not answered), `register_failed`, `registered_without_sas`, `deregistered`, `stopping`. While `registering`, the reason is that of the loss before |
| `call` | `id=` (counts from 1); `state=dialing` (INVITE sent), `alerting` (180), `incoming`, `active`, `held`, `ended`; `direction=mo\|mt`; `number=` (mo: as dialled; mt: from P-Asserted-Identity, a tel URI before a SIP one, else From; empty when hidden or unknown); `presentation=allowed\|restricted\|unknown`; `cause=` and `sip_status=` (below; `none` and 0 until `ended`); `remote_hold=on\|off` (the other side sent `a=sendonly` or `a=inactive`); `codec=amr-wb\|amr\|none` |
| `audio` | `output=earpiece\|speaker volume=0..7\|unset mute=on\|off`; after every `audio`, `volume`, `mute` and after each call (mute is off again) |
| `error` | `[id=] reason= sip_status=`: something failed that no command's answer could say (`hold_failed`, `resume_failed`) |
| `datacall`, `emergency` | Only in the state sent on connect and for `status`: what the settings file of `-e` says (`state=up\|down`), and the list of `-E` (`numbers=none` without one) |

`cause=` of `state=ended`:

| Cause | When | `sip_status` |
|---|---|---|
| `local_hangup` | `hangup`, also before the answer (CANCEL), and the stop of the daemon | 487 after a CANCEL, else 0 |
| `remote_hangup` | BYE from the other side | 0 |
| `busy`, `declined`, `not_found`, `unavailable`, `forbidden`, `rejected` | The INVITE's final answer: 486 or 600; 603; 404, 484 or 604; 480 or 408; 403; any other (503 is `rejected sip_status=503`) | the status |
| `timeout` | Nothing but 100 came for the INVITE in `-w` seconds, or no answer at all: the far side never saw or never answered it | 487 or 0 |
| `no_answer` | It rang (a provisional answer above 100 came) and nobody answered in `-w` seconds | 487 or 0 |
| `missed` | A call that rang here: CANCEL from the caller, or 150 s without `answer` (480) | 487, 480 |
| `rejected` (mt) | `reject` | 603, 486 |
| `registration_lost` | The registration went while the call was there; nothing is sent | 0 |
| `media_timeout` | `-M` | 0 |
| `media_failed`, `no_ack`, `call_lost`, `failed` | No usable SDP answer; no ACK for the 200 in 32 s; the dialog is gone (408 or 481 inside it); anything else, with 504 when a reliable provisional answer got no PRACK | |

For a retry over the circuit-switched network the Android side can use: the answer
`error cmd=dial reason=not_sent|not_registered|emergency_not_supported` (no call was made),
and `ended` with `cause=timeout`, `cause=registration_lost` before `active`, or `sip_status=503`.

### Calls to the phone

An INVITE that arrives on the protected server port (UDP or TCP) while registered and without a
call is checked (400; 420 with `Unsupported:` for a `Require` tag other than `100rel`,
`precondition`, `timer`, `sec-agree`; 415; 488 when no AMR or AMR-WB payload fits), answered
`100 Trying`, and then:

- without preconditions: `180 Ringing` and the `incoming` event. When the INVITE has
  `Require: 100rel` the 180 is sent reliably (RFC 3262) with the SDP answer, and `answer` is
  held back until its PRACK;
- with `a=curr:qos`/`a=des:qos` lines and `100rel` and `precondition` supported or required
  (RFC 3312): `183` with the SDP answer, sent reliably, `Require: 100rel, precondition`. The
  answer says this side's resources are there (`a=curr:qos local sendrecv`; the bearer is the
  modem's and cannot be seen from here), repeats the caller's state as `remote`, and asks for
  a confirmation (`a=conf:qos remote sendrecv`) while the caller's are not; end-to-end status
  lines are answered in kind. After the PRACK, and when the caller's resources are needed
  (strength `mandatory`), after the UPDATE that says they are there, `180` and the `incoming`
  event. Offers in PRACK and UPDATE get their answer in the 200.

The SDP answer has one codec: AMR-WB when offered, else AMR, with the payload type number and
format (bandwidth-efficient or octet-aligned) of the first such entry of the offer, and its
telephone-event. `answer`: 200 (with the SDP unless it went reliably before), sent again after
2, 4, 8 ... s until the ACK; the call is `active` and the sound runs from the 200 on. No ACK in
32 s: BYE, `cause=no_ack`. CANCEL: 200, and 487 to the INVITE (`cause=missed`). The INVITE sent
again gets the last answer again. A refusal is sent again over UDP until its ACK. An INVITE
while there is a call, or one being set up, gets 486; with no client connected it gets 480.
The caller's timer (RFC 4028) is accepted as asked. An INVITE without SDP gets this side's
offer in the 200 and the answer is read from the ACK (not in the host test).

### The registration over time

The settings file of `-e` is the IMS data call's state; `imsd` does not start or stop that call.
While the file does not say `STATE=up` for the interface of `-i` nothing is sent
(`reason=ims_data_call_down`); the file is read again every second. Registered, it is read
every 2 s: twice in a row not up, or up with another address, ends the registration (on the
phone also when the interface no longer has the address). The REGISTER again is sent at half
of the granted time (600 s before the end of a long one); a new challenge there moves the
registration to new SAs as in `ims-call`. A loss (`IMSD registration lost reason=...` in the
output) ends the call (`cause=registration_lost`), removes the SAs, policies, rule and table
entry of that registration without a de-REGISTER, waits (`-B`) and registers from the start.
SIGTERM, SIGINT or `quit`: the call is ended (at most 1.5 s), de-REGISTER (at most 2 s), all
removed, the socket file removed, `IMSD RESULT rc=0 stopped`. A second signal skips the
waiting. At its start `imsd` removes the rule and table entry an earlier run that was killed
may have left; that run's SAs and policies end with their lifetime (the expires asked for
plus `-t` plus 900 s). SAs that a REGISTER again without a new challenge has kept for that long
are replaced by registering from the start, five minutes before their end and when there is no
call (`reason=sa_lifetime`; not in the host test, the shortest lifetime is 16 minutes).

### Sound

As `ims-call -a` (always on; `-f` for a settings file), opened when a call is answered and
closed when it ends. With the built-in controls, the earpiece's are those of the list above
and the loudspeaker's are `RX5 MIX1 INP1=RX1`, `RX6 DSM MUX=DSM_INV`, `RX5 Digital Volume`,
`LINEOUT2 Volume=6`, `LINEOUT4 Volume=6` (the `speaker` path of `mixer_paths.xml`). Only the
controls of the output in use are set; `audio output=` during a call sets the old ones back and
the new ones, the streams stay open. Levels start at 7 (84) for the earpiece and 5 (76) for the
loudspeaker. A settings file names the controls of each output with `earpiece_control=` and
`speaker_control=` lines (as `playback_control=`, which is for both).

### Trying it by hand

Android has no `nc`; the daemon is its own client:

```sh
imsd -X status                                    # registration state=registered ...
imsd -X dial -c /data/local/modem/number.txt -W 20     # ok cmd=dial id=1, then the call's events
imsd -X 'dtmf id=1 digits=1' ; imsd -X 'audio output=speaker' ; imsd -X 'volume level=4'
imsd -X 'hold id=1' -W 5 ; imsd -X 'resume id=1' -W 5
imsd -X 'hangup id=1'
imsd -X status -W 60        # call this phone meanwhile: call id=2 state=incoming ...
imsd -X 'answer id=2' -W 30
imsd -X quit
```

### Not done, not known

- One call at a time: no second call, no call waiting, no conference, no transfer (REFER is
  refused), no video, no text.
- No sound before the answer in either direction (the Android side plays the ringing tones).
- Sound through the sound card, or over a Unix socket to the Android side (`pcm_socket`, S16
  mono 20 ms frames both ways); the Android end is `devices/classic/android/ims-service`
  (PcmBridge.java). No phone has run either end.
- `dtmf` sends whole events of a given length; there is no start and stop of a key held down.
  Telephone-events received are counted, not reported.
- The settings file is read on a timer, not watched; no configuration file; exit codes do not
  tell "told to stay off" from a failure (the daemon stays running in both cases).
- IPv6, numbers with `*` or `#`, SIP URIs as numbers, emergency calls.
- `status` on a seqpacket socket of init, and `-s` at all, are not in the host test (the
  computers it runs on have no init and macOS has no seqpacket Unix socket).
- Privileges: root for the QMUX device, XFRM and the rule (CAP_NET_ADMIN); `/dev/snd`. It
  does not bind a socket to the device, uses no raw socket and takes no wakelock, so the
  phone may sleep through the time a REGISTER again is due.
- Only a phone can show: whether the network sends its INVITE to the registered contact inside
  the SAs and over which transport; which precondition lines it sends and whether saying
  "local resources ready" at once is accepted (the dedicated bearer may come later); the
  retransmission times it expects; whether `clir=default` without a Privacy header is accepted;
  hold as the network's media server sees it; the loudspeaker's controls and all levels; the
  registration over hours (the REGISTER again at the real granted time, the SA lifetimes); what
  the modem does with the IMS data call across cell changes; and whether Android's own audio
  service leaves the sound card alone during a call.

## What it changes

- **Modem**: the only messages it writes to the QMUX device are those of the allow-list in the
  source: CTL get client ID (UIM only) and release client ID (its own), UIM get card status, UIM
  read transparent, UIM read record (EF_IMPU and EF_P-CSCF, both linear fixed in TS 31.103) and UIM
  authenticate. Nothing writes to the card or changes the modem; authenticate moves the card's
  sequence number, as every AKA does. Card status is needed for the ISIM's AID. `-u` leaves out
  card status and read record. Only with `-N`: CTL get client ID for NAS, NAS get system info
  (0x004D, a read) and CTL release client ID for that NAS client; the kernel must let these
  through on the device.
- **Kernel, rtnetlink**: one IPv4 rule (preference 9050, source the IMS address /32, table 9050)
  and one default entry in table 9050 (protocol static, scope link, through the IMS interface),
  added with CREATE|EXCL (an entry already there stops the run: nothing is replaced) and removed at
  the end by preference, source and table, and by table and interface.
- **Kernel, XFRM**: four SAs (ESP, transport mode, SPIs: its own two from Security-Client, the
  P-CSCF's two from Security-Server) and four policies (selectors: the IMS address, the P-CSCF
  address and one pair of protected ports each, any interface). Adding refuses to replace (EEXIST
  stops the run); removing goes by SPI and by selector, so nothing else is touched. Each SA and
  policy also has a hard lifetime of `-t` plus 300 s, so a killed run leaves nothing for long.
  `ims-call` adds `-w`, `-l` and 120 s to that lifetime, `imsd` the expires asked for (`-x`) and
  600 s. When it moves to new SAs (a 401 to a
  REGISTER inside the SAs) it adds four more SAs; two of the four new policies have the selector
  of an old one (the server ports do not change) and are written with XFRM_MSG_UPDPOLICY over
  this program's own old policy, the one case in which something is replaced. `ims-call` also
  binds one UDP port pair for RTP and RTCP and listens for TCP on the protected server port.
- **Network**: a registration of at most the run's length, unless `-k`; with `ims-call -c`, one
  call to the number given, which the called party's phone shows and which the network may bill.

| SA | From | To | SPI |
|---|---|---|---|
| out | UE port-c | P-CSCF port-s | P-CSCF spi-s |
| out | UE port-s | P-CSCF port-c | P-CSCF spi-c |
| in | P-CSCF port-s | UE port-c | UE spi-c |
| in | P-CSCF port-c | UE port-s | UE spi-s |

Keys (TS 33.203 Annex H): hmac-md5-96 IK, hmac-sha-1-96 IK followed by 32 zero bits, aes-cbc CK,
null no key (`ecb(cipher_null)`).

## Build and host test

```sh
tools/ims-probe/build.sh              # out/ims-reg, out/ims-call and out/imsd, .sha256, .uue (needs local/android-ndk-r23c)
sh tools/ims-probe/hosttest/run.sh    # no phone; macOS or Linux, python3, cc
```

`ims-call` is built from `ims-call.c`, `ims-common.h`, `ims-media.h` (WAV, sample rate
conversion, the codecs' glue, the buffer of received frames), `ims-audio.h` (`-a`) and the
codec sources under `third_party/`, which `codecs.sh` compiles to objects (`-O2`; the program
itself stays `-Oz`). `hosttest/media_test.c` is `ims-call.c` with another `main`: its `selftest`
checks those parts alone, its `compare` is what the call tests use to find the sound sent in
the sound received.

The ARM build checks the program's XFRM and rtnetlink message layouts and numbers against the
NDK's `<linux/xfrm.h>`, `<linux/rtnetlink.h>` and `<linux/fib_rules.h>` at compile time. The host
build writes each XFRM and rtnetlink request as hex to a file instead of sending it, and the tests
decode them and compare keys, SPIs, ports, selectors, templates, the rule and the table entry
with the values expected for the Milenage test vectors.

The ARM program cannot be started under qemu on an arm64 Docker host: bionic's 32-bit start-up
sets the PER_LINUX32 personality, which an arm64 kernel without 32-bit support refuses. A 32-bit
ARM kernel, as on the phone, accepts it (every 32-bit Android process does this).

## Not covered

IPv6 (the IMS call is IPv4 here; IPv6 EF_P-CSCF entries and PCO addresses are skipped),
P-Access-Network-Info other than an LTE FDD cell read once with `-N` (no TDD, no other access
type, no `network-provided` or time parameters, no new reading during the run), the reg event
subscription, AKAv2-MD5, TLS, re-registration, and answering requests from the network (they are
counted as `sip_ignored`); `ims-call` does the reg event, the REGISTER again and the answering,
with the limits listed in its section. The UIM authenticate layout (target TLV 0x01; TLV 0x02 = context,
16-bit length, data) follows the public QMI UIM definitions; libqmi does not model this message.
The LTE system info layout of `-N` follows libqmi's `nas.json` ("LTE System Info v2", TLV 0x19).
