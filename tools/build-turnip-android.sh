#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Optional, for driver development: the APK already bundles the Turnip of android/turnip-driver.txt. Builds Turnip
# (Mesa's Vulkan driver for Adreno, KGSL backend) for Android arm64 from the same release, packaged for the launcher's
# "Import Turnip driver package": a zip with meta.json, libvulkan_freedreno.so and Mesa's license.
# Linux or WSL; needs git, python3 (venv), bison, flex, glslangValidator, pkg-config, ninja and zip, and the NDK of
# android/gradle.properties.
#   NDK=<android-ndk> bash tools/build-turnip-android.sh [output directory, default build/android/turnip]
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
MESA_TAG=mesa-26.3.1
MESA_COMMIT=fec8830e9c94b1d67f3d8469467d5529fb2978cd
MESA_PIP="meson==1.12.1 mako==1.4.3 pyyaml==6.0.3 packaging==26.3"
API=30
NDK=${NDK:?NDK=<Android NDK directory>}
out=$(mkdir -p "${1:-$root/build/android/turnip}" && cd "${1:-$root/build/android/turnip}" && pwd)
case $out in "$root"|"$root/"|/|"") echo "refusing output directory $out" >&2; exit 1 ;; esac
src=$out/mesa
venv=$out/venv
build=$out/build
tc=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
for tool in git python3 bison flex glslangValidator pkg-config ninja zip; do
    command -v "$tool" > /dev/null || { echo "missing: $tool" >&2; exit 1; }
done
[ -x "$tc/aarch64-linux-android$API-clang" ] || { echo "no Linux NDK toolchain at $tc" >&2; exit 1; }

if [ ! -d "$src/.git" ]; then
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$MESA_TAG" https://gitlab.freedesktop.org/mesa/mesa.git "$src"
fi
head=$(git -C "$src" rev-parse HEAD)
[ "$head" = "$MESA_COMMIT" ] || { echo "$src is at $head, not $MESA_TAG ($MESA_COMMIT); delete it to refetch" >&2; exit 1; }
if [ ! -x "$venv/bin/meson" ]; then
    python3 -m venv "$venv"
    # shellcheck disable=SC2086
    "$venv/bin/pip" install -q $MESA_PIP
fi
export PATH=$venv/bin:$PATH

mkdir -p "$out/pkgconfig"
cat > "$out/android-aarch64.ini" <<EOF
[binaries]
ar = '$tc/llvm-ar'
c = ['$tc/aarch64-linux-android$API-clang']
cpp = ['$tc/aarch64-linux-android$API-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$tc/llvm-strip'
pkg-config = ['env', 'PKG_CONFIG_LIBDIR=$out/pkgconfig', '/usr/bin/pkg-config']

[built-in options]
c_args = ['-ffile-prefix-map=$src/=mesa/']
cpp_args = ['-ffile-prefix-map=$src/=mesa/']
cpp_link_args = ['-static-libstdc++', '-Wl,-z,max-page-size=16384']
c_link_args = ['-Wl,-z,max-page-size=16384']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF
if [ ! -d "$build" ]; then
    (cd "$src" && meson setup "$build" --cross-file "$out/android-aarch64.ini" \
        -Dbuildtype=release -Dplatforms=android -Dplatform-sdk-version=$API -Dandroid-stub=true \
        -Dgallium-drivers= -Degl=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dglx=disabled \
        -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl -Db_lto=false -Dstrip=true -Dllvm=disabled \
        -Dvalgrind=disabled -Dandroid-libbacktrace=disabled)
fi
ninja -C "$build" -j 4 src/freedreno/vulkan/libvulkan_freedreno.so

stage=$out/package
rm -rf -- "$stage"
mkdir -p "$stage"
cp "$build/src/freedreno/vulkan/libvulkan_freedreno.so" "$stage/"
cp "$src/docs/license.rst" "$stage/MESA-LICENSE.rst"
cat > "$stage/meta.json" <<EOF
{
  "schemaVersion": 1,
  "name": "Turnip $MESA_TAG",
  "description": "Mesa Turnip (KGSL) for Adreno, built by tools/build-turnip-android.sh",
  "author": "Mesa",
  "packageVersion": "1",
  "vendor": "Mesa",
  "driverVersion": "$MESA_TAG ($MESA_COMMIT)",
  "minApi": $API,
  "libraryName": "libvulkan_freedreno.so"
}
EOF
zip_file=$out/turnip-$MESA_TAG-android-arm64.zip
rm -f -- "$zip_file"
(cd "$stage" && zip -q -X "$zip_file" meta.json libvulkan_freedreno.so MESA-LICENSE.rst)
echo "package: $zip_file"
sha256sum "$zip_file" "$stage/libvulkan_freedreno.so"
