#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Runs one measurement on the phone's development root shell and keeps its result lines.
#
#   tools/perf/run.sh <label> <measurement> [PERF_<NAME>=<value> ...]
#   tools/perf/run.sh --print <measurement> [PERF_<NAME>=<value> ...]
#
# measurement: boot | launch | memory | cpu | ui | battery | wakeups (see phone/<measurement>.sh for
# its settings). The settings, phone/lib.sh and phone/<measurement>.sh go to the phone as one script
# through tools/host-run/serial-cmd.sh, which needs the serial watcher (tools/host-run/watch.sh)
# running and the USB root shell of the development boot configuration.
# Only the "PERF ..." lines of the output are kept, in tools/perf/out/<label>/<measurement>-<n>.txt
# (BB2DROID_PERF_OUT names another folder than tools/perf/out); perf.py summarize then refreshes the
# CSV files and metrics.csv of that folder. --print writes the script to standard output and
# contacts nothing.
# PERF_TIMEOUT (host side only) overrides the seconds serial-cmd.sh waits for the end.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)

usage() { sed -n '5,20p' "$HERE/run.sh" >&2; exit 2; }

print=0
if [ "${1:-}" = --print ]; then
	print=1
	shift
	label=
else
	[ $# -ge 2 ] || usage
	label=$1
	shift
	case $label in "" | *[!A-Za-z0-9._-]* | .*) echo "run.sh: a label is letters, digits, '.', '_', '-'" >&2; exit 2 ;; esac
fi
[ $# -ge 1 ] || usage
m=$1
shift
case $m in boot | launch | memory | cpu | ui | battery | wakeups) ;; *) echo "run.sh: unknown measurement '$m'" >&2; usage ;; esac

timeout=
settings=
mode=
for a in "$@"; do
	k=${a%%=*}
	v=${a#*=}
	case $a in *=*) ;; *) echo "run.sh: '$a' is not NAME=value" >&2; exit 2 ;; esac
	case $k in
	PERF_TIMEOUT) timeout=$v; continue ;;
	PERF_ROOT) echo "run.sh: PERF_ROOT is for the host test only" >&2; exit 2 ;;
	PERF_[A-Z0-9_]*) ;;
	*) echo "run.sh: '$k' is not a PERF_ setting" >&2; exit 2 ;;
	esac
	case $k in *[!A-Z0-9_]*) echo "run.sh: bad name '$k'" >&2; exit 2 ;; esac
	case $v in *[!A-Za-z0-9\ ._,:/+-]*) echo "run.sh: '$k' has characters that are not allowed" >&2; exit 2 ;; esac
	settings="$settings: \"\${$k:=$v}\"
"
	[ "$k" = PERF_BATT_MODE ] && mode=$v
done

compose() {
	echo "# bb2droid perf: $m"
	printf '%s' "$settings"
	cat "$HERE/phone/lib.sh" "$HERE/phone/$m.sh"
}

if [ "$print" = 1 ]; then
	compose
	exit 0
fi

if [ -z "$timeout" ]; then
	case $m in
	boot | battery) timeout=180 ;;
	ui | wakeups) timeout=300 ;;
	cpu) timeout=600 ;;
	*) timeout=1800 ;;
	esac
fi
case $timeout in "" | *[!0-9]*) echo "run.sh: PERF_TIMEOUT is a number of seconds" >&2; exit 2 ;; esac

out=${BB2DROID_PERF_OUT:-$HERE/out}/$label
mkdir -p "$out" "$HERE/out/work"
name=$m
[ "$m" = battery ] && name=battery-${mode:-now}
n=1
while [ -e "$out/$name-$n.txt" ]; do n=$((n + 1)); done
script=$HERE/out/work/$name.sh
compose > "$script"
echo "run.sh: $m on the phone (timeout ${timeout} s) -> $out/$name-$n.txt" >&2
sh "$REPO/tools/host-run/serial-cmd.sh" "$script" "$timeout" | tr -d '\r' | grep '^PERF ' > "$out/$name-$n.txt"
rm -f "$script"
lines=$(wc -l < "$out/$name-$n.txt" | tr -d ' ')
if [ "$lines" = 0 ]; then
	rm -f "$out/$name-$n.txt"
	echo "run.sh: no result lines came back (is the watcher running, did the timeout pass?)" >&2
	exit 1
fi
echo "run.sh: $lines result lines" >&2
python3 "$HERE/perf.py" summarize "$out"
# the ranked summary of a wakeups result: perf.py wakeups <file>
if [ "$m" = wakeups ]; then python3 "$HERE/perf.py" wakeups "$out/$name-$n.txt"; fi
