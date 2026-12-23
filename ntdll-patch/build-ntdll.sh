#!/bin/sh
# Script to apply patches and throw them into the CrossOver setup, testing tool
#
#   ./build-ntdll.sh            build and verify
#   ./build-ntdll.sh --install  also copy into the bridge
#
set -eu

here="$(cd "$(dirname "$0")" && pwd)"
cd "$here"

CX_ROOT="${CX_ROOT:-/Applications/CrossOver Preview.app/Contents/SharedSupport/CrossOver}"
BRIDGE_DIR="${BRIDGE_DIR:-$HOME/Library/Application Support/notproton/bridge}"
OUT="${OUT:-$here/build}"

ROSETTA_CLEAN_X86_64=04c7200b6645decb7c2d1ba6b0195abc9af83257072558d11aa72cc067ac3377
ROSETTA_CLEAN_I386=94cc7c14c1e9dcf58ef501015c115f8405c73b2a65cefe31faa5d9e47f36e58b
ROSETTA_PATCHED_X86_64=b6a98622fb8f7e6a998bc038f442b17d257da3df5e9e135f0c35f7bbc46ea5d6
ROSETTA_PATCHED_I386=25bfde1f50ee96485763968ef10b9d9ad35e38214232f17ebdc009b098af44a0

CX26_CLEAN_X86_64=6dff64c00793ce92124f1316985c63783f539f26b392975c70f57637458d2387
CX26_CLEAN_I386=2c60ee6b00dd13b7f6cb11017778a041ba6a321eaea194f1fa0dca7eab8403e2
CX26_PATCHED_X86_64=c0e21a9a5250f0a97c08d3c3e1798566255387213e2553b1e555264fb9ded97e
CX26_PATCHED_I386=e641d7b2e81ee13877823494679ba2d87e0d61b8a87e8a1ce92b4fe73631ae74

FEX_CLEAN_X86_64=f4fa556a3dc20f6e966a803f5de554359227a61a24cd5b5a2ad88a427ceeec58
FEX_CLEAN_I386=09474795d6f306163cebab6429819999fcff50e07dbc4b067a90ec4f74a3a7d7
FEX_CLEAN_AARCH64=7823d71fbce6c9947163bf8b96beb299eabb02878245bcaf6759f2a22e81f071
FEX_PATCHED_X86_64=fa8cd8fe7c4c19effade92d55b00fa946b630ab13cbb6721076848238c1dcf6a
FEX_PATCHED_I386=a52b4d9a992cef82a4eaa1acf05f5d9413921f5c108d942842d7912747513ee0
FEX_PATCHED_AARCH64=f6b565b34e491157ebc7bfff7a08c2bf049b8510c5381a6dcad4f6e84bcc1224

ROSETTA41069_CLEAN_X86_64=5b388fd48823e905616432fba627eb48f68dc14383963bb213d55db3f691b1b9
ROSETTA41069_CLEAN_I386=e7da2a712870222942ef27a80b3bf4fa70fc8545dd1a64bdc7f2fa24a38debc3
ROSETTA41069_PATCHED_X86_64=9569625387cf179d306b004c556273e2ec15811b2cfd51f21d078e2a0aa06f7f
ROSETTA41069_PATCHED_I386=0d8e3ebb57b3173f675eef5e3a0950052c592efa10a7a10193b0beb811b55ea5

FEX41069_CLEAN_X86_64=1b02dcf6ad9d9490870f1127a421c4c0d1471c65ec1574e1e84c05d69801ac7e
FEX41069_CLEAN_I386=66b1a244a611795c59a93a9491d17f36c98cd8db9be495004a37864e0e5ed4a5
FEX41069_CLEAN_AARCH64=77ca83b2e1a3a1242f9d2d8868328262b2bcfc3f59bacf8b9389ea7e797ea852
FEX41069_PATCHED_X86_64=7548abd874656f6a6455e7fac659020ed755d92f4e1929a33097bbde964699f5
FEX41069_PATCHED_I386=177ae7590b7823180d16bd91a6b2362bad177213b3cac75d812587372f26a785
FEX41069_PATCHED_AARCH64=ddb90c27d925d4d35018bed9cbb3b709e4e40efb1326fb985f5969b6c73b31d9

ROSETTA41073_CLEAN_X86_64=f489347e59d4e8b43c2b0d2abbff9ee31e2059d45fd75fc04e2f4c0d8b04464a
ROSETTA41073_CLEAN_I386=5249b95eea6df765257b2e5212831f511d8f66134abe3c231b8e73d8f5b4707e
ROSETTA41073_PATCHED_X86_64=901bff9138707d90efecc592bd9bd3062075a350add4b3a283b089c1da635a61
ROSETTA41073_PATCHED_I386=7d3df0ee9dd61693293ba74a8d2c588b4dce26fb7f7a78c0c5ed5bdc58869e14

FEX41073_CLEAN_X86_64=3d24426735defd222fd9518b094b738dc1c12afd13efc41a855013ed0f825129
FEX41073_CLEAN_I386=3ee764335e50709285361e2542731385f0b06e593a76aa84a3c328c278164c4f
FEX41073_CLEAN_AARCH64=a6678f9d0818e1cdb325e1ce8a07a540433f544b6f756c52a6ab1cfd3f632408
FEX41073_PATCHED_X86_64=2b47ed8c19d1d15d0f82519d39d64bf34113b285c4ada325bb64c5e587326d33
FEX41073_PATCHED_I386=723ed49d1b35767cb742185cc613cb4c0c84343e34ee460010198729c127a572
FEX41073_PATCHED_AARCH64=a4391a8d15e12a513f7b0414277295c6d3840f71b17b57f38a860eb351d375ac

ROSETTA41303_CLEAN_X86_64=ef878e75661de8d955a42dc2fc76a84ca95574d48923dfc7f3f7db04a4d4f2b6
ROSETTA41303_CLEAN_I386=0d30cee32e00f3ee7749a58c61b9c49be5388b42e41682c33a1e54e6ea294d31
ROSETTA41303_PATCHED_X86_64=503c4a6f71822b212bcfaaf210ba76e838998fa2c61957a64e5c0da3f9b3a6e9
ROSETTA41303_PATCHED_I386=5aee1abf661dd38d2ac3fad311c4bfddce41dc714bd7d622f6fa15f4b2b9a807

FEX41303_CLEAN_X86_64=ef878e75661de8d955a42dc2fc76a84ca95574d48923dfc7f3f7db04a4d4f2b6
FEX41303_CLEAN_I386=4e8d8b4b54da99252423c7967d779d34976620a56bedaec38529d1f4b710f26a
FEX41303_CLEAN_AARCH64=3c2d6459113d4418a1135d7d5afe3a47c4a8c017aec389a987efa991bfeceda8
FEX41303_PATCHED_X86_64=503c4a6f71822b212bcfaaf210ba76e838998fa2c61957a64e5c0da3f9b3a6e9
FEX41303_PATCHED_I386=f5ed5a1cc75ef5b6e6c82664f9a9a2dd59670c31e368a240a918e87daaa28aec
FEX41303_PATCHED_AARCH64=8969656186e52324c6592579fa29ed898b6c288ad3851ce358fb7f776b1f7750

ROSETTA41428_CLEAN_X86_64=a910e61998ae456005117d8201967fb56c4a4623ffaf1953802aab8cdf792d6f
ROSETTA41428_CLEAN_I386=422e47e406eb9e63fb7354f442bc01245a0dbeb3b3c9edf30844401647105ab8
ROSETTA41428_PATCHED_X86_64=fb2b3634a945717d02e2eaad5836ba956f9217c27378879dfe0e1469ddb80297
ROSETTA41428_PATCHED_I386=91251fafbaf9f8b63d8883e9734696a80da11ee186e2a75158e58b7a52f7639a

FEX41428_CLEAN_X86_64=a910e61998ae456005117d8201967fb56c4a4623ffaf1953802aab8cdf792d6f
FEX41428_CLEAN_I386=a410b950a4c717beb2b27165b616fef044770497677b885c7a76cd9d08b29707
FEX41428_CLEAN_AARCH64=391bf63aeda97627849edc9df06e53cd569180370d45985f66ceb57668e5f44d
FEX41428_PATCHED_X86_64=fb2b3634a945717d02e2eaad5836ba956f9217c27378879dfe0e1469ddb80297
FEX41428_PATCHED_I386=6c9b3e4f15238ba7d27e9829b39762f1f9e444058728dadcf4365b14dbd0b525
FEX41428_PATCHED_AARCH64=76c234e0100321ef59907db42b0dc3eae9c2dc440144d42222d888c1bdc05481

ROSETTA41531_CLEAN_X86_64=653958c986f8e7202880504a263899614a22f2443d17ee420370ff15247fe272
ROSETTA41531_CLEAN_I386=12d6ef023fa109fba6fa7ee3c484ed0f1dead6d0512f0bc05e5ca7cf45570939
ROSETTA41531_PATCHED_X86_64=65d9f054e3b913bfb5b4da2dc685ee4d4f32d62be3166e45b142e64fb3089d41
ROSETTA41531_PATCHED_I386=023cf9de484a004467e87436ccd4925e1210cbfcb4801e922b355635a243d9cf

FEX41531_CLEAN_X86_64=653958c986f8e7202880504a263899614a22f2443d17ee420370ff15247fe272
FEX41531_CLEAN_I386=583a73b3d3b03feb2b1a6eaf408f3bd17f49a6b0203102ce00e472a6c1bb057d
FEX41531_CLEAN_AARCH64=3768ab76a2296f2eb62ce857c2ec6251e3bee06829078733fecb7b297b91e23f
FEX41531_PATCHED_X86_64=65d9f054e3b913bfb5b4da2dc685ee4d4f32d62be3166e45b142e64fb3089d41
FEX41531_PATCHED_I386=3b4f4deb6d46e3ac484dcd93ec0711b37f9717c0cefde4455650aab6fc60ac05
FEX41531_PATCHED_AARCH64=0494535d26c877175f92e3b671a06a0b817a32d08b4b2b67d9db4dc53f7f3db0

install=0
[ "${1:-}" = "--install" ] && install=1

die() { echo "error: $*" >&2; exit 1; }
sha() { shasum -a 256 "$1" | cut -d' ' -f1; }

command -v python3 >/dev/null || die "python3 not found"

OBJCOPY=/opt/homebrew/opt/llvm/bin/llvm-objcopy

flavor_of() {
    for cand in "$CX_ROOT/lib/wine/aarch64-windows/ntdll.dll.notproton-orig" \
                "$CX_ROOT/lib/wine/aarch64-windows/ntdll.dll"; do
        [ -f "$cand" ] || continue
        case "$(sha "$cand")" in
            "$FEX_CLEAN_AARCH64")      echo fex; return 0 ;;
            "$FEX41069_CLEAN_AARCH64") echo fex-41069; return 0 ;;
            "$FEX41073_CLEAN_AARCH64") echo fex-41073; return 0 ;;
            "$FEX41303_CLEAN_AARCH64") echo fex-41303; return 0 ;;
            "$FEX41428_CLEAN_AARCH64") echo fex-41428; return 0 ;;
            "$FEX41531_CLEAN_AARCH64") echo fex-41531; return 0 ;;
        esac
    done
    for cand in "$CX_ROOT/lib/wine/x86_64-windows/ntdll.dll.notproton-orig" \
                "$CX_ROOT/lib/wine/x86_64-windows/ntdll.dll"; do
        [ -f "$cand" ] || continue
        case "$(sha "$cand")" in
            "$ROSETTA_CLEAN_X86_64")      echo rosetta; return 0 ;;
            "$ROSETTA41069_CLEAN_X86_64") echo rosetta-41069; return 0 ;;
            "$ROSETTA41073_CLEAN_X86_64") echo rosetta-41073; return 0 ;;
            "$ROSETTA41303_CLEAN_X86_64") echo rosetta-41303; return 0 ;;
            "$ROSETTA41428_CLEAN_X86_64") echo rosetta-41428; return 0 ;;
            "$ROSETTA41531_CLEAN_X86_64") echo rosetta-41531; return 0 ;;
            "$CX26_CLEAN_X86_64")         echo cx26; return 0 ;;
        esac
    done
    die "no ntdll under $CX_ROOT/lib/wine matches a pinned build
       pass FLAVOR=rosetta, rosetta-41069, rosetta-41073, rosetta-41303, rosetta-41428, rosetta-41531, cx26, fex, fex-41069, fex-41073, fex-41303, fex-41428 or fex-41531 to choose the pins anyway"
}

if [ -z "${FLAVOR:-}" ]; then
    FLAVOR="$(flavor_of)"
fi

case "$FLAVOR" in
    rosetta)       tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc"; BUILD=27.0.0.40921 ;;
    rosetta-41069) tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc"; BUILD=27.0.0.41069 ;;
    rosetta-41073) tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc"; BUILD=27.0.0.41073 ;;
    rosetta-41303) tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc"; BUILD=27.0.0.41303 ;;
    rosetta-41428) tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc"; BUILD=27.0.0.41428 ;;
    rosetta-41531) tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc"; BUILD=27.0.0.41531 ;;
    cx26)          tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc"; BUILD=26.3.0.39832 ;;
    fex)           tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc clang ld.lld"
                   BUILD=27.0.0.40921-fex ;;
    fex-41069)     tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc clang ld.lld"
                   BUILD=27.0.0.41069-fex ;;
    fex-41073)     tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc clang ld.lld"
                   BUILD=27.0.0.41073-fex ;;
    fex-41303)     tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc clang ld.lld"
                   BUILD=27.0.0.41303-fex ;;
    fex-41428)     tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc clang ld.lld"
                   BUILD=27.0.0.41428-fex ;;
    fex-41531)     tools="x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc clang ld.lld"
                   BUILD=27.0.0.41531-fex ;;
    *)             die "unknown flavor $FLAVOR, expected rosetta, rosetta-41069, rosetta-41073, rosetta-41303, rosetta-41428, rosetta-41531, cx26, fex, fex-41069, fex-41073, fex-41303, fex-41428 or fex-41531" ;;
esac

for t in $tools; do
    command -v "$t" >/dev/null || die "$t not found (brew install mingw-w64 llvm)"
done

if [ "${FLAVOR%%-*}" = fex ] && [ ! -x "$OBJCOPY" ]; then
    die "$OBJCOPY not found (brew install llvm)"
fi

echo "==> $FLAVOR flavor, reading $CX_ROOT/lib/wine"

clean_for() {
    arch="$1"; want="$2"
    for cand in "$CX_ROOT/lib/wine/$arch/ntdll.dll.notproton-orig" \
                "$CX_ROOT/lib/wine/$arch/ntdll.dll"; do
        [ -f "$cand" ] || continue
        [ "$(sha "$cand")" = "$want" ] || continue
        echo "$cand"
        return 0
    done
    die "no clean $arch ntdll.dll found under $CX_ROOT/lib/wine/$arch
       expected sha256 $want
       extract a clean ntdll.dll from the CrossOver installer and point CX_ROOT at it"
}

mkdir -p "$OUT"

patch_one() {
    arch="$1"; builder="$2"; variant="$3"; payload="$4"; want_in="$5"; want_out="$6"
    src="$(clean_for "$arch" "$want_in")"
    dst="$OUT/$arch/ntdll.dll"
    mkdir -p "$OUT/$arch"
    echo "==> building $arch payload from ${src##*/}"
    ./"$builder" "$src" "$variant" >/dev/null
    echo "==> patching $arch"
    python3 apply.py "$src" "$dst" "$payload" >/dev/null
    got="$(sha "$dst")"
    [ "$got" = "$want_out" ] || die "$arch output hash $got, expected $want_out
       the patch no longer reproduces the known-good binary, do not ship this"
    echo "==> built $arch ntdll.dll  $(stat -f %z "$dst") bytes  $(echo "$got" | cut -c1-16)"
}

case "$FLAVOR" in
    rosetta)
        ARCHES="x86_64-windows i386-windows"
        patch_one x86_64-windows build.sh   rosetta detour2.bin \
            "$ROSETTA_CLEAN_X86_64" "$ROSETTA_PATCHED_X86_64"
        patch_one i386-windows   build32.sh rosetta detour32.bin \
            "$ROSETTA_CLEAN_I386"   "$ROSETTA_PATCHED_I386"
        ;;
    cx26)
        ARCHES="x86_64-windows i386-windows"
        patch_one x86_64-windows build.sh   cx26 detour2-cx26.bin \
            "$CX26_CLEAN_X86_64" "$CX26_PATCHED_X86_64"
        patch_one i386-windows   build32.sh cx26 detour32-cx26.bin \
            "$CX26_CLEAN_I386"   "$CX26_PATCHED_I386"
        ;;
    fex)
        # The FEX build ships a version of Wine that runs through Rosetta as well as
        # the FEX/ARM version, so all three ntdlls need patching.
        ARCHES="x86_64-windows i386-windows aarch64-windows"
        patch_one x86_64-windows  build.sh   fex detour2-fex.bin \
            "$FEX_CLEAN_X86_64"  "$FEX_PATCHED_X86_64"
        patch_one i386-windows    build32.sh fex detour32-fex.bin \
            "$FEX_CLEAN_I386"    "$FEX_PATCHED_I386"
        patch_one aarch64-windows build64.sh fex detour64-fex.bin \
            "$FEX_CLEAN_AARCH64" "$FEX_PATCHED_AARCH64"
        ;;
    rosetta-41069)
        ARCHES="x86_64-windows i386-windows"
        patch_one x86_64-windows build.sh   41069 detour2-41069.bin \
            "$ROSETTA41069_CLEAN_X86_64" "$ROSETTA41069_PATCHED_X86_64"
        patch_one i386-windows   build32.sh 41069 detour32-41069.bin \
            "$ROSETTA41069_CLEAN_I386"   "$ROSETTA41069_PATCHED_I386"
        ;;
    fex-41069)
        ARCHES="x86_64-windows i386-windows aarch64-windows"
        patch_one x86_64-windows  build.sh   fex-41069 detour2-fex-41069.bin \
            "$FEX41069_CLEAN_X86_64"  "$FEX41069_PATCHED_X86_64"
        patch_one i386-windows    build32.sh fex-41069 detour32-fex-41069.bin \
            "$FEX41069_CLEAN_I386"    "$FEX41069_PATCHED_I386"
        patch_one aarch64-windows build64.sh fex-41069 detour64-fex-41069.bin \
            "$FEX41069_CLEAN_AARCH64" "$FEX41069_PATCHED_AARCH64"
        ;;
    rosetta-41073)
        ARCHES="x86_64-windows i386-windows"
        patch_one x86_64-windows build.sh   41073 detour2-41073.bin \
            "$ROSETTA41073_CLEAN_X86_64" "$ROSETTA41073_PATCHED_X86_64"
        patch_one i386-windows   build32.sh 41073 detour32-41073.bin \
            "$ROSETTA41073_CLEAN_I386"   "$ROSETTA41073_PATCHED_I386"
        ;;
    rosetta-41303)
        ARCHES="x86_64-windows i386-windows"
        patch_one x86_64-windows build.sh   fex-41303 detour2-fex-41303.bin \
            "$ROSETTA41303_CLEAN_X86_64" "$ROSETTA41303_PATCHED_X86_64"
        patch_one i386-windows   build32.sh 41303 detour32-41303.bin \
            "$ROSETTA41303_CLEAN_I386"   "$ROSETTA41303_PATCHED_I386"
        ;;
    rosetta-41428)
        ARCHES="x86_64-windows i386-windows"
        patch_one x86_64-windows build.sh   fex-41428 detour2-fex-41428.bin \
            "$ROSETTA41428_CLEAN_X86_64" "$ROSETTA41428_PATCHED_X86_64"
        patch_one i386-windows   build32.sh 41428 detour32-41428.bin \
            "$ROSETTA41428_CLEAN_I386"   "$ROSETTA41428_PATCHED_I386"
        ;;
    rosetta-41531)
        ARCHES="x86_64-windows i386-windows"
        patch_one x86_64-windows build.sh   fex-41428 detour2-fex-41428.bin \
            "$ROSETTA41531_CLEAN_X86_64" "$ROSETTA41531_PATCHED_X86_64"
        patch_one i386-windows   build32.sh 41428 detour32-41428.bin \
            "$ROSETTA41531_CLEAN_I386"   "$ROSETTA41531_PATCHED_I386"
        ;;
    fex-41073)
        ARCHES="x86_64-windows i386-windows aarch64-windows"
        patch_one x86_64-windows  build.sh   fex-41073 detour2-fex-41073.bin \
            "$FEX41073_CLEAN_X86_64"  "$FEX41073_PATCHED_X86_64"
        patch_one i386-windows    build32.sh fex-41073 detour32-fex-41073.bin \
            "$FEX41073_CLEAN_I386"    "$FEX41073_PATCHED_I386"
        patch_one aarch64-windows build64.sh fex-41073 detour64-fex-41073.bin \
            "$FEX41073_CLEAN_AARCH64" "$FEX41073_PATCHED_AARCH64"
        ;;
    fex-41303)
        ARCHES="x86_64-windows i386-windows aarch64-windows"
        patch_one x86_64-windows  build.sh   fex-41303 detour2-fex-41303.bin \
            "$FEX41303_CLEAN_X86_64"  "$FEX41303_PATCHED_X86_64"
        patch_one i386-windows    build32.sh fex-41303 detour32-fex-41303.bin \
            "$FEX41303_CLEAN_I386"    "$FEX41303_PATCHED_I386"
        patch_one aarch64-windows build64.sh fex-41303 detour64-fex-41303.bin \
            "$FEX41303_CLEAN_AARCH64" "$FEX41303_PATCHED_AARCH64"
        ;;
    fex-41428)
        ARCHES="x86_64-windows i386-windows aarch64-windows"
        patch_one x86_64-windows  build.sh   fex-41428 detour2-fex-41428.bin \
            "$FEX41428_CLEAN_X86_64"  "$FEX41428_PATCHED_X86_64"
        patch_one i386-windows    build32.sh fex-41428 detour32-fex-41428.bin \
            "$FEX41428_CLEAN_I386"    "$FEX41428_PATCHED_I386"
        patch_one aarch64-windows build64.sh fex-41428 detour64-fex-41428.bin \
            "$FEX41428_CLEAN_AARCH64" "$FEX41428_PATCHED_AARCH64"
        ;;
    fex-41531)
        ARCHES="x86_64-windows i386-windows aarch64-windows"
        patch_one x86_64-windows  build.sh   fex-41428 detour2-fex-41428.bin \
            "$FEX41531_CLEAN_X86_64"  "$FEX41531_PATCHED_X86_64"
        patch_one i386-windows    build32.sh fex-41428 detour32-fex-41428.bin \
            "$FEX41531_CLEAN_I386"    "$FEX41531_PATCHED_I386"
        patch_one aarch64-windows build64.sh fex-41428 detour64-fex-41428.bin \
            "$FEX41531_CLEAN_AARCH64" "$FEX41531_PATCHED_AARCH64"
        ;;
esac

if [ "$install" -eq 0 ]; then
    echo "==> not installing, pass --install to stage into the bridge"
    exit 0
fi

for arch in $ARCHES; do
    d="$BRIDGE_DIR/wine/$BUILD/$arch"
    mkdir -p "$d"
    cp "$OUT/$arch/ntdll.dll" "$d/ntdll.dll"
    echo "==> installed $arch  $(sha "$d/ntdll.dll" | cut -c1-16)  $d/ntdll.dll"
done
echo "==> setting build $BUILD up in NotProton copies these into its runner clone"
