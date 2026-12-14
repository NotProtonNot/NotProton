#!/bin/sh
set -eu
SRC="${1:-$(dirname "$0")/../feats/compat_run.sh}"
work=$(mktemp -d "${TMPDIR:-/tmp}/np-seedcheck.XXXXXX")
test "$(stat -f %d "$work")" = "$(stat -f %d "${TMPDIR:-/tmp}")"
trap 'chmod -R u+rwX "$work"; rm -rf "$work"' EXIT
cut_block() {
  from="$1" to="$2" keep="$3" awk '
    BEGIN { from = ENVIRON["from"]; to = ENVIRON["to"]; keep = ENVIRON["keep"] }
    !on && $0 ~ from { on = 1 }
    on && $0 ~ to { if (keep) print; found = 1; exit }
    on { print }
    END { exit !found }' "$SRC" || { echo "FAIL: no block from /$1/ to /$2/ in $SRC" >&2; exit 1; }
}
functions=$(cut_block '^merge_user_dir\(\) \{' '^import_prefix_settings\(\) \{' "")
functions="$functions
$(cut_block '^runner_id=""' '^if \[ ".verb" = prepare-template \]; then' "")"
functions="$functions
$(cut_block '^without_lock_fds\(\) \{' '^\}' 1)"
functions="$functions
$(cut_block '^refuse_unseeded_prefix\(\) \{' '^\}' 1)"
np_build=fixture
np_variant_key=""
export np_variant_key np_build CX_ROOT CX_HOME wine_unix np_tool_dir WINELOADER WINESERVER
export STEAM_COMPAT_DATA_PATH WINEPREFIX template_dir log seed_scratch seed_building
CX_ROOT="$work/runner"
CX_HOME="$work/home"
wine_unix="$CX_ROOT/lib/wine/x86_64-unix"
np_tool_dir="$work/tool"
mkdir -p "$np_tool_dir" "$CX_ROOT/share/wine"
cp "$SRC" "$np_tool_dir/run"
printf inf > "$CX_ROOT/share/wine/wine.inf"
WINELOADER=/usr/bin/false
WINESERVER=/usr/bin/false
prepare=$(cut_block '^if \[ ".verb" = prepare-template \]; then' '^fi$' 1)
eval "$functions"
fails=0
check() {
  if "$@"; then printf '  ok %s\n' "$*"; else
    printf '  FAIL %s\n' "$*"
    fails=$((fails + 1))
  fi
}
fixture() {
  case_root=$(mktemp -d "$work/case.XXXXXX")
  STEAM_COMPAT_DATA_PATH="$case_root/game"
  WINEPREFIX="$STEAM_COMPAT_DATA_PATH/pfx"
  template_dir="$case_root/template"
  log="$case_root/log"
  seed_scratch=""
  seed_building=0
  mkdir -p "$WINEPREFIX" "$template_dir/pfx/drive_c/windows"
  printf reg > "$template_dir/pfx/system.reg"
  printf reg > "$template_dir/pfx/user.reg"
  printf reg > "$template_dir/pfx/userdef.reg"
  printf timestamp > "$template_dir/pfx/.update-timestamp"
  printf dll > "$template_dir/pfx/drive_c/windows/ntdll.dll"
  lay_out_proton_profile "$template_dir/pfx"
}

fixture
profile="$WINEPREFIX/drive_c/users/steamuser"
mkdir -p "$profile/Documents/Game" "$profile/My Documents/Game"
printf marker > "$profile/Documents/Game/steam_autocloud.vdf"
printf save > "$profile/My Documents/Game/slot.sav"
lay_out_proton_profile
check test -f "$profile/Documents/Game/slot.sav"
printf newer > "$profile/Documents/Game/slot.sav"
check lay_out_proton_profile
check test "$(cat "$profile/Documents/Game/slot.sav")" = newer

fixture
printf original > "$WINEPREFIX/drive_c"
check test "$(prefix_is_bare && echo unsafe || echo refused)" = refused

fixture
mkdir -p "$case_root/external" "$WINEPREFIX/drive_c/users"
ln -s "$case_root/external" "$WINEPREFIX/drive_c/users/steamuser"
check test "$(prefix_is_bare && echo unsafe || echo refused)" = refused

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser"
chmod 000 "$WINEPREFIX/drive_c/users/steamuser"
check test "$(prefix_is_bare && echo unsafe || echo refused)" = refused
chmod 700 "$WINEPREFIX/drive_c/users/steamuser"

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf save > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/slot.sav"
before=$(stat -f %i "$WINEPREFIX")
copy_template_into_prefix
check test "$before" = "$(stat -f %i "$WINEPREFIX")"
check test -f "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/slot.sav"
check test -f "$WINEPREFIX/.update-timestamp"
check test -f "$WINEPREFIX/system.reg"
check test ! "$template_dir/pfx/drive_c/windows/ntdll.dll" -ef "$WINEPREFIX/drive_c/windows/ntdll.dll"
printf changed > "$WINEPREFIX/drive_c/windows/ntdll.dll"
check test "$(cat "$template_dir/pfx/drive_c/windows/ntdll.dll")" = dll

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf save > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/slot.sav"
interrupted_status=0
env functions="$functions" /bin/sh -c "
  eval \"\$functions\"
  ln() { command ln \"\$@\"; kill -KILL \"\$\$\"; return 1; }
  copy_template_into_prefix
" || interrupted_status=$?
check test "$interrupted_status" -eq 137
check test -f "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/slot.sav"
check test ! -e "$WINEPREFIX/.update-timestamp"
check test ! -e "$WINEPREFIX/system.reg"
for abandoned in "$STEAM_COMPAT_DATA_PATH"/pfx.seeding.*; do
  check test -d "$abandoned"
  seed_prefix_from_template
  check test ! -e "$abandoned"
done

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf save > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/slot.sav"
interrupted_status=0
env functions="$functions" /bin/sh -c "
  eval \"\$functions\"
  ln() { command ln \"\$@\"; kill -TERM \"\$\$\"; return 1; }
  trap 'abandon_seed 143' TERM
  copy_template_into_prefix
" || interrupted_status=$?
check test "$interrupted_status" -eq 143
check test -f "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/slot.sav"
check test ! -e "$WINEPREFIX/.update-timestamp"

fixture
mkdir -p "$template_dir/pfx.building.$$"
printf partial > "$template_dir/pfx.building.$$/system.reg"
rm -rf "$template_dir/pfx"
check test "$(build_prefix_template && echo accepted || echo refused)" = refused
check test ! -e "$template_dir/pfx"

fixture
profile="$WINEPREFIX/drive_c/users/steamuser"
mkdir -p "$profile/Documents/Game" "$profile/My Documents/Game"
printf modern > "$profile/Documents/Game/slot.sav"
printf legacy > "$profile/My Documents/Game/slot.sav"
check test "$(lay_out_proton_profile && echo accepted || echo refused)" = refused
check test "$(cat "$profile/Documents/Game/slot.sav")" = modern
check test "$(cat "$profile/My Documents/Game/slot.sav")" = legacy
check test ! -L "$profile/My Documents"

fixture
profile="$WINEPREFIX/drive_c/users/steamuser"
mkdir -p "$profile/Documents/Game" "$profile/My Documents BACKUP/Game"
ln -s ./Documents "$profile/My Documents"
printf save > "$profile/My Documents BACKUP/Game/slot.sav"
lay_out_proton_profile
check test ! -e "$profile/Documents/Game/slot.sav"
check test -f "$profile/My Documents BACKUP/Game/slot.sav"

fixture
mkdir -p "$STEAM_COMPAT_DATA_PATH/pfx.seeding.$$"
printf stale > "$STEAM_COMPAT_DATA_PATH/pfx.seeding.$$/system.reg"
copy_template_into_prefix
check test ! -e "$WINEPREFIX/system.reg"
check test "$(cat "$STEAM_COMPAT_DATA_PATH/pfx.seeding.$$/system.reg")" = stale
check test ! -e "$STEAM_COMPAT_DATA_PATH/pfx.seeding.$$/pfx"

fixture
profile="$WINEPREFIX/drive_c/users/steamuser"
mkdir -p "$profile/Documents" "$profile/My Documents BACKUP/Game"
ln -s ./Documents "$profile/My Documents"
ln -s "$case_root/offline" "$profile/Documents/Game"
printf historical > "$profile/My Documents BACKUP/Game/slot.sav"
check lay_out_proton_profile
check test -L "$profile/Documents/Game"
check test "$(readlink "$profile/Documents/Game")" = "$case_root/offline"

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf original > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save"
(
  eval 'cp() { return 1; }'
  copy_template_into_prefix
)
check test "$(cat "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save")" = original
check test ! -e "$WINEPREFIX/system.reg"

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf original > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save"
(
  eval 'ln() { return 1; }'
  copy_template_into_prefix
)
check test "$(cat "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save")" = original
check test ! -e "$WINEPREFIX/system.reg"

template_devices() {
  mkdir -p "$template_dir/pfx/dosdevices"
  ln -s ../drive_c "$template_dir/pfx/dosdevices/c:"
  ln -s / "$template_dir/pfx/dosdevices/z:"
}

fixture
template_devices
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf original > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save"
(
  eval 'ln() { [ "$1" != -h ] || return 1; command ln "$@"; }'
  copy_template_into_prefix
)
check test -f "$WINEPREFIX/system.reg"
check test -f "$WINEPREFIX/drive_c/windows/ntdll.dll"
check test "$(readlink "$WINEPREFIX/dosdevices/c:")" = ../drive_c
check test "$(cat "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save")" = original
check test ! -e "$WINEPREFIX/.notproton-seeded"
check test "$(echo "$STEAM_COMPAT_DATA_PATH"/pfx.seeding.*)" = "$STEAM_COMPAT_DATA_PATH/pfx.seeding.*"
check test "$(cat "$template_dir/pfx/system.reg")" = reg

fixture
template_devices
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf original > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save"
(
  eval 'ln() { [ "$1" != -h ] || return 1; command ln "$@"; }'
  eval 'mv() { return 1; }'
  copy_template_into_prefix
)
check test ! -e "$WINEPREFIX/dosdevices"
check test ! -e "$WINEPREFIX/drive_c/windows"
check test ! -e "$WINEPREFIX/system.reg"
check test "$(cat "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save")" = original
check prefix_is_bare

fixture
template_devices
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
printf original > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save"
env functions="$functions" /bin/sh -c "
  eval \"\$functions\"
  mv() { kill -KILL \"\$\$\"; }
  ln() { [ \"\$1\" != -h ] || return 1; command ln \"\$@\"; }
  copy_template_into_prefix
" || true
check test -d "$WINEPREFIX/dosdevices"
sweep_dead_seeds "$STEAM_COMPAT_DATA_PATH"/pfx.seeding.*
check test ! -e "$WINEPREFIX/dosdevices"
check test "$(cat "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save")" = original
check prefix_is_bare

for at in user.reg ntdll.dll; do
  fixture
  template_devices
  mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
  printf original > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save"
  # shellcheck disable=SC2016 # the child shell expands its own variables
  env functions="$functions" at="$at" /bin/sh -c '
    eval "$functions"
    trap "abandon_seed 143" TERM
    ln() {
      case "$*" in *"$at"*) kill -TERM "$$"; /bin/sh -c "kill -TERM \$PPID"; sleep 1 ;; esac
      command ln "$@"
    }
    copy_template_into_prefix
  ' 2>/dev/null || true
  check test ! -e "$WINEPREFIX/dosdevices"
  check test ! -e "$WINEPREFIX/user.reg"
  check test "$(echo "$STEAM_COMPAT_DATA_PATH"/pfx.seeding.*)" = "$STEAM_COMPAT_DATA_PATH/pfx.seeding.*"
  check test "$(cat "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save")" = original
  check prefix_is_bare
done

fixture
template_devices
# shellcheck disable=SC2016 # the child shell expands its own variables
env functions="$functions" /bin/sh -c '
  eval "$functions"
  ln() { case "$*" in *ntdll.dll*) kill -KILL "$$" ;; esac; command ln "$@"; }
  copy_template_into_prefix
' 2>/dev/null || true
printf wine > "$WINEPREFIX/drive_c/windows/ntdll.dll"
printf wine > "$WINEPREFIX/system.reg"
sweep_dead_seeds "$STEAM_COMPAT_DATA_PATH"/pfx.seeding.*
check test "$(cat "$WINEPREFIX/drive_c/windows/ntdll.dll")" = wine
check test -f "$WINEPREFIX/user.reg"
check test "$(readlink "$WINEPREFIX/dosdevices/c:")" = ../drive_c
check test "$(echo "$STEAM_COMPAT_DATA_PATH"/pfx.seeding.*)" = "$STEAM_COMPAT_DATA_PATH/pfx.seeding.*"

# shellcheck disable=SC2329
running_name() { printf '%s' "$1"; }
# shellcheck disable=SC2329
tool_name() { printf '%s' "$1"; }
prompted() (
  # shellcheck disable=SC2329
  rebuild_prefix() { echo asked; }
  refuse_unseeded_prefix
)

fixture
mkdir -p "$WINEPREFIX/dosdevices" "$WINEPREFIX/drive_c/windows/system32" "$WINEPREFIX/drive_c/windows/Fonts"
ln -s /library "$WINEPREFIX/dosdevices/s:"
printf xattr > "$WINEPREFIX/dosdevices/._s:"
printf font > "$WINEPREFIX/drive_c/windows/Fonts/arial.ttf"
printf half > "$WINEPREFIX/system.reg"
check test "$(prompted)" = asked

fixture
mkdir -p "$WINEPREFIX/dosdevices" "$WINEPREFIX/drive_c"
check test "$(prompted)" = asked

fixture
mkdir -p "$WINEPREFIX/dosdevices" "$WINEPREFIX/drive_c/windows/system32"
ln -s ../drive_c "$WINEPREFIX/dosdevices/c:"
check test -z "$(prompted)"

fixture
mkdir -p "$WINEPREFIX/dosdevices" "$WINEPREFIX/drive_c/windows/system32"
printf dll > "$WINEPREFIX/drive_c/windows/system32/ntdll.dll"
check test -z "$(prompted)"

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser"
check test -z "$(prompted)"

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents"
printf xattr > "$WINEPREFIX/._drive_c"
printf xattr > "$WINEPREFIX/drive_c/users/._steamuser"
check prefix_is_bare
printf real > "$WINEPREFIX/drive_c/stray"
check test "$(prefix_is_bare && echo bare || echo not)" = not


exfat_image="$work/exfat.dmg"
exfat_mount="$work/exfat"
if mkdir "$exfat_mount" && hdiutil create -quiet -size 16m -fs ExFAT -volname npseed "$exfat_image" 2>/dev/null \
  && hdiutil attach -quiet -nobrowse -mountpoint "$exfat_mount" "$exfat_image" 2>/dev/null; then
  trap 'hdiutil detach -quiet -force "$exfat_mount" 2>/dev/null || true; chmod -R u+rwX "$work"; rm -rf "$work"' EXIT
  real_work=$work
  work=$exfat_mount
  fixture
  work=$real_work
  template_devices
  find "$template_dir/pfx" -exec xattr -sw com.notproton.seedcheck x {} \;
  mkdir -p "$WINEPREFIX/drive_c/users/steamuser/Documents/Game"
  printf original > "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save"
  xattr -w com.notproton.seedcheck x "$WINEPREFIX/drive_c/users/steamuser"
  copy_template_into_prefix
  check test ! -d "$STEAM_COMPAT_DATA_PATH/pfx.seeding.$$"
  check test -f "$WINEPREFIX/system.reg"
  check test -f "$WINEPREFIX/drive_c/windows/ntdll.dll"
  check test "$(readlink "$WINEPREFIX/dosdevices/c:")" = ../drive_c
  check test "$(cat "$WINEPREFIX/drive_c/users/steamuser/Documents/Game/save")" = original
  hdiutil detach -quiet "$exfat_mount" || true
else
  echo "  skip exFAT image: hdiutil could not make one"
fi

fixture
mkdir -p "$WINEPREFIX/dosdevices"
ln -s ../drive_c "$WINEPREFIX/dosdevices/c:"
ln -s / "$WINEPREFIX/dosdevices/z:"
check prefix_is_bare
ln -s /outside "$WINEPREFIX/dosdevices/d:"
check test "$(prefix_is_bare && echo unsafe || echo refused)" = refused

fixture
mkdir -p "$WINEPREFIX/dosdevices" "$template_dir/pfx/dosdevices"
for dir in "$WINEPREFIX" "$template_dir/pfx"; do
  ln -s ../drive_c "$dir/dosdevices/c:"
  ln -s / "$dir/dosdevices/z:"
done
ln -s /library "$WINEPREFIX/dosdevices/s:"
check test "$(prefix_is_bare && echo unsafe || echo refused)" = refused
printf '/elsewhere\n' > "$STEAM_COMPAT_DATA_PATH/notproton-game-drive"
check test "$(prefix_is_bare && echo unsafe || echo refused)" = refused
printf '/library\n' > "$STEAM_COMPAT_DATA_PATH/notproton-game-drive"
check prefix_is_bare
copy_template_into_prefix
check test -f "$WINEPREFIX/system.reg"
check test "$(readlink "$WINEPREFIX/dosdevices/s:")" = /library
check test "$(readlink "$WINEPREFIX/dosdevices/c:")" = ../drive_c

fixture
mkdir -p "$WINEPREFIX/drive_c/users/steamuser"
mkfifo "$WINEPREFIX/drive_c/users/steamuser/fifo"
check test "$(prefix_is_bare && echo unsafe || echo refused)" = refused

fixture
export WINEDLLOVERRIDES=leak WINEARCH=win32 WINEMSYNC=1 SteamAppId=123
isolated=$(in_template_env "$WINEPREFIX" /usr/bin/env)
check test "$(printf '%s\n' "$isolated" | grep -Ec '^(WINEDLLOVERRIDES|WINEARCH|WINEMSYNC|SteamAppId)=' || true)" = 0

fixture
prepare_prefix_directory
probe_lock() {
  env functions="$functions" /bin/sh -c "
    exec 8>&- 9>&-
    eval \"\$functions\"
    prepare_prefix_directory && echo unlocked || echo locked
  "
}
check test "$(probe_lock)" = locked
exec 8>&-
check prepare_prefix_directory
exec 8>&-

cat > "$work/daemonize" <<'STUB'
#!/bin/sh
sleep 30 &
echo "$!" > "$1"
STUB
chmod +x "$work/daemonize"

fixture
prepare_prefix_directory
"$work/daemonize" "$case_root/leaked.pid"
exec 8>&-
check test "$(probe_lock)" = locked
kill "$(cat "$case_root/leaked.pid")" 2>/dev/null || true

fixture
prepare_prefix_directory
without_lock_fds "$work/daemonize" "$case_root/held.pid"
exec 8>&-
check test "$(probe_lock)" = unlocked
kill "$(cat "$case_root/held.pid")" 2>/dev/null || true

recover() {
  recovery_status=0
  env functions="$functions" /bin/sh -ec "
    eval \"\$functions\"
    show_alert() { :; }
    prepare_prefix_directory
    : > \"\$STEAM_COMPAT_DATA_PATH/continued\"
  " || recovery_status=$?
}

fixture
mkdir -p "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123"
printf save > "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123/save"
recover
check test "$recovery_status" -eq 0
check test -f "$STEAM_COMPAT_DATA_PATH/continued"
check test -f "$WINEPREFIX/save"
check test ! -e "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123"

fixture
mkdir -p "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123"
printf save > "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123/save"
printf reg > "$WINEPREFIX/user.reg"
recover
check test "$recovery_status" -eq 0
check test -f "$WINEPREFIX/user.reg"
check test -f "$(echo "$STEAM_COMPAT_DATA_PATH"/pfx.previous-*/save)"
check test ! -e "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123"

fixture
mkdir -p "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123"
printf save > "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123/save"
printf half > "$WINEPREFIX/half"
recover
check test "$recovery_status" -eq 1
check test ! -e "$STEAM_COMPAT_DATA_PATH/continued"
check test -f "$STEAM_COMPAT_DATA_PATH/pfx.replaced.123/save"

fixture
identity_before=$(template_identity)
printf changed > "$CX_ROOT/share/wine/wine.inf"
check test "$identity_before" != "$(template_identity)"
identity_before=$(template_identity)
printf '\n' >> "$np_tool_dir/run"
check test "$identity_before" != "$(template_identity)"

export fake_initializer="in_template_env() (
  if [ \"\$3\" = wineboot ]; then
    mkdir -p \"\$1/drive_c/windows\"
    printf system > \"\$1/system.reg\"
    printf user > \"\$1/user.reg\"
    printf defaults > \"\$1/userdef.reg\"
    printf dll > \"\$1/drive_c/windows/ntdll.dll\"
    if [ -n \"\${ready_pipe:-}\" ]; then
      printf ready > \"\$ready_pipe\"
      read -r proceed < \"\$resume_pipe\"
    fi
    return \"\${fake_init_status:-0}\"
  fi
  return \"\${fake_wait_status:-0}\"
)"
eval "$fake_initializer"

fixture
rm -rf "$template_dir/pfx"
export fake_init_status=1
check test "$(build_prefix_template && echo accepted || echo refused)" = refused
check test ! -e "$template_dir/pfx"
fake_init_status=0
export fake_wait_status=1
check test "$(build_prefix_template && echo accepted || echo refused)" = refused
check test ! -e "$template_dir/pfx"
fake_wait_status=0

fixture
set -- dosbox.exe -conf '.\base\plutoniam.conf'
seed_prefix_from_template
check test -f "$WINEPREFIX/system.reg"
check test "$#" -eq 3
check test "$3" = '.\base\plutoniam.conf'
set --

fixture
seed_prefix_from_template
check test -f "$WINEPREFIX/system.reg"
check test -f "$template_dir/ready"
check test ! -e "$STEAM_COMPAT_DATA_PATH/pfx.replaced.$$"
first_prefix="$WINEPREFIX"
printf first-game > "$first_prefix/system.reg"
printf obsolete > "$template_dir/pfx/obsolete"
printf updated-inf > "$CX_ROOT/share/wine/wine.inf"
STEAM_COMPAT_DATA_PATH="$case_root/next-game"
WINEPREFIX="$STEAM_COMPAT_DATA_PATH/pfx"
mkdir -p "$WINEPREFIX"
seed_prefix_from_template
check test "$(cat "$first_prefix/system.reg")" = first-game
check test "$(cat "$WINEPREFIX/system.reg")" = system
check test ! -e "$template_dir/pfx/obsolete"
check test ! -e "$WINEPREFIX/obsolete"

fixture
export ready_pipe="$case_root/ready" resume_pipe="$case_root/resume"
mkfifo "$ready_pipe" "$resume_pipe"
first_prefix="$WINEPREFIX"
env functions="$functions" /bin/sh -ec "
  eval \"\$functions\"
  eval \"\$fake_initializer\"
  prepare_prefix_directory
  seed_prefix_from_template
" &
builder=$!
read -r ready < "$ready_pipe" || true
check test "$ready" = ready
STEAM_COMPAT_DATA_PATH="$case_root/second"
WINEPREFIX="$STEAM_COMPAT_DATA_PATH/pfx"
mkdir -p "$WINEPREFIX"
unset ready_pipe resume_pipe
seed_prefix_from_template
check test ! -e "$WINEPREFIX/system.reg"
printf 'continue\n' > "$case_root/resume"
wait "$builder"
check test -f "$first_prefix/system.reg"
seed_prefix_from_template
check test -f "$WINEPREFIX/system.reg"
check test "$(find "$template_dir/pfx" -name 'pfx.building.*' | wc -l | tr -d ' ')" = 0

fixture
chmod 500 "$case_root"
cache_status=0
env functions="$functions" /bin/sh -ec "
  eval \"\$functions\"
  eval \"\$fake_initializer\"
  seed_prefix_from_template
" || cache_status=$?
chmod 700 "$case_root"
check test "$cache_status" -eq 0
check test ! -e "$WINEPREFIX/system.reg"

fixture
: > "$case_root/.notproton-template.lock"
chmod 400 "$case_root/.notproton-template.lock"
cache_status=0
env functions="$functions" /bin/sh -ec "
  eval \"\$functions\"
  eval \"\$fake_initializer\"
  seed_prefix_from_template
" || cache_status=$?
chmod 600 "$case_root/.notproton-template.lock"
check test "$cache_status" -eq 0
check test ! -e "$WINEPREFIX/system.reg"

fixture
seed_prefix_from_template
printf stale > "$template_dir/ready"
chmod 500 "$template_dir"
STEAM_COMPAT_DATA_PATH="$case_root/second"
WINEPREFIX="$STEAM_COMPAT_DATA_PATH/pfx"
mkdir -p "$WINEPREFIX"
cache_status=0
env functions="$functions" /bin/sh -ec "
  eval \"\$functions\"
  eval \"\$fake_initializer\"
  seed_prefix_from_template
" || cache_status=$?
chmod 700 "$template_dir"
check test "$cache_status" -eq 0
check test ! -e "$WINEPREFIX/system.reg"
check test "$(cat "$template_dir/ready")" = stale

prepare_template() {
  # shellcheck disable=SC2016 # expanded by the inner shell
  env functions="$functions" prepare="$prepare" verb=prepare-template /bin/sh -c '
    eval "$functions"
    eval "$fake_initializer"
    eval "$prepare"
  '
}

fixture
out=$(prepare_template) || out="failed $?"
slot=crossover-fixture-x86_64-unix
check test "$out" = "template $slot $(/usr/bin/shasum -a 256 < "$case_root/notproton-template/$slot/ready" | cut -d' ' -f1)"
check test ! -e "$WINEPREFIX/system.reg"
check /usr/bin/lockf -s -t 0 "$case_root/.notproton-template.lock" true
check test "$(prepare_template)" = "$out"

fixture
mkfifo "$case_root/held" "$case_root/done"
# shellcheck disable=SC2016 # expanded by the inner shell
/usr/bin/lockf -s "$case_root/.notproton-template.lock" sh -c 'echo held > "$1"; read -r _ < "$2"' sh \
  "$case_root/held" "$case_root/done" &
holder=$!
read -r _ < "$case_root/held"
out=$(prepare_template) || out="failed $?"
printf 'done\n' > "$case_root/done"
wait "$holder"
check test "$out" = "failed 1"
check grep -q '^=== no prefix template for the rebuild ===$' "$log"

printf 'seedcheck: %s failures\n' "$fails"
test "$fails" -eq 0
