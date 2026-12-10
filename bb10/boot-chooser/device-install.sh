#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Phone-side installer of the boot chooser and its app. A phone script: it is fed on standard input to a BB10 root
# shell. Normally the host-side install.sh (or the app's install.sh) runs it.
#
# Modes (first argument of `sh -s <mode>`):
#   install      what install.sh runs after uploading the files
#   app          what the boot chooser app's install.sh runs
#   app-remove   removes only the app
#   bundle       (fork, internal storage) replaces only state/boot.bundle and state/emmc.map, the bundle that carries
#                this phone's eMMC map and that map; their lines in data/sums are rewritten, nothing else changes
#   check        changes nothing, only reports
# Precondition: the host has uploaded the files and a manifest (name=sha256:size, sha256-file.cksum=cksum:size) to
#   /var/addons/bb2droid/stage/ (0700 root).
# What install does (it writes only inside /var/addons/bb2droid, and deletes a leftover /var/rootdata/bb2droid/chooser-tzwdt.txt):
#   1. Creates the folders /var/addons/bb2droid, data, init and state as 0700 root and verifies them.
#   2. Checks sha256-file by cksum, places it as data/sha256-file and registers and queries it with pathtrust **before its first
#      execution** (a file whose execution was attempted while untrusted stays refused for that boot, even if it is
#      registered later).
#   3. Compares the other files against the manifest with that sha256-file's sha256, places them as new inodes, then
#      registers and queries them.
#   4. Writes data/sums (expected sha256 values), data/trusted (registered by btool at every boot) and
#      data/trusted.full (for disable/enable).
#   5. state/settings is created from settings.example only when missing (armed=0). state/boot.bundle and marker.key are
#      replaced when uploaded.
#   Fork, internal storage: when the manifest names emmc-map, that tool is placed, registered and listed like the
#   others (data/emmc-map); state/emmc.map, the verified map, is replaced when uploaded and otherwise carried on like the
#   bundle.
# What app does: compares boot-chooser.bar in the stage folder by sha256 -> puts it directly under /var/rootdata/bb2droid-install as
#   one file, mode 0666 -> writes the installer job object /pps/system/installer/upd/current/job.boot-chooser.bar in one
#   go and chmods it 666 -> waits for the result -> records the gid of /apps/<dname> in state/app -> restarts serve. An
#   installed app is overwritten under the same Package-Id. The version comes from bar-descriptor.xml.
# This script does not run the boot flow. Success: last line "CHOOSER install OK ..." / "CHOOSER app OK ...".
#   Failure: "CHOOSER install FAIL ..." and exit code 1.
# Commands not used (missing on the phone): printf, head, tr, od, xargs, find, grep -o, sed -E.

main() {
PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/base/bin
export PATH
umask 077

A=/var/addons/bb2droid
DATA=$A/data
S=$A/state
STG=$A/stage
MAN=$STG/manifest
PT=/proc/boot/pathtrust
SUMT=$DATA/sha256-file
JOBD=/pps/system/installer/upd/current
APPID=org.bb2droid.bootchooser
TOOLS="handoff-loader pmem-object tzwdt-state physmem-read"
NL='
'
mode=${1:-check}

say() { print -r - "CHOOSER $*"; }
die() { say "$mode FAIL $*"; exit 1; }
sum_of() { cksum < "$1" 2>/dev/null | awk '{print $1 ":" $2}'; }
sha_of() { "$SUMT" "$1" 2>/dev/null < /dev/null | awk '$1 == "SHA256FILE" && index($2, "sha256=") == 1 && index($3, "size=") == 1 { print substr($2, 8) ":" substr($3, 6) }'; }
man_get() { awk -v k="$1" '{ i = index($0, "="); if (i > 1 && substr($0, 1, i - 1) == k) v = substr($0, i + 1) } END { print v }' "$MAN" 2>/dev/null; }
kv() { [ -r "$1" ] || return 0; awk -v k="$2" '{ i = index($0, "="); if (i > 1 && substr($0, 1, i - 1) == k) v = substr($0, i + 1) } END { print v }' "$1"; }
perm_of() { ls -ldn "$1" 2>/dev/null | awk 'NR == 1 { print $1 " " $3 " " $4 }'; }
root_dir() { # create the folder as 0700 root and verify
	[ -d "$1" ] || mkdir -p "$1" || die "could not create $1"
	chown 0:0 "$1"; chmod 700 "$1"
	case $(perm_of "$1") in "drwx------ 0 "*) ;; *) die "permissions of $1 are $(perm_of "$1") (must be drwx------ root)" ;; esac
}
pps_val() { cat "$1" 2>/dev/null | awk -v k="$2" '{ l = $0; if (substr(l, 1, 1) == "[") { b = index(l, "]"); if (b > 0) l = substr(l, b + 1) } i = index(l, ":"); if (i == 0) next; if (substr(l, 1, i - 1) != k) next; r = substr(l, i + 1); j = index(r, ":"); print substr(r, j + 1); exit }'; }

[ "$(ls -ldn /proc/$$/as 2>/dev/null | awk '{print $3}')" = 0 ] || die "not a root shell"
# while the Android flow is running, tools, bundle and sums are not changed (this prevents a launch with a bundle that was never rehearsed)
flow_running() { [ -s "$S/run.pid" ] && kill -0 "$(awk 'NR == 1 { print $1 }' "$S/run.pid")" 2>/dev/null; }

# place one file as a new inode: $1 source, $2 destination, $3 mode. Afterwards the sha256 is checked again ($4 expected value; if empty, cksum $5)
place() {
	[ -f "$1" ] || die "$1 is missing"
	rm -f "$2.new"
	cp "$1" "$2.new" || die "could not create $2.new"
	chown 0:0 "$2.new"; chmod "$3" "$2.new"
	if [ -n "$4" ]; then
		[ "$(sha_of "$2.new")" = "$4" ] || die "the sha256 of the copy $2.new differs"
	else
		[ "$(sum_of "$2.new")" = "$5" ] || die "the cksum of the copy $2.new differs"
	fi
	rm -f "$2"
	mv -f "$2.new" "$2" || die "could not move to $2"
}
# register and query before the first execution (a file whose execution was attempted while untrusted is refused for
# the rest of that boot, even when it is registered afterwards)
register() {
	$PT "!$1" > /dev/null 2>&1
	r=$?
	$PT -t "$1" > /dev/null 2>&1
	q=$?
	say "$mode register $1 rc=$r query=$q"
	[ "$q" = 0 ] || die "trust query of $1 is $q (must be 0)"
}
# does the staged file match sha256:size in the manifest
staged_ok() {
	w=$(man_get "$1")
	[ -n "$w" ] || die "$1 is not in the manifest"
	h=$(sha_of "$STG/$1")
	[ "$h" = "$w" ] || die "$1 sha256 ${h:-unreadable} differs from manifest $w"
}
stage_ok() {
	case $(perm_of "$STG") in "drwx------ 0 "*) ;; *) die "permissions of $STG are $(perm_of "$STG") (the host-side install.sh creates it as 0700 root)" ;; esac
	[ -f "$MAN" ] || die "$MAN is missing. Use install.sh on the host"
}

if [ "$mode" = check ]; then
	say "check $(date '+%Y-%m-%d %H:%M:%S')"
	for d in "$A" "$DATA" "$A/init" "$S"; do say "check $(perm_of "$d") $d"; done
	ls -ln "$DATA" "$A/init" "$S" 2>&1 | awk '{ print "  " $0 }'
	# sha256-file runs only after its trust query succeeds
	if [ -x "$SUMT" ] && $PT -t "$SUMT" > /dev/null 2>&1; then
		for f in boot-chooser.sh $TOOLS; do
			[ -f "$DATA/$f" ] || { say "check $f missing"; continue; }
			$PT -t "$DATA/$f" > /dev/null 2>&1
			say "check $f sha256=$(sha_of "$DATA/$f") trusted=$? sums=$(kv "$DATA/sums" "$f")"
		done
		[ -f "$S/boot.bundle" ] && say "check bundle sha256=$(sha_of "$S/boot.bundle") sums=$(kv "$DATA/sums" bundle)"
	fi
	$PT -t "$SUMT" > /dev/null 2>&1; say "check sha256-file cksum=$(sum_of "$SUMT") trusted=$? sums=$(kv "$DATA/sums" sha256-file)"
	[ -f "$DATA/trusted" ] && say "check trusted: $(awk '{ printf "%s ", $0 }' "$DATA/trusted")"
	[ -f "$S/settings" ] && say "check config: $(awk '/^[a-z]/ { printf "%s ", $0 }' "$S/settings")"
	[ -f "$S/app" ] && say "check app: $(awk '{ printf "%s ", $0 }' "$S/app")"
	[ -f "$S/marker.key" ] && say "check marker.key $(perm_of "$S/marker.key")"
	exit 0
fi

# ---------------------------------------------------------------- app
if [ "$mode" = app ] || [ "$mode" = app-remove ]; then
	for d in "$A" "$DATA" "$S"; do case $(perm_of "$d") in "drwx------ 0 "*) ;; *) die "permissions of $d are $(perm_of "$d"). Install the add-on first (install.sh)" ;; esac; done
	[ -x "$SUMT" ] && $PT -t "$SUMT" > /dev/null 2>&1 || die "sha256-file is missing or not trusted. Install the add-on first"
	[ "$(sum_of "$SUMT")" = "$(kv "$DATA/sums" sha256-file)" ] || die "sha256-file cksum differs from sums"
	J=$JOBD/job.boot-chooser.bar
	# write the installer job object and wait for the result line
	job_run() { # job text -> JOB_RES
		# The whole job is written in one go and the object is made mode 666: writing an empty line first, setting 0:88 660
		# and appending afterwards got no result within 60 s on the phone.
		rm -f "$J"
		print -r - "$1" > "$J" || die "could not create $J"
		chmod 666 "$J"
		n=0; JOB_RES=
		while [ $n -lt 180 ]; do
			/usr/bin/sleep 1
			JOB_RES=$(pps_val "$J" result)
			[ -n "$JOB_RES" ] && break
			n=$((n + 1))
		done
		say "$mode installer job($n s): $(cat "$J" 2>/dev/null | awk '{ printf "%s | ", $0 }')"
		rm -f "$J"
	}
	if [ "$mode" = app-remove ]; then
		pkg=$(kv "$S/app" pkgid); dn=$(kv "$S/app" dname)
		case $pkg in testDev_*) ;; *) die "no Package-Id in state/app (the app is not installed, or there is no record)" ;; esac
		case $pkg$dn in *[!A-Za-z0-9._]*) die "characters that are not allowed in state/app" ;; esac
		print -r - "msg::terminateApp${NL}dat::$dn${NL}id::bb2droid" >> /pps/system/navigator/control 2>/dev/null
		job_run "action::uninstall${NL}package_id::$pkg"
		case $JOB_RES in success) ;; *) die "uninstall job result=${JOB_RES:-none} (the app can also be deleted from the BB10 home screen by holding its icon)" ;; esac
		[ -d "/apps/$dn" ] && die "/apps/$dn is still there"
		rm -f "$S/app"
		sh "$DATA/boot-chooser.sh" serve-restart > /dev/null 2>&1
		say "app-remove OK $(date '+%Y-%m-%d %H:%M:%S')"
		exit 0
	fi
	flow_running && die "the Android flow is running. Try again when it has ended"
	stage_ok
	staged_ok boot-chooser.bar
	dn=$(man_get app.dname); pkg=$(man_get app.pkgid)
	case $dn in "$APPID".testDev_*) ;; *) die "manifest dname is unexpected: $dn" ;; esac
	[ "$dn" = "$APPID.$pkg" ] || die "dname and Package-Id do not match"
	case $dn in *[!A-Za-z0-9._]*) die "characters that are not allowed in the dname" ;; esac
	# The installer service (uid 88) must be able to read the BAR, and what works on the phone is narrow: /tmp is a link to
	# /dev/shmem where no folder can be made; a BAR in /var/tmp or in a sub-folder of /var/rootdata/bb2droid-install gets no answer for
	# over 60 s; a file directly under /var/rootdata/bb2droid-install is installed within seconds, but only with mode 0666 (with 0644 the
	# installer stays silent for 180 s - it seems to want write permission on the BAR). So: one file, mode 0666, its sha256
	# compared again after the copy, deleted after the installation. Remaining risk: if the parent folders are writable by
	# anyone, the file could be swapped between the comparison and the installation - the permissions are printed below.
	# The stock installer gives no result when the path is long: on the phone a 61-character path got no answer in 180 s,
	# the same file under paths of 24, 37 and 48 characters was installed within 2 s. Keep this at 47 characters at most.
	TB=/var/rootdata/bb2droid-install/bc.$$.bar
	say "app parents of the temporary BAR file: $(perm_of /var/rootdata/bb2droid-install) / $(perm_of /var/rootdata)"
	[ -d /var/rootdata/bb2droid-install ] || { mkdir /var/rootdata/bb2droid-install && chmod 755 /var/rootdata/bb2droid-install; } || die "could not create /var/rootdata/bb2droid-install"
	rm -f "$TB"
	cp "$STG/boot-chooser.bar" "$TB" && chmod 666 "$TB" || { rm -f "$TB"; die "copying the BAR failed"; }
	[ "$(sha_of "$TB")" = "$(man_get boot-chooser.bar)" ] || { rm -f "$TB"; die "the sha256 of the BAR copy differs"; }
	job_run "action::install${NL}package_location::$TB${NL}extras::"
	rm -f "$TB"
	case $JOB_RES in success) ;; *) die "install job result=${JOB_RES:-none}" ;; esac
	ag=$(ls -ldn "/apps/$dn" 2>/dev/null | awk 'NR == 1 { print $3 " " $4 }')
	say "app /apps/$dn: ${ag:-missing}"
	g=${ag#* }
	case $ag in "89 "9[0-9][0-9]) ;; *) die "owner and group of /apps/$dn differ from the expected 89 900..999: ${ag:-missing}" ;; esac
	{
		print -r - "dname=$dn"
		print -r - "pkgid=$pkg"
		print -r - "gid=$g"
		print -r - "bar=$(man_get boot-chooser.bar)"
		print -r - "t=$(date '+%Y-%m-%d %H:%M:%S')"
	} > "$S/app.new" && chmod 600 "$S/app.new" && mv -f "$S/app.new" "$S/app"
	rm -rf "$STG"
	sync
	sh "$DATA/boot-chooser.sh" serve-restart > /dev/null 2>&1
	/usr/bin/sleep 2
	say "app serve: $(sh "$DATA/boot-chooser.sh" log 4 | awk '{ printf "%s | ", $0 }')"
	say "app channel: $(perm_of /pps/services/bb2droid/request) / $(perm_of /pps/services/bb2droid/status)"
	say "app OK $(date '+%Y-%m-%d %H:%M:%S') - 'Boot Chooser' on the home screen. To launch it over SSH: print \"msg::launchApp\\\\nid::x\\\\ndat::$dn\" >> /pps/system/navigator/control"
	exit 0
fi

# ---------------------------------------------------------------- bundle (fork, internal storage)
if [ "$mode" = bundle ]; then
	flow_running && die "the Android flow is running (pid $(awk 'NR == 1 { print $1 }' "$S/run.pid")). Run sh $DATA/boot-chooser.sh cancel, then try again"
	for d in "$A" "$DATA" "$S"; do case $(perm_of "$d") in "drwx------ 0 "*) ;; *) die "permissions of $d are $(perm_of "$d"). Install the add-on first" ;; esac; done
	stage_ok
	[ -x "$SUMT" ] && $PT -t "$SUMT" > /dev/null 2>&1 || die "sha256-file is missing or not trusted. Install the add-on first"
	[ "$(sum_of "$SUMT")" = "$(kv "$DATA/sums" sha256-file)" ] || die "sha256-file cksum differs from sums"
	[ -f "$DATA/sums" ] || die "there is no data/sums. Install the add-on first"
	staged_ok boot.bundle
	staged_ok emmc.map
	place "$STG/boot.bundle" "$S/boot.bundle" 600 "$(man_get boot.bundle)"
	place "$STG/emmc.map" "$S/emmc.map" 600 "$(man_get emmc.map)"
	awk 'index($0, "bundle=") != 1 && index($0, "emmc.map=") != 1 { print }' "$DATA/sums" > "$DATA/sums.new" || die "could not write data/sums.new"
	print -r - "bundle=$(man_get boot.bundle)" >> "$DATA/sums.new"
	print -r - "emmc.map=$(man_get emmc.map)" >> "$DATA/sums.new"
	chmod 600 "$DATA/sums.new"
	mv -f "$DATA/sums.new" "$DATA/sums" || die "could not move to data/sums"
	rm -rf "$STG"
	sync
	say "bundle bundle sha256:size=$(man_get boot.bundle) emmc.map sha256:size=$(man_get emmc.map)"
	say "bundle OK $(date '+%Y-%m-%d %H:%M:%S')"
	exit 0
fi

[ "$mode" = install ] || die "usage: sh -s install | app | app-remove | bundle | check"
flow_running && die "the Android flow is running (pid $(awk 'NR == 1 { print $1 }' "$S/run.pid")). Run sh $DATA/boot-chooser.sh cancel, then try again"
say "install begin $(date '+%Y-%m-%d %H:%M:%S')"
root_dir "$A"; root_dir "$DATA"; root_dir "$A/init"; root_dir "$S"
stage_ok
# the eMMC map tool travels with the other tools when the installation is on the internal storage
[ -n "$(man_get emmc-map)" ] && TOOLS="$TOOLS emmc-map"

# sha256-file: checked by cksum (the transfer is SSH, the stage folder 0700 root) -> placed and registered before its first execution
qw=$(man_get sha256-file.cksum)
[ -n "$qw" ] && [ "$(sum_of "$STG/sha256-file")" = "$qw" ] || die "sha256-file cksum $(sum_of "$STG/sha256-file") differs from manifest ${qw:-none}"
place "$STG/sha256-file" "$SUMT" 755 "" "$qw"
register "$SUMT"
[ "$(man_get sha256-file)" = "$(sha_of "$SUMT")" ] || die "sha256-file computes its own sha256 differently from the manifest (did it fail to run?) $(sha_of "$SUMT")"

for f in boot-chooser.sh start.sh settings.example $TOOLS; do staged_ok "$f"; done
place "$STG/boot-chooser.sh" "$DATA/boot-chooser.sh" 755 "$(man_get boot-chooser.sh)"
register "$DATA/boot-chooser.sh"
place "$STG/start.sh" "$A/init/start.sh" 755 "$(man_get start.sh)"
register "$A/init/start.sh"
rm -f "$DATA/sums.new"
print -r - "sha256-file=$qw" > "$DATA/sums.new"
for t in $TOOLS; do
	place "$STG/$t" "$DATA/$t" 755 "$(man_get "$t")"
	register "$DATA/$t"
	print -r - "$t=$(man_get "$t")" >> "$DATA/sums.new"
done

rm -f /var/rootdata/bb2droid/chooser-tzwdt.txt

# settings
if [ ! -f "$S/settings" ]; then
	place "$STG/settings.example" "$S/settings" 600 "$(man_get settings.example)"
	say "install config created (armed=0)"
else
	chown 0:0 "$S/settings"; chmod 600 "$S/settings"
	say "install config exists (left as it is)"
fi

# bundle: replaced when one was uploaded; otherwise the record is carried on only if the present one matches the old record
if [ -f "$STG/boot.bundle" ]; then
	staged_ok boot.bundle
	place "$STG/boot.bundle" "$S/boot.bundle" 600 "$(man_get boot.bundle)"
	print -r - "bundle=$(man_get boot.bundle)" >> "$DATA/sums.new"
	say "install bundle sha256:size=$(man_get boot.bundle)"
elif [ -f "$S/boot.bundle" ]; then
	ob=$(kv "$DATA/sums" bundle)
	if [ -n "$ob" ] && [ "$(sha_of "$S/boot.bundle")" = "$ob" ]; then
		print -r - "bundle=$ob" >> "$DATA/sums.new"; say "install bundle unchanged ($ob)"
	else
		say "install note: state/boot.bundle differs from the record in sums, or there is no record -> not recorded (the Android path stops with a 'kernel bundle' reason). Install again with a bundle"
	fi
else
	say "install note: there is no bundle. Install again with install.sh <bundle> before the Android path can run"
fi
# the eMMC map (fork): replaced when one was uploaded, otherwise carried on only if the present one matches its record
if [ -f "$STG/emmc.map" ]; then
	staged_ok emmc.map
	place "$STG/emmc.map" "$S/emmc.map" 600 "$(man_get emmc.map)"
	print -r - "emmc.map=$(man_get emmc.map)" >> "$DATA/sums.new"
elif [ -f "$S/emmc.map" ]; then
	om=$(kv "$DATA/sums" emmc.map)
	if [ -n "$om" ] && [ "$(sha_of "$S/emmc.map")" = "$om" ]; then
		print -r - "emmc.map=$om" >> "$DATA/sums.new"; say "install emmc.map unchanged ($om)"
	else
		say "install note: state/emmc.map differs from its record in sums, or there is no record -> not recorded"
	fi
fi
mv -f "$DATA/sums.new" "$DATA/sums"
chmod 600 "$DATA/sums"

# secret key of the card markers
if [ -f "$STG/marker.key" ]; then
	staged_ok marker.key
	k=$(awk 'NR == 1 { print $1; exit }' "$STG/marker.key")
	case $k in *[!0-9a-f]* | "") die "marker.key has the wrong format" ;; esac
	[ ${#k} = 64 ] || die "marker.key is not 64 characters"
	k=
	place "$STG/marker.key" "$S/marker.key" 600 "$(man_get marker.key)"
	say "install marker.key placed (the value is not printed)"
fi

{
	print -r - "boot-chooser.sh"
	print -r - "sha256-file"
	for t in $TOOLS; do print -r - "$t"; done
} > "$DATA/trusted.full"
chmod 600 "$DATA/trusted.full"
if [ -f "$S/disable" ]; then
	print -r - "boot-chooser.sh" > "$DATA/trusted"
	say "install off (state/disable): the trust list holds only boot-chooser.sh. Turn on: sh $DATA/boot-chooser.sh enable"
else
	cp "$DATA/trusted.full" "$DATA/trusted"
fi
chmod 600 "$DATA/trusted"

rm -rf "$STG"
sync
# if the app channel is running, restart it with the new script (otherwise it starts at the next boot or when the app is installed)
if [ -s "$S/serve.pid" ] && kill -0 "$(awk 'NR == 1 { print $1 }' "$S/serve.pid")" 2>/dev/null; then
	sh "$DATA/boot-chooser.sh" serve-restart > /dev/null 2>&1
	say "install serve restarted with the new script"
fi
say "install trusted: $(awk '{ printf "%s ", $0 }' "$DATA/trusted")"
say "install config: $(awk '/^[a-z]/ { printf "%s ", $0 }' "$S/settings")"
say "install OK $(date '+%Y-%m-%d %H:%M:%S') - from the next boot start.sh starts boot and serve. Check now: sh $DATA/boot-chooser.sh status"
exit 0
}

main "$@" < /dev/null
