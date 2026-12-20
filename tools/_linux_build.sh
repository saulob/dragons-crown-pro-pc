#!/usr/bin/env bash
# The toolchain of the Linux scripts and their CMake build tree: where it is and which toolchain it belongs to. Sourced,
# never run.

linux_compiler_works() { # compiler language standard
    command -v -- "$1" > /dev/null && echo 'int main() { return 0; }' | "$1" "-std=$3" -x "$2" -fsyntax-only - > /dev/null 2>&1
}

# Sets and exports CC and CXX for C11 and C++20. A compiler the caller names (CC, CXX, or CMake's CMAKE_C_COMPILER and
# CMAKE_CXX_COMPILER) is used or refused, never replaced; otherwise the first pair that works, clang first like build.sh.
linux_find_compilers() {
    local cc=${CC:-${CMAKE_C_COMPILER:-}} cxx=${CXX:-${CMAKE_CXX_COMPILER:-}} pair pairs=(clang:clang++ gcc:g++)
    if [[ $cxx == *clang++* ]]; then
        pairs=("${cxx/clang++/clang}:$cxx" "${pairs[@]}")
    elif [[ $cxx == *g++* ]]; then
        pairs=("${cxx/g++/gcc}:$cxx" "${pairs[@]}")
    elif [[ $cc == *clang* ]]; then
        pairs=("$cc:${cc/clang/clang++}" "${pairs[@]}")
    elif [[ $cc == *gcc* ]]; then
        pairs=("$cc:${cc/gcc/g++}" "${pairs[@]}")
    fi
    for pair in "${pairs[@]}"; do
        if linux_compiler_works "${cc:-${pair%%:*}}" c c11 && linux_compiler_works "${cxx:-${pair#*:}}" c++ c++20; then
            export CC="${cc:-${pair%%:*}}" CXX="${cxx:-${pair#*:}}"
            return 0
        fi
    done
    echo "ERROR: no C11 and C++20 compiler here: tried CC=${cc:-clang, gcc} and CXX=${cxx:-clang++, g++}." \
        'Set CC and CXX to installed ones (docs/LINUX.md names the build environment).' >&2
    return 1
}

# Inside ub-run a checkout builds in the work folder, so no other distribution shares its tree. The release mirror is
# that work folder and keeps build/cmake/linux. launcher/paths.cpp recognises build/cmake/<name>/bin.
linux_build_dir() { # root
    local root work
    root=$(realpath -m -- "$1")
    if [[ -n ${UB_RUN_ID:-} && -n ${UB_WORK:-} ]]; then
        work=$(realpath -m -- "$UB_WORK")
        [[ $root/ == "$work"/* ]] || { echo "$work/build/cmake/linux-checkout"; return; }
    fi
    echo "$root/build/cmake/linux"
}

linux_toolchain() { # cc
    local cmake
    cmake=$(readlink -f -- "$(command -v cmake)")
    printf 'cmake=%s, %s\n' "$cmake" "$("$cmake" --version | sed -n 1p)"
    printf 'cc=%s, %s\n' "$(readlink -f -- "$(command -v "$1")")" "$("$1" --version | sed -n 1p)"
    printf 'libc=%s\n' "$(getconf GNU_LIBC_VERSION)"
    printf 'system=%s\n' "$(. /etc/os-release 2>/dev/null; echo "${ID:-unknown} ${VERSION_ID:-}")"
}

# Why the tree cannot be used with this toolchain, or nothing.
linux_tree_problem() { # build_dir cc
    local dir=$1 cmake cached generated cmake_version cc_version
    [[ -e $dir/CMakeCache.txt || -e $dir/build.ninja ]] || return 0
    cmake=$(readlink -f -- "$(command -v cmake)")
    cached=$(sed -n 's/^CMAKE_COMMAND:INTERNAL=//p' "$dir/CMakeCache.txt" 2>/dev/null || true)
    if [[ -z $cached || ! $cached -ef $cmake ]]; then
        echo "its CMakeCache.txt names ${cached:-no cmake}"
        return 0
    fi
    # A failed configure rewrites the cache and leaves the old build.ninja, so the manifest is checked by itself.
    if [[ -e $dir/build.ninja ]]; then
        generated=$(sed -nE '/ --regenerate-during-build /{s/.* ([^ ]+) --regenerate-during-build .*/\1/p;q}' "$dir/build.ninja")
        if [[ -z $generated || ! $generated -ef $cmake ]]; then
            echo "its build.ninja runs ${generated:-an unknown cmake}"
            return 0
        fi
    fi
    if [[ -f $dir/.dcp_toolchain ]]; then
        [[ $(<"$dir/.dcp_toolchain") == "$(linux_toolchain "$2")" ]] ||
            echo "it was configured with $(paste -sd ';' "$dir/.dcp_toolchain")"
        return 0
    fi
    cmake_version=$("$cmake" --version | sed -nE '1s/.*version ([^ ]+).*/\1/p')
    cc_version=$("$2" --version | sed -nE '1s/.*version ([0-9.]+).*/\1/p')
    grep -qsF "set(CMAKE_C_COMPILER_VERSION \"$cc_version\")" "$dir/CMakeFiles/$cmake_version/CMakeCCompiler.cmake" ||
        echo "it was not configured with CMake $cmake_version and compiler $cc_version"
}

linux_require_tree() { # build_dir cc
    local problem
    problem=$(linux_tree_problem "$1" "$2")
    [[ -n $problem ]] || return 0
    printf 'ERROR: %s belongs to another toolchain: %s.\n' "$1" "$problem" >&2
    printf 'In use here: %s\nThe tree was left untouched. Add --clean to the tools/build.sh command to delete and rebuild it.\n' \
        "$(linux_toolchain "$2" | paste -sd ';')" >&2
    return 1
}

linux_configure() { # root build_dir config cc cxx
    local dir=$2
    linux_require_tree "$dir" "$4" || return 1
    if [[ -f $dir/build.ninja && -f $dir/.dcp_configured ]] && grep -qsx "CMAKE_BUILD_TYPE:STRING=$3" "$dir/CMakeCache.txt"; then
        return 0
    fi
    printf '\n==> Configuring %s\n' "$dir"
    mkdir -p -- "$dir" || return 1
    rm -f -- "$dir/.dcp_configured"
    linux_toolchain "$4" > "$dir/.dcp_toolchain" || return 1
    cmake -S "$1" -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE="$3" -DCMAKE_C_COMPILER="$4" -DCMAKE_CXX_COMPILER="$5" || return 1
    touch -- "$dir/.dcp_configured"
}

linux_clean_tree() { # build_dir
    local dir
    dir=$(realpath -m -- "$1")
    case $dir in
        */.git/*|*/.claude/*) ;;
        /?*/build/cmake/linux|/?*/build/cmake/linux-checkout) rm -rf -- "$dir"; return ;;
    esac
    echo "ERROR: refusing to delete $dir: not a Linux build tree" >&2
    return 1
}
