#!/bin/sh
set -e
out="$1"
cc="${CC:-clang}"
min="${MIN_VER:-15.0}"
ran=0
for a in arm64 x86_64; do
  if ! arch "-$a" /usr/bin/true 2> /dev/null; then
    echo "==> $a npload checks skipped, this Mac can't run $a"
    continue
  fi
  d="$out/$a"
  mkdir -p "$d"
  set -- -arch "$a" -mmacosx-version-min="$min" -std=c17 -O1 -Wall -Wextra
  "$cc" "$@" -dynamiclib -o "$d/npload.so" plugin-host/npload.c
  "$cc" "$@" -o "$d/nploadcheck" plugin-host/tests/nploadcheck.c
  for n in a b; do "$cc" "$@" -dynamiclib -DNAME="\"$n\"" -o "$d/load-$n.dylib" plugin-host/tests/loadfixture.c; done
  "$cc" "$@" -dynamiclib -DNAME='"shim"' -DSHIM -o "$d/load-shim.dylib" plugin-host/tests/loadfixture.c
  "$d/nploadcheck" "$d/npload.so" "$d"
  ran=1
done
[ "$ran" = 1 ] || { echo "npload checks: nothing ran"; exit 1; }
