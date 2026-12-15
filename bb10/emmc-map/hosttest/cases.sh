#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Runs inside the container started by build-and-run.sh (native Linux build of emmc-map against
# shim/shim.h). Logic test only: the eMMC partition is a sparse file and the file system is Linux's.
T=/t/emmc-map-linuxtest
V=/tmp/var
rm -rf $V /tmp/link-to-device /tmp/fake-user0 /tmp/fake-emode-* /tmp/out.txt /tmp/map.log
mkdir -p $V
pass=0; fail=0
# run <expected exit> <pattern that must appear> -- command...
run() {
    want=$1; pattern=$2; shift 3
    echo "### $*"
    "$@" > /tmp/out.txt 2>&1; got=$?
    cat /tmp/out.txt
    if [ "$got" = "$want" ] && grep -Eq -- "$pattern" /tmp/out.txt; then
        pass=$((pass + 1)); echo "### exit=$got PASS"
    else
        fail=$((fail + 1)); echo "### exit=$got FAIL (wanted exit=$want and /$pattern/)"
    fi
}
# also <pattern>: one more pattern the output of the last command must contain
also() {
    if grep -Eq -- "$1" /tmp/out.txt; then
        pass=$((pass + 1)); echo "### also /$1/ PASS"
    else
        fail=$((fail + 1)); echo "### also /$1/ FAIL"
    fi
}
# count <pattern> <number>: how many lines of the last output match
count() {
    got=$(grep -Ec -- "$1" /tmp/out.txt)
    if [ "$got" = "$2" ]; then
        pass=$((pass + 1)); echo "### count /$1/ = $got PASS"
    else
        fail=$((fail + 1)); echo "### count /$1/ = $got FAIL (wanted $2)"
    fi
}
# check <description> <shell condition>
check() {
    if sh -c "$2"; then
        pass=$((pass + 1)); echo "### $1 PASS"
    else
        fail=$((fail + 1)); echo "### $1 FAIL"
    fi
}
# crcok: the crc32 line of the last map matches the lines above it (zlib.crc32, as the host reads it)
crcok() {
    if python3 -I -c '
import sys, zlib
text = open("/tmp/out.txt").read()
body = text.split("MAP BEGIN\n", 1)[1].split("MAP END\n", 1)[0]
lines = body.splitlines(keepends=True)
want = lines[-1].split()[1]
got = "%08x" % zlib.crc32("".join(lines[:-1]).encode())
sys.exit(0 if want == got else 1)'; then
        pass=$((pass + 1)); echo "### crc32 PASS"
    else
        fail=$((fail + 1)); echo "### crc32 FAIL"
    fi
}

echo "===== usage ====="
run 1 'RESULT rc=1 usage' -- $T
run 1 'unknown command' -- $T frob
run 1 'between 1 and 8 files' -- $T map
run 1 'usage: --offset' -- $T --offset 0 map $V/x.img
run 1 'usage: emmc-map prepare' -- $T prepare $V/x.img
run 6 'the log /dev/emmc/user0 is not a regular file' -- $T -l /dev/emmc/user0 map $V/x.img
run 6 'the log /tmp/var is not a regular file' -- $T -l $V map $V/x.img
ln -s /dev/null /tmp/link-to-device
run 6 'the log /tmp/link-to-device is not a regular file' -- $T -l /tmp/link-to-device map $V/x.img

echo "===== prepare ====="
run 0 'RESULT rc=0 prepared' -- $T prepare $V/system.img 4194304
also 'prepared /tmp/var/system.img bytes=4194304 inplace=1'
check 'system.img is 4 MiB' '[ "$(stat -c %s /tmp/var/system.img)" = 4194304 ]'
run 2 'create /tmp/var/system.img failed errno=17' -- $T prepare $V/system.img 4194304
run 1 'not a positive multiple of 512' -- $T prepare $V/x.img 1000
run 2 'pregrow failed errno=28' -- env BB2DROID_FAKE_NOSPACE=1 $T prepare $V/big.img 4096
check 'failed prepare leaves no file' '[ ! -e /tmp/var/big.img ]'
run 2 'emode-set failed' -- env BB2DROID_FAKE_NOEMODE=1 $T prepare $V/big.img 4096
check 'failed prepare leaves no file' '[ ! -e /tmp/var/big.img ]'
run 6 'on /dev/mmcsd0, not /dev/emmc/user0' -- env BB2DROID_FAKE_NODE=/dev/mmcsd0 $T prepare $V/big.img 4096
check 'refused prepare leaves no file' '[ ! -e /tmp/var/big.img ]'
run 0 'prepared' -- $T prepare $V/vendor.img 1048576

echo "===== map ====="
dd if=/dev/urandom of=$V/system.img bs=65536 count=64 conv=notrunc 2>/dev/null
dd if=/dev/urandom of=$V/vendor.img bs=65536 count=16 conv=notrunc 2>/dev/null
run 0 'RESULT rc=0 map' -- $T -l /tmp/map.log map $V/system.img
also '^BB2DROID-EMMC-MAP 1$'
also '^device /dev/emmc/user0 offset 2883584 size 27893760$'
also '^file system.img bytes 4194304 inplace 1$'
count '^extent system.img ' 2
also '^extent system.img 0 [0-9]+ 4096$'
also '^extent system.img 4096 [0-9]+ 4096$'
crcok
sed -n '/^MAP BEGIN$/,/^MAP END$/p' /tmp/out.txt > /tmp/first-map.txt
run 0 'RESULT rc=0 map' -- $T map $V/system.img
check 'the same file maps the same way twice' "sed -n '/^MAP BEGIN\$/,/^MAP END\$/p' /tmp/out.txt | diff /tmp/first-map.txt -"
run 0 'RESULT rc=0 map' -- cat /tmp/map.log

echo "===== verify ====="
run 0 'RESULT rc=0 map verified' -- $T verify $V/system.img $V/vendor.img
also 'verify system.img extents=2 compared=4194304 differing=0 differing_whole=0'
also 'verify vendor.img extents=2 compared=1048576 differing=0 differing_whole=0'
also '^file vendor.img bytes 1048576 inplace 1$'
crcok
run 3 'map does not match the eMMC' -- env BB2DROID_FAKE_CORRUPT=1 $T verify $V/system.img
also '/dev/emmc/user0 differs from file byte 0 on'
also 'differing=1 differing_whole=1'
count '^MAP BEGIN' 0

echo "===== partition offset ====="
run 3 'map does not match the eMMC' -- env BB2DROID_FAKE_PARTOFFSET=2883585 $T verify $V/system.img
also '/dev/emmc/uda0 differs from file byte 0 on'
also 'differing=0 differing_whole=[1-9]'
run 6 'partition offset or size unknown \(give --offset\)' -- env BB2DROID_FAKE_NOPARTENTRY=1 $T map $V/system.img
also 'partentry failed errno=25'
run 0 'map verified' -- env BB2DROID_FAKE_NOPARTENTRY=1 $T --offset 2883584 verify $V/system.img
also '^device /dev/emmc/user0 offset 2883584 size 27893760$'
run 3 'does not match' -- env BB2DROID_FAKE_NOPARTENTRY=1 $T --offset 2883600 verify $V/system.img
run 3 'map does not match the eMMC' -- env BB2DROID_FAKE_PARTOFFSET=7 $T --offset 2883584 verify $V/system.img
also 'differs from the driver.s 7; the driver.s value is used'

echo "===== sample ====="
run 0 'RESULT rc=0 map sampled' -- env BB2DROID_FAKE_FRAGMENT=1 BB2DROID_FAKE_CHUNK=8192 $T --sample 512 verify $V/system.img
also 'extents=512 compared=524288 differing=0 differing_whole=0'
run 3 'does not match' -- env BB2DROID_FAKE_FRAGMENT=1 BB2DROID_FAKE_CHUNK=4096 BB2DROID_FAKE_CORRUPT=1 $T --sample 1024 verify $V/system.img
run 1 'usage: --sample' -- $T --sample 100 verify $V/system.img

echo "===== fragmentation ====="
run 0 'map verified' -- env BB2DROID_FAKE_FRAGMENT=1 BB2DROID_FAKE_CHUNK=4096 $T verify $V/system.img
count '^extent system.img ' 1024
also 'extents=1024 compared=4194304 differing=0 differing_whole=0'
crcok
run 0 'prepared' -- $T prepare $V/userdata.img 16781312
run 6 'userdata.img has more than 4096 extents' -- env BB2DROID_FAKE_FRAGMENT=1 BB2DROID_FAKE_CHUNK=4096 $T map $V/userdata.img
run 0 'map verified' -- $T verify $V/userdata.img
count '^extent userdata.img ' 2

echo "===== refusals ====="
run 6 'maps past the end of /dev/emmc/user0' -- env BB2DROID_FAKE_PARTSIZE=1000 $T map $V/system.img
run 6 'not whole sectors' -- env BB2DROID_FAKE_UNALIGNED=1 $T map $V/system.img
run 6 'on /dev/mmcsd0, not /dev/emmc/user0' -- env BB2DROID_FAKE_NODE=/dev/mmcsd0 $T map $V/system.img
run 2 'mounted-on failed' -- env BB2DROID_FAKE_NOMOUNT=1 $T map $V/system.img
printf x > $V/odd.img
run 6 'odd.img is 1 bytes, not a whole number of sectors' -- $T map $V/odd.img
: > $V/empty.img
run 6 'not a whole number of sectors' -- $T map $V/empty.img
run 6 'not a regular file' -- $T map $V
run 2 'open /tmp/var/none.img failed errno=2' -- $T map $V/none.img
dd if=/dev/zero of=$V/plain.img bs=4096 count=4 2>/dev/null
run 0 'map verified' -- $T verify $V/plain.img
also '^file plain.img bytes 16384 inplace 0$'
run 1 'between 1 and 8 files' -- $T map $V/1 $V/2 $V/3 $V/4 $V/5 $V/6 $V/7 $V/8 $V/9

echo "===== space ====="
run 0 'space /tmp/var free=[0-9]+ total=[1-9][0-9]*' -- $T space $V
run 2 'statvfs /tmp/none failed errno=2' -- $T space /tmp/none

echo "HOSTTEST pass=$pass fail=$fail"
[ "$fail" = 0 ]
