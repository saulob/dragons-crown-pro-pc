#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds OpenSSL's static libcrypto and libssl for one Android ABI in an OpenSSL source tree (in-tree build). Run by
# tools/build-android.ps1 in an MSYS2 login shell; also works on Linux with a Linux NDK.
#   bash tools/build-openssl-android.sh <ndk> <android-arm64|android-x86_64> <api> <jobs> <openssl tree>
#   bash tools/build-openssl-android.sh --preflight <ndk> <android-arm64|android-x86_64> <api>
set -euo pipefail
usage() { echo "usage: $0 <ndk> <android-arm64|android-x86_64> <api> <jobs> <openssl tree> | --preflight <ndk> <target> <api>" >&2; exit 2; }
die() { echo "error: $*" >&2; exit 1; }

# Everything this script, OpenSSL's Configure and its Makefile run.
required=(bash sh perl make head tail sed grep awk sort uniq cut tr uname dirname basename mkdir rmdir cp mv rm cat ln
    chmod ls echo printf touch find xargs cmp)

preflight_only=0
if [ "${1:-}" = --preflight ]; then
    preflight_only=1
    shift
    [ $# -eq 3 ] || usage
else
    [ $# -eq 5 ] || usage
fi
target=$2
api=$3
case $target in
    android-arm64) triple=aarch64-linux-android macro=__aarch64__ ;;
    android-x86_64) triple=x86_64-linux-android macro=__x86_64__ ;;
    *) echo "unsupported target $target" >&2; exit 2 ;;
esac
case $api${4:-0} in *[!0-9]*) echo "api and jobs must be numbers" >&2; exit 2 ;; esac

# Only builtins until every tool is known to resolve. On MSYS2 they must be its own: Windows has a sort.exe, and a
# bash that starts WSL.
msys=0
case ${OSTYPE:-} in msys* | cygwin*) msys=1; required+=(cygpath) ;; esac
echo "preflight: PATH=$PATH"
bad=()
for tool in "${required[@]}"; do
    found=$(type -P "$tool" || true)
    if [ -z "$found" ]; then
        bad+=("$tool (not found)")
    elif [ $msys -eq 1 ] && [[ $found != /usr/bin/* && $found != /bin/* ]]; then
        bad+=("$tool (not the MSYS2 one: $found)")
    elif ! "$found" --version > /dev/null 2>&1 < /dev/null; then
        bad+=("$tool (does not run: $found)")
    fi
done
if [ ${#bad[@]} -ne 0 ]; then
    printf 'preflight: %s\n' "${bad[@]}" >&2
    die "the shell environment lacks ${#bad[@]} required tool(s)"
fi
echo "preflight: ${#required[@]} shell tools resolve and run; perl $(type -P perl), make $(type -P make)"
perl -MConfig -MCwd -MFindBin -MFile::Basename -MFile::Spec::Functions -MFile::Path -MIPC::Cmd -MPod::Usage -e 1 ||
    die "perl lacks a module OpenSSL's Configure uses"

to_posix() { if [ $msys -eq 1 ]; then cygpath -u "$1"; else printf '%s\n' "$1"; fi; }
ndk=$(to_posix "$1")
host=$(ls "$ndk/toolchains/llvm/prebuilt" 2> /dev/null | head -n 1)
bin=$ndk/toolchains/llvm/prebuilt/$host/bin
[ -n "$host" ] && [ -d "$bin" ] || die "no NDK toolchain under $ndk"

# Nothing inherited may pick another compiler or add flags.
unset CC CXX CPP AR RANLIB CROSS_COMPILE CFLAGS CXXFLAGS CPPFLAGS LDFLAGS LDLIBS MAKEFLAGS MFLAGS
export ANDROID_NDK_ROOT=$ndk
export PATH=$bin:$PATH
for tool in clang llvm-ar llvm-ranlib; do
    found=$(type -P "$tool" || true)
    [[ $found == "$bin"/* ]] || die "$tool is not the NDK's: ${found:-not found}"
done
# Configure names the NDK's <triple><api>-clang wrapper, a .cmd script on Windows hosts that make cannot run; this is
# the same compiler call.
cc="clang --target=$triple$api"
macros=$($cc -dM -E -x c - < /dev/null) || die "$cc does not run"
for expected in "__ANDROID__ 1" "__ANDROID_API__ __ANDROID_MIN_SDK_VERSION__" "__ANDROID_MIN_SDK_VERSION__ $api" "$macro 1"; do
    grep -qx "#define $expected" <<< "$macros" || die "$cc does not define $expected"
done
echo '#include <stdio.h>' | $cc -E -x c - > /dev/null || die "$cc does not find the Android sysroot headers"
echo "preflight: compiler $(type -P clang) --target=$triple$api; $(clang --version | head -n 1)"
if [ $preflight_only -eq 1 ]; then
    echo "preflight: passed"
    exit 0
fi

jobs=$4
tree=$(to_posix "$5")
[ -f "$tree/Configure" ] && [ -f "$tree/VERSION.dat" ] || die "not an OpenSSL source tree: $tree"
cd "$tree"
if [ ! -f configdata.pm ]; then
    # The API level is the compiler's --target; a -D here would redefine the macro the NDK clang already sets.
    perl ./Configure "$target" -fPIC no-shared no-module no-dso no-engine no-tests no-apps no-docs no-ui-console
fi
if grep -q '__ANDROID_API__' Makefile; then die "the generated Makefile defines __ANDROID_API__; delete $tree to configure again"; fi
make -j"$jobs" CC="$cc" build_generated
make -j"$jobs" CC="$cc" libcrypto.a libssl.a
for library in libcrypto.a libssl.a; do [ -f "$library" ] || die "$library was not produced"; done
[ -f include/openssl/opensslv.h ] && [ -f include/openssl/ssl.h ] || die "the OpenSSL headers are missing"
