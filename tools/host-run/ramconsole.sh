#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# After Linux has stopped (watchdog or reboot) and BB10 is back: read the Linux RAM console
# (0x40000 bytes at 0xBFF3B000, inside the preserved-memory window 0xBFEFB000+0x80000) and
# decode it.
# usage: ramconsole.sh <out.txt> [N]   N = suffix for this boot's trusted pmem-object copy (default 70)
# Output goes through filter_log (common.sh) before it is written; the raw read is removed.
. "$(dirname "$0")/common.sh"
OUT=$1; N=${2:-70}
[ -n "$OUT" ] || { sed -n '5,9p' "$SELF"; exit 2; }
need_ssh
"$RSSH" "cd /var/rootdata/bb2droid; rm -f pmem-object.r*; s=pmem-object.up; [ -f \$s ] || s=pmem-object; cp \$s pmem-object.r$N; chmod 755 pmem-object.r$N; /proc/boot/pathtrust \"!/var/rootdata/bb2droid/pmem-object.r$N\"" </dev/null
offs=$(python3 -c "print(' '.join('%x'%o for o in range(0x40000,0x80000,0x1000)))")
"$RSSH" "cd /var/rootdata/bb2droid; for o in $offs; do ./pmem-object.r$N read pa:bfefb000:80000 \$o 1000 2>&1 | grep 'read +'; done" </dev/null > "$HOST/rc.hex" 2>/dev/null
python3 - "$HOST/rc.hex" "$HOST/rc.txt" <<'PY'
import re, struct, sys
b = bytearray()
for l in open(sys.argv[1], errors='replace'):
    m = re.match(r'PMEM read \+0x[0-9a-f]+: ((?:[0-9a-f]{2} ?)+)', l)
    if m:
        b += bytes.fromhex(m.group(1).replace(' ', ''))
start, size = struct.unpack('<II', b[4:12])
d = b[12:]
# The buffer has wrapped when the write position is not at the end of what was written (fork: with ECC
# the data area is smaller than the window, so "size close to the window" missed a wrapped buffer).
t = (d[start:size] + d[:start]) if start < size or size >= len(d) - 16 else d[:size]
# Bytes that are not printable text (a line cut by the restart, a corrupted header) are shown as '?',
# so that the line filter does not take the whole file for binary data and drop it (fork).
open(sys.argv[2], 'w').write(''.join(ch if ch in '\n\t' or 32 <= ord(ch) < 127 else '?' for ch in t.decode('latin1')))
print('ram console', start, size)
PY
filter_log "$HOST/rc.txt" > "$OUT"
rm -f "$HOST/rc.hex" "$HOST/rc.txt"
echo "written $OUT ($(wc -l < "$OUT") lines)"
