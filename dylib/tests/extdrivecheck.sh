#!/bin/sh
# shellcheck disable=SC2016 # the sh -ec program expands its own variables
set -e
SRC="${1:-$(dirname "$0")/../feats/compat_run.sh}"
[ -f "$SRC" ] || { echo "extdrivecheck: $SRC not present, skipped"; exit 0; }

work=$(cd "$(mktemp -d)" && pwd -P)
trap 'rm -rf "$work"' EXIT
volumes="$work/Volumes"
disks="$work/disks"

body=$(sed -n '/^np_disk_value() {/,/^}/p;/^np_disks() {/,/^}/p;/^np_volumes() {/,/^}/p;/^restart_for_drive() {/,/^}/p;/^map_external_drives() {/,/^}/p' "$SRC" \
	| sed "s|-v vols=/Volumes|-v vols=$volumes|")
[ -n "$body" ] || { echo "FAIL: map_external_drives not found in $SRC"; exit 1; }
body='without_lock_fds() { printf "%s\n" "${1##*/} $2" >> "$restarts"; }
np_disk_info() {
	for d in "$disks"/*.dev "$disks"/*.src; do
		[ -f "$d" ] && [ "$(cat "$d")" = "/dev/$1" ] || continue
		v=${d##*/}; v=${v%.*}
		printf "%s\n" "$v" >> "$asked"
		cat "$disks/$v.plist"
	done
}
np_mounts() {
	[ ! -e "$disks/mount-fails" ] || return 1
	for v in "$volumes"/*; do
		[ -d "$v" ] && [ ! -L "$v" ] || continue
		src=$(cat "$disks/${v##*/}.src" 2>/dev/null || cat "$disks/${v##*/}.dev")
		flags=$(cat "$disks/${v##*/}.flags" 2>/dev/null || echo "apfs, local, nodev, nosuid, journaled, noowners")
		printf "%s on %s (%s)\n" "$src" "$v" "$flags"
	done
	cat "$disks/nested" 2>/dev/null || true
}
'"$body"

fails=0
ok() { printf '  ok    %s\n' "$1"; }
bad() { printf '  FAIL  %s\n         want [%s]\n         got  [%s]\n' "$1" "$2" "$3"; fails=$((fails + 1)); }
is() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "$2" "$3"; fi; }

mkdir -p "$volumes" "$disks"

# disk <name> <uuid> [internal] [removable] [bus]
ndev=0
disk() {
	mkdir -p "$volumes/$1"
	ndev=$((ndev + 1))
	echo "/dev/disk${ndev}s1" > "$disks/$1.dev"
	cat > "$disks/$1.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>MountPoint</key><string>$volumes/$1</string>
<key>VolumeUUID</key><string>$2</string>
<key>Internal</key><${3:-false}/>
<key>RemovableMedia</key><${4:-false}/>
<key>BusProtocol</key><string>${5:-USB}</string>
</dict></plist>
PLIST
}
unplug() { rm -rf "${volumes:?}/$1" "$disks/$1".*; }

game() {
	compat="$work/compatdata/$1"
	[ -d "$compat/pfx" ] && return 0
	mkdir -p "$compat/pfx/dosdevices"
	ln -s ../drive_c "$compat/pfx/dosdevices/c:"
}
run() {
	game "$1"
	: > "$work/log"
	: > "$work/restarts"
	: > "$work/asked"
	: > "$work/helper-asked"
	env restarts="$work/restarts" asked="$work/asked" helper_asked="$work/helper-asked" disks="$disks" volumes="$volumes" np_support="${helper-$work/none}" \
		WINESERVER=/runner/wineserver \
		WINEPREFIX="$compat/pfx" STEAM_COMPAT_DATA_PATH="$compat" log="$work/log" app_id="$1" body="$body" \
		NOTPROTON_EXTERNAL_DRIVES="${2-}" \
		sh -ec 'eval "$body"; [ -n "$NOTPROTON_EXTERNAL_DRIVES" ] || unset NOTPROTON_EXTERNAL_DRIVES; map_external_drives; echo reached' \
		> "$work/out" 2>&1 || true
}
at() { readlink "$work/compatdata/$1/pfx/dosdevices/$2:" 2>/dev/null || echo none; }
record() { cut -f1,2 "$work/compatdata/$1/notproton-drive-letters" 2>/dev/null | tr '\t\n' ': ' || true; }
restarted() { tr '\n' ' ' < "$work/restarts"; }

a=3000000001
b=3000000002

disk LaCie 353CB2E4-83EC-44B1-AC6F-D7BDFCDF1AEA
disk "Samsung T7" 0F0F0F0F-1111-2222-3333-444444444444
disk Stick AAAAAAAA-0000-0000-0000-000000000001 false true
disk Installer AAAAAAAA-0000-0000-0000-000000000002 false false "Disk Image"
disk Inside AAAAAAAA-0000-0000-0000-000000000003 true
ln -s / "$volumes/Macintosh HD"

echo "== a non-Steam game gives each external disk a letter"
run $a
is "LaCie is E:" "$volumes/LaCie" "$(at $a e)"
is "the Samsung is F:" "$volumes/Samsung T7" "$(at $a f)"
is "a USB stick gets none" none "$(at $a g)"
is "the letters are recorded" "353CB2E4-83EC-44B1-AC6F-D7BDFCDF1AEA:e 0F0F0F0F-1111-2222-3333-444444444444:f " "$(record $a)"
is "wine restarts to see them" "wineserver -k wineserver -w " "$(restarted)"
is "the launch continues" reached "$(tail -1 "$work/out")"
is "no disk image, internal disk or boot volume got a letter" "" \
	"$(for d in "$work/compatdata/$a/pfx/dosdevices"/*; do case "${d##*/}" in (c:|e:|f:) ;; (*) echo "${d##*/}" ;; esac; done)"

echo "== a second launch leaves them alone"
run $a
is "LaCie is still E:" "$volumes/LaCie" "$(at $a e)"
is "nothing is logged" "" "$(cat "$work/log")"
is "wine is not restarted" "" "$(restarted)"

echo "== another game keeps letters of its own"
game $b
ln -s /tmp "$work/compatdata/$b/pfx/dosdevices/e:"
run $b
is "its own E: is kept" /tmp "$(at $b e)"
is "LaCie is F: there" "$volumes/LaCie" "$(at $b f)"
is "the Samsung is G: there" "$volumes/Samsung T7" "$(at $b g)"
is "the first game is untouched" "$volumes/LaCie" "$(at $a e)"

echo "== an unplugged disk loses its link and keeps its letter"
unplug LaCie
run $a
is "no E:" none "$(at $a e)"
is "the Samsung stays F:" "$volumes/Samsung T7" "$(at $a f)"
is "E: is still LaCie's" "353CB2E4-83EC-44B1-AC6F-D7BDFCDF1AEA:e 0F0F0F0F-1111-2222-3333-444444444444:f " "$(record $a)"
is "wine restarts to drop it" "wineserver -k wineserver -w " "$(restarted)"

echo "== a new disk does not take the unplugged one's letter"
disk Extra BBBBBBBB-0000-0000-0000-000000000001
run $a
is "the new disk is G:" "$volumes/Extra" "$(at $a g)"
is "E: stays free" none "$(at $a e)"
unplug Extra

echo "== the disk comes back under another name and gets its letter back"
disk "LaCie 1" 353CB2E4-83EC-44B1-AC6F-D7BDFCDF1AEA
run $a
is "E: is LaCie again" "$volumes/LaCie 1" "$(at $a e)"
is "the record follows it" "$volumes/LaCie 1" "$(grep '^353CB2E4' "$work/compatdata/$a/notproton-drive-letters" | cut -f3)"

echo "== a link someone else made is left alone"
rm -f "$work/compatdata/$a/pfx/dosdevices/f:"
ln -s /tmp "$work/compatdata/$a/pfx/dosdevices/f:"
run $a
is "F: still points at /tmp" /tmp "$(at $a f)"
is "it is logged" yes "$(grep -q 'drive f: is not ours' "$work/log" && echo yes || echo no)"
rm -f "$work/compatdata/$a/pfx/dosdevices/f:"
run $a

echo "== turned off, the links go and the letters stay"
run $a 0
is "no E:" none "$(at $a e)"
is "no F:" none "$(at $a f)"
is "the record is kept" "353CB2E4-83EC-44B1-AC6F-D7BDFCDF1AEA:e 0F0F0F0F-1111-2222-3333-444444444444:f BBBBBBBB-0000-0000-0000-000000000001:g " "$(record $a)"
run $a
is "turned back on, E: returns" "$volumes/LaCie 1" "$(at $a e)"
is "and F:" "$volumes/Samsung T7" "$(at $a f)"

echo "== only disks are checked, and only right under /Volumes"
disk Share CCCCCCCC-0000-0000-0000-000000000001
echo "//me@nas._smb._tcp.local/Share" > "$disks/Share.src"
echo "smbfs, nodev, nosuid, mounted by me" > "$disks/Share.flags"
disk Remote CCCCCCCC-0000-0000-0000-000000000002
echo "me@host:/" > "$disks/Remote.src"
echo "macfuse, nodev, nosuid, synchronous, mounted by me" > "$disks/Remote.flags"
disk "Backups of Studio" CCCCCCCC-0000-0000-0000-000000000003
echo "apfs, local, nodev, nosuid, journaled, noowners, nobrowse" > "$disks/Backups of Studio.flags"
mkdir -p "$volumes/Samsung T7/Inner"
sed "s|$volumes/LaCie 1|$volumes/Samsung T7/Inner|" "$disks/LaCie 1.plist" > "$disks/Inner.plist"
echo /dev/disk99s1 > "$disks/Inner.dev"
echo "/dev/disk99s1 on $volumes/Samsung T7/Inner (apfs, local)" > "$disks/nested"
run $a
is "the SMB share is not checked" no "$(grep -qx Share "$work/asked" && echo yes || echo no)"
is "nor is the sshfs share" no "$(grep -qx Remote "$work/asked" && echo yes || echo no)"
is "nor is the backup" no "$(grep -qx "Backups of Studio" "$work/asked" && echo yes || echo no)"
is "nor is a disk mounted inside another" no "$(grep -qx Inner "$work/asked" && echo yes || echo no)"
is "LaCie still is" yes "$(grep -qx "LaCie 1" "$work/asked" && echo yes || echo no)"
is "none of them gets a letter" "" "$(grep CCCCCCCC "$work/compatdata/$a/notproton-drive-letters" || true)"
unplug Share
unplug Remote
unplug "Backups of Studio"
rmdir "$volumes/Samsung T7/Inner"
rm -f "$disks/nested" "$disks/Inner".*

echo "== a disk mounted through FUSE still gets a letter"
disk NTFS DDDDDDDD-0000-0000-0000-000000000001
echo "macfuse, nodev, nosuid, synchronous, mounted by me" > "$disks/NTFS.flags"
run $a
is "diskutil checks it" yes "$(grep -qx NTFS "$work/asked" && echo yes || echo no)"
is "it gets a letter" "$volumes/NTFS" "$(at $a h)"
unplug NTFS

echo "== if mount fails, the letters are left alone"
: > "$disks/mount-fails"
run $a
rm -f "$disks/mount-fails"
is "E: is kept" "$volumes/LaCie 1" "$(at $a e)"
is "diskutil is not asked" "" "$(cat "$work/asked")"
is "wine is not restarted" "" "$(restarted)"
is "the launch continues" reached "$(tail -1 "$work/out")"

echo "== a disk diskutil reports without a UUID gets no letter"
disk Blank ""
run $a
is "it is checked" yes "$(grep -qx Blank "$work/asked" && echo yes || echo no)"
is "it gets no letter" "" "$(grep -F "$volumes/Blank" "$work/compatdata/$a/notproton-drive-letters" || true)"
unplug Blank

echo "== the helper answers for diskutil"
helper="$work/helper"
mkdir -p "$helper"
cat > "$helper/appinfo" <<'HELPER'
#!/bin/sh
[ "$1" = --disks ] || exit 2
shift
echo "$#" >> "$helper_asked"
for dev; do
	for d in "$disks"/*.dev; do
		[ "$(cat "$d")" = "/dev/$dev" ] || continue
		v=${d##*/}; v=${v%.dev}
		image=false; [ "$v" != "Samsung T7" ] || image=true
		printf '%s\t%s\tfalse\tfalse\t%s\t%s\n' "$dev" \
			"$(plutil -extract VolumeUUID raw -o - "$disks/$v.plist")" "$image" "$volumes/$v"
	done
done
HELPER
chmod +x "$helper/appinfo"
run $a
is "it is asked about all 5 disks at once" 5 "$(cat "$work/helper-asked")"
is "diskutil is not" "" "$(cat "$work/asked")"
is "LaCie keeps E:" "$volumes/LaCie 1" "$(at $a e)"
is "a disk image loses its letter" none "$(at $a f)"
lacie=$(sed 's|^/dev/||' "$disks/LaCie 1.dev")
printf '#!/bin/sh\nprintf "%s\\t%s\\tfalse\\tfalse\\tfalse\\t%s\\n"\n' "$lacie" 353CB2E4-83EC-44B1-AC6F-D7BDFCDF1AEA "$volumes/Elsewhere" > "$helper/appinfo"
run $a
is "a disk that moved since mount was read gets no letter" none "$(at $a e)"
printf '#!/bin/sh\nprintf "%s\\tnot/a/uuid\\tfalse\\tfalse\\tfalse\\t%s\\n"\n' "$lacie" "$volumes/LaCie 1" > "$helper/appinfo"
run $a
is "nor does a disk with a bad UUID" no "$(grep -q not/a/uuid "$work/compatdata/$a/notproton-drive-letters" && echo yes || echo no)"
printf '#!/bin/sh\nexit 2\n' > "$helper/appinfo"
run $a
is "an old helper falls back to diskutil" yes "$(grep -qx "Samsung T7" "$work/asked" && echo yes || echo no)"
is "and F: comes back" "$volumes/Samsung T7" "$(at $a f)"
is "so does E:" "$volumes/LaCie 1" "$(at $a e)"
unset helper

echo "== a Steam game gets nothing"
run 1574480
is "no E:" none "$(at 1574480 e)"
is "no record" no "$([ -e "$work/compatdata/1574480/notproton-drive-letters" ] && echo yes || echo no)"
is "wine is not restarted" "" "$(restarted)"
is "the launch continues" reached "$(tail -1 "$work/out")"

echo "== a prefix without dosdevices yet is left for later"
mkdir -p "$work/compatdata/3000000003/pfx"
run 3000000003
is "no record yet" no "$([ -e "$work/compatdata/3000000003/notproton-drive-letters" ] && echo yes || echo no)"

if [ "$fails" -ne 0 ]; then
	echo "==> extdrivecheck: $fails check(s) failed"
	exit 1
fi
echo "==> extdrivecheck: non-Steam games give external disks letters of their own"
