// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// ims-reg: tries one IMS (VoLTE) registration from the phone and reports only the outcome.
//
// It runs on the Android root shell while the IMS packet data call is up: qmi-query's data command
// started it on its own QMUX device and rmnet interface and wrote the call's IPv4 address and DNS
// servers to a settings file (tools/modem-sim/qmi-query.c, write_env). One run:
//   1. Identity. UIM get card status finds the ISIM application; its IMPI (EF 6F02, read
//      transparent), home domain (EF 6F03, read transparent) and first IMPU (EF 6F04, linear fixed:
//      read record 1) are read on it. Without an ISIM, or when its files cannot be read, the IMPI,
//      the temporary IMPU and the home domain are derived from the USIM's IMSI (EF 6F07) and the
//      length of its network code (EF_AD 6FAD) as TS 23.003 says. Kept in memory only. With an
//      ISIM, also its service table (EF_IST 6F07, printed as flags) and its P-CSCF addresses
//      (EF_P-CSCF 6F09, linear fixed: read record 1, 2, ... TS 31.103 4.2.8).
//   2. Uplink. A policy rule "from <IMS address> lookup table 9050" (preference 9050) and in that
//      table a default entry through the IMS interface, through rtnetlink, for the length of the
//      run: Android's own rules would send packets from the IMS address out of the internet
//      interface. Sockets are bound to the IMS address only, not to an interface: the modem
//      delivers the IMS call's downlink on rmnet0.
//   3. P-CSCF, in this order: the P-CSCF the network gave by PCO, which qmi-query data -I writes to
//      the settings file (PCSCF4 addresses as they are, PCSCF_FQDN names by an A question; PCSCF6
//      is counted only, unless -6 asks for an IPv6 run, see below); the EF_P-CSCF entries (IPv4 as it
//      is, an FQDN by an A question); the home domain by DNS NAPTR, SRV, A (RFC 3263); the 3GPP
//      default domain from the IMSI when the home domain came from the ISIM and differs. Asked of
//      the IMS call's DNS servers. -p skips this.
//   4. REGISTER without protection (TS 24.229 5.1.1.2): Authorization with the IMPI and empty
//      nonce and response, Security-Client (ipsec-3gpp, hmac-sha-1-96 and hmac-md5-96, aes-cbc and
//      null, the two protected ports and SPIs of this run), Supported path and sec-agree, Require
//      and Proxy-Require sec-agree, +sip.instance and the MMTel ICSI in the Contact, Expires.
//      UDP, or TCP when the message is longer than 1300 bytes, when DNS offers only TCP, when the
//      answer is 513, or with -T tcp. With -N, just before it, NAS get system info on a NAS client
//      of its own (released at once) gives the LTE cell, and every REGISTER of the run carries
//      P-Access-Network-Info: 3GPP-E-UTRAN-FDD; utran-cell-id-3gpp=<MCC><MNC><TAC><ECI>; without a
//      usable LTE cell the run goes on without it.
//   5. 401: the nonce is base64(RAND 16 || AUTN 16 [|| server data]) (RFC 3310). UIM authenticate
//      runs it: IMS AKA context on the ISIM, else 3G context on the USIM. A sync failure (AUTS) is
//      answered with auts and an empty password, once. With RES as the password the digest
//      response is computed (RFC 2617, RFC 3310); with CK and IK four ESP transport-mode SAs and
//      their four policies are set up through XFRM netlink (TS 33.203 7.1, keys by Annex H:
//      hmac-md5-96 IK, hmac-sha-1-96 IK || 32 zero bits, aes-cbc CK); then the REGISTER goes
//      again, protected, from the protected client port to the P-CSCF's protected server port,
//      with Security-Verify.
//   6. After the final answer to that REGISTER (or -t seconds): on 200 a de-REGISTER (Expires 0)
//      over the same SAs unless -k; then the policies and SAs, the rule and the table entry this
//      run made are removed, the UIM client is given back and every socket is closed. Also on
//      errors and on SIGINT, SIGTERM, SIGHUP and SIGQUIT. The SAs and policies also carry a hard
//      lifetime (-t plus five minutes) in case the program is killed; -C removes a rule and table
//      entry a killed run left.
//
// Output: one item per line, "IMSR <step> key=value ...", last line "IMSR RESULT rc=<n> <word>".
// Every printed value is a word from this file or a number of at most six digits (a longer
// number prints as '#'). Never printed or written: the IMSI, IMPI, IMPU, home domain, phone
// numbers, DNS names, IP addresses (also those of EF_P-CSCF and the PCO), RAND, AUTN, RES, CK,
// IK, AUTS, nonces, digest values, SPIs, the instance ID, the serving cell's MCC, MNC, TAC and cell
// ID, the P-Access-Network-Info value and message bodies. SIP answers are reported by
// status code and a word from this file (never the reason phrase); -v adds the names of the
// header fields of each answer (letters and '-' only; anything else prints as "other").
// -v is the exception to "a word from this file": it also prints the status line and, per header
// field, either its value (the fields that explain a refusal: Reason, Warning, Server, Retry-After,
// CSeq, Content-Length and the like; the mechanism names of Security-Server; the scheme, algorithm
// and qop of a challenge) or only its length (every other field). A word of a printed value that
// could hold an identifier prints as '#' (o_shown).
//
// Options that change the REGISTER: -A adds a User-Agent header field; -D replaces the card's home
// domain (Request-URI, realm and uri of the first Authorization, the part after '@' of the IMPU).
//
// IPv6: with -6 (the PCO's first IPv6 P-CSCF, PCSCF6 of the settings file) or an IPv6 -p, the
// first REGISTER goes over IPv6 from the call's IPv6 address (IPV6 of the settings file): UDP or
// TCP, Via and Contact with the address in brackets, the rule and table entry IPv6 ones. A 401
// ends such a run (rc 13): the SAs over IPv6 are not written, so nothing is run on the card.
//
// What it may send to the modem (the allow-list below, checked by q_send): CTL get client ID (for
// UIM; for NAS only with -N), CTL release client ID (its own), UIM get card status, UIM read
// transparent, UIM read record, UIM authenticate and, with -N only, NAS get system info. Nothing
// that writes to the card or changes the modem. -u (USIM only) sends no card status and no read
// record. XFRM: it creates only SAs with the SPIs it chose (EEXIST stops it: nothing is replaced)
// and only policies whose selectors carry the ports it bound, and it deletes exactly those, by SPI
// and by selector. rtnetlink: one rule and one table entry
// (CREATE|EXCL), deleted by preference, source and table, and by table and interface.
//
// The parts ims-call.c also uses (the card, DNS, the REGISTER, the SAs, the rule and table entry,
// the options) are in ims-common.h; this file holds the run.
//
// With -DIMS_REG_HOST the same file builds for a computer (hosttest/): the QMUX device is a Unix
// datagram socket ("unix:<path>"), the DNS port can be moved (--dns-port; the SIP port of
// address-only P-CSCFs by -P, as on the phone), and the XFRM and rtnetlink requests are written as hex to files
// (--xfrm-log, --rtnl-log) instead of going to a kernel, each answered "done" (or an error with
// --xfrm-fail N, --rtnl-fail N); the interface index is 7.


#include "ims-common.h"

static int run(void) { return finish(do_register()); }

static int usage(void)
{
    o_begin("usage [-d /dev/smdcntlN] [-e ENV] [-i IFACE] [-p IPV4[:PORT] | -p IPV6 | -p [IPV6]:PORT] [-P PORT] [-6] "
            "[-T udp|tcp] [-t SECONDS] [-x EXPIRES] [-m IMEI_FILE] [-A USER_AGENT] [-D DOMAIN] [-u] [-N] [-k] [-v] "
            "| -C [-6] [-i IFACE]");
    o_end();
    return result(RC_USAGE);
}

static int parse_args(int argc, char **argv) { return parse_args_with(argc, argv, 0); }

int main(int argc, char **argv)
{
#ifdef IMS_REG_HOST
    if (argc < 2) // the host build has no defaults that exist: its device is a socket
        return usage();
#endif
    if (!parse_args(argc, argv))
        return usage();
    return O.cleanup ? cleanup_only() : run();
}
