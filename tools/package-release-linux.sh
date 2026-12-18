#!/usr/bin/env bash
# Builds the Linux AppImage for a checkout that lives on a Windows drive and copies the result into its dist/ folder.
# tools/package-release.ps1 starts this through wsl.exe. Local only: nothing is published, tagged or uploaded.
#
#   tools/package-release-linux.sh [--clean] [--skip-build]
#
# A Windows drive is slow to build on and has no Unix file modes, so the sources are mirrored (only what changed) into
# ${DCP_WSL_BUILD_DIR:-${UB_WORK:-~/.cache/dragons-crown-pro-pc-build}}, where tools/package-linux.sh builds and packages them.
# Needs the build environment of UbuntuBuild (or of packaging/linux/ci-deps.sh) and rsync; nothing is installed here.
set -euo pipefail
[[ -z ${UB_RUN_ID:-} && -x /opt/ubuntu-build/bin/ub-run ]] && exec /opt/ubuntu-build/bin/ub-run --project dcp --config release -- bash "$0" "$@"
source=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
clean=0 skip_build=0
while (($#)); do
    case $1 in
        --clean) clean=1 ;;
        --skip-build) skip_build=1 ;;
        -h|--help) sed -n '2,9p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

step() { printf '\n==> %s\n' "$*"; }
die() { echo "ERROR: $*" >&2; exit 1; }

[[ $(uname -s) == Linux && $(uname -m) == x86_64 ]] || die 'This needs Linux x86_64 (WSL2 on a 64-bit PC).'
command -v rsync >/dev/null || die 'rsync is missing. UbuntuBuild is provisioned once for all projects (ub-doctor checks it); on another Ubuntu 20.04 machine run packaging/linux/ci-deps.sh.'

cache_root=$(realpath -m -- "${XDG_CACHE_HOME:-$HOME/.cache}")
mirror=$(realpath -m -- "${DCP_WSL_BUILD_DIR:-${UB_WORK:-$cache_root/dragons-crown-pro-pc-build}}")
home_dir=$(realpath -m -- "$HOME")
[[ $mirror != / && $mirror != "$home_dir" && $mirror != "$cache_root" && $mirror != "$source" &&
   $mirror != "$source"/* && $source != "$mirror"/* ]] || die "Unsafe mirror directory: $mirror"
case "$mirror/" in */.git/*|*/.claude/*) die "Unsafe mirror directory: $mirror" ;; esac
mkdir -p "$mirror"

step "Mirroring the sources into $mirror"
# Content, not timestamps, decides what is copied: a restored older file must still rebuild.
rsync -rl --checksum --no-times --delete --chmod=D755,F644 \
    --exclude '/.git' --exclude '/game' --exclude '/user' --exclude '/cache' --exclude '/logs' --exclude '/build' \
    --exclude '/dist' --exclude '/out' --exclude '/.venv' --exclude '/sprite_workspace' "$source/" "$mirror/"
chmod +x "$mirror"/tools/*.sh "$mirror"/packaging/linux/*.sh "$mirror"/packaging/linux/AppRun

cd "$mirror"
if ((clean)); then
    # shellcheck source=_linux_build.sh
    . tools/_linux_build.sh
    linux_clean_tree "$(linux_build_dir "$mirror")"
fi
rm -rf dist
args=()
((skip_build)) && args+=(--skip-build)
bash tools/package-linux.sh "${args[@]}"

step "Copying the AppImage into $source/dist"
mkdir -p "$source/dist"
shopt -s nullglob
images=(dist/DragonsCrownProPC-v*-x86_64.AppImage)
((${#images[@]} == 1)) || die "Expected one AppImage in $mirror/dist, found ${#images[@]}"
name=$(basename -- "${images[0]}" .AppImage)
rm -rf "$source/dist/$name.AppImage" "$source/dist/$name.AppImage.sha256" "$source/dist/$name-symbols"
cp -- "dist/$name.AppImage" "dist/$name.AppImage.sha256" "$source/dist/"
cp -r -- "dist/$name-symbols" "$source/dist/"
(cd "$source/dist" && sha256sum -c "$name.AppImage.sha256")
printf '\nLinux AppImage: %s\n' "$source/dist/$name.AppImage"
