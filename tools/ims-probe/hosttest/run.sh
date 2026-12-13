#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Host test of tools/ims-probe. Does not contact a phone. macOS or Linux, Python 3.8 or newer, a C
# compiler (CC, default cc).
#
#   sh tools/ims-probe/hosttest/run.sh
#
#   1. Syntax: sh -n, ksh -n, dash -n (those found) of this script and of codecs.sh, bash -n of
#      build.sh, a parse of the Python files (no bytecode written).
#   2. milenage.py: AES-128 against FIPS 197 and Milenage against TS 35.208 test sets 1 and 2.
#   3. test_ims_reg.py: ims-reg built for the computer (cc -DIMS_REG_HOST) against fake_ims.py's
#      card (tools/modem-sim's simulated QMUX device with UIM card status, read, authenticate),
#      DNS server and P-CSCF on loopback: ISIM and USIM registrations, P-CSCF from EF_P-CSCF (FQDN
#      and IPv4 entries), the home and the default domain, sync failure, MAC failure, algorithm
#      choice, UDP and TCP, a TCP connection closed by the P-CSCF after the 200 or on the
#      de-REGISTER, -P, 423, 513, provisional answers, refusals, time-outs, a signal, XFRM and
#      rule failures, -C, -N (P-Access-Network-Info from NAS get system info), -v (shown and
#      hidden values), -A, -D, IPv6 (-6, -p with an IPv6 address: Via, Contact, the stop after
#      the 401); the digest,
#      Security-Verify, the XFRM requests (keys, SPIs, ports) and the rule and table entry
#      checked; no identifier in the output; the source rules.
#   4. test_ims_call.py: ims-call built the same way against fake_call.py's P-CSCF and called
#      party: the registration kept (REGISTER again answered 200, or 401 and a move to new SAs),
#      the reg event SUBSCRIBE and NOTIFY, requests of the network answered, one call (answered,
#      busy, not answered and cancelled, a reliable 183 and PRACK, BYE from the other side, the
#      timer refreshed by UPDATE or INVITE, a repeated 200, the TCP connection closed while
#      ringing or after the ACK, UDP, a signal), RTP sent back by the other side in both payload
#      formats of RFC 4867 with the storage-format files compared byte for byte, mode-set and
#      CMR, comfort noise, no RTP received; the result codes; no identifier in the output.
#      Sound encoded and decoded by the program (the codecs of third_party/, built by codecs.sh):
#      WAV files of 8, 16, 44.1 and 48 kHz sent as AMR-WB and AMR in both payload formats, with
#      and without DTX, the mode chosen from the answer's set, -b and the codec mode request;
#      what comes back decoded to a WAV file and compared with what was sent; packets lost and
#      out of order; -a on the sound card ims-audio.h simulates: the microphone's sound reaches
#      the other side and comes back to the earpiece, the controls set and set back in order, a
#      stream that is busy, an underrun, a control changed by another program, the settings file.
#   5. test_imsd.py: imsd built the same way against fake_mt.py's P-CSCF, called party and
#      caller, driven over its control socket: the snapshot a client gets, two clients at once,
#      input that is no command, a line that is too long, more clients than places, -X; calls the
#      client starts (DTMF as RFC 4733 events, mute, the loudspeaker and the volume, hold and
#      resume, a refusal, a hidden number, no answer, no sound from the other side, a second call
#      after the first); calls to the phone over UDP and TCP (answered, ended by each side,
#      cancelled, the INVITE sent again, rejected, held by the caller, another INVITE meanwhile,
#      what cannot be a call, nobody listening, a 200 without its ACK), the preconditions of
#      RFC 3312 as a table with PRACK and UPDATE, a reliable 180; the registration refreshed with
#      and without a new challenge, ended by the network, refused, given up on "deregister" and
#      made again on "register", the data call down and up again; the emergency list; no
#      identifier in the output.
#   6. media_test.c (ims-call.c with another main): WAV parsing, the sample rate converter, every
#      mode of both codecs on two signals, DTX, frames that did not arrive, the buffer of
#      received frames.
#   7. The ARM build: when the NDK is there, build.sh (two identical builds of ims-reg, of
#      ims-call and of imsd, static ELF checks).
# Output under tools/ims-probe/out/work/hosttest/. Last line HOSTTEST pass=<n> fail=<m>.

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
TOP=$(cd "$HERE/.." && pwd)
ROOT=$(cd "$TOP/../.." && pwd)
W=$TOP/out/work/hosttest
host=$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64
NDK=${BB2DROID_NDK_BIN:-$ROOT/local/android-ndk-r23c/toolchains/llvm/prebuilt/$host/bin}
passes=0
fails=0

ok() { echo "ok   $1"; passes=$((passes + 1)); }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

[ -n "$W" ] && rm -rf "$W"
mkdir -p "$W"

# ---------- 1. syntax ----------
for s in sh ksh dash; do
	if command -v "$s" > /dev/null 2>&1; then
		check "$s -n hosttest/run.sh" "$s -n '$HERE/run.sh'"
		check "$s -n codecs.sh" "$s -n '$TOP/codecs.sh'"
	fi
done
if command -v bash > /dev/null 2>&1; then
	check "bash -n build.sh" "bash -n '$TOP/build.sh'"
fi
check "Python files parse" \
	"python3 -I -B -c 'import ast, sys; [ast.parse(open(f).read(), f) for f in sys.argv[1:]]' '$HERE/milenage.py' '$HERE/fake_ims.py' '$HERE/fake_call.py' '$HERE/fake_mt.py' '$HERE/test_ims_reg.py' '$HERE/test_ims_call.py' '$HERE/test_imsd.py'"

# ---------- 2. AES and Milenage ----------
check "milenage.py: FIPS 197 and TS 35.208 sets 1, 2" "python3 -I -B '$HERE/milenage.py' > '$W/milenage.txt' 2>&1"

# ---------- 3. tests ----------
if python3 -I -B "$HERE/test_ims_reg.py" "$W" > "$W/tests.txt" 2>&1; then
	ok "test_ims_reg.py ($(sed -n 's/^Ran \([0-9]*\) tests* .*/\1/p' "$W/tests.txt") tests)"
else
	bad "test_ims_reg.py (see $W/tests.txt)"
	tail -30 "$W/tests.txt"
fi

if python3 -I -B "$HERE/test_ims_call.py" "$W" > "$W/tests-call.txt" 2>&1; then
	ok "test_ims_call.py ($(sed -n 's/^Ran \([0-9]*\) tests* .*/\1/p' "$W/tests-call.txt") tests)"
else
	bad "test_ims_call.py (see $W/tests-call.txt)"
	tail -30 "$W/tests-call.txt"
fi

if python3 -I -B "$HERE/test_imsd.py" "$W" > "$W/tests-imsd.txt" 2>&1; then
	ok "test_imsd.py ($(sed -n 's/^Ran \([0-9]*\) tests* .*/\1/p' "$W/tests-imsd.txt") tests)"
else
	bad "test_imsd.py (see $W/tests-imsd.txt)"
	tail -30 "$W/tests-imsd.txt"
fi

# ---------- 4. sound ----------
if [ -x "$W/media_test" ] && "$W/media_test" selftest > "$W/media.txt" 2>&1; then
	ok "media_test.c ($(grep -c '^ok ' "$W/media.txt") checks)"
else
	bad "media_test.c (see $W/media.txt)"
	grep -v '^ok ' "$W/media.txt" 2> /dev/null | tail -30
fi

# ---------- 5. ARM build ----------
if [ -x "$NDK/clang" ]; then
	if bash "$TOP/build.sh" > "$W/build.txt" 2>&1; then
		ok "build.sh: two identical builds, static ARM checks"
	else
		bad "build.sh (see $W/build.txt)"
	fi
else
	echo "skip ARM build: no NDK at $NDK"
fi

echo "HOSTTEST pass=$passes fail=$fails"
[ "$fails" = 0 ]
