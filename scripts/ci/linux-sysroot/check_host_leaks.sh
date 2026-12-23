#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# The host-leak guard of the Linux build (doc/release_channels.md): fails when the compile or
# the link read a header or library of the runner (/usr, /lib) instead of the Ubuntu 24.04
# sysroot, which would break the glibc / libstdc++ floor without a symbol showing it.
# usage: check_host_leaks.sh <sysroot> <build-directory> <gcc>   (<gcc>: e.g. gcc-14)
# Looks at (and only at):
#   1. CMakeCache.txt: library and include variables (names ending _LIBRARY, _LIBRARIES,
#      _INCLUDE_DIR, _INCLUDE_DIRS, _LIBDIR, _LIBRARY_DIRS, _LIBRARY_RELEASE): never tool paths;
#   2. the compiler's dependency files (*.d): every header read;
#   3. the link lines (CMakeFiles/*/link.txt): -L directories and library files.
# A path under /usr, /lib or /lib64 that is not under the sysroot is a leak, except the
# compiler's own header directories (header-only, tied to the compiler).
set -euo pipefail

sysroot=${1:?usage: check_host_leaks.sh <sysroot> <build-directory> <gcc>}
build=${2:?usage: check_host_leaks.sh <sysroot> <build-directory> <gcc>}
gcc=${3:?usage: check_host_leaks.sh <sysroot> <build-directory> <gcc>}
sysroot=$(cd "$sysroot" && pwd)

# The compiler's own header directories.
compiler_include=$("$gcc" -print-file-name=include)
compiler_fixed=$("$gcc" -print-file-name=include-fixed)
allowed="^(${compiler_include}|${compiler_fixed})(/|$)"

leaks=$(mktemp)
trap 'rm -f "$leaks"' EXIT
host_path='^(-L|-I|-isystem)?/(usr|lib|lib64)(/|$)'

if [ -f "$build/CMakeCache.txt" ]; then
    # NAME[-NOTFOUND]:TYPE=value  (values may be ;-lists)
    { grep -E '^[A-Za-z0-9_]*(_LIBRARY|_LIBRARIES|_INCLUDE_DIR|_INCLUDE_DIRS|_LIBDIR|_LIBRARY_DIRS|_LIBRARY_RELEASE):[A-Z]+=' "$build/CMakeCache.txt" || true; } |
    while IFS= read -r line; do
        name=${line%%:*}
        value=${line#*=}
        IFS=';' read -ra items <<<"$value"
        for item in "${items[@]}"; do
            if [[ "$item" =~ $host_path ]] && [[ "$item" != "$sysroot"/* ]]; then
                echo "CMakeCache.txt: $name = $item" >> "$leaks"
            fi
        done
    done
fi

# Dependency files: Makefile generators write one next to each object (<object>.d, every header
# the compiler read) and one per link (link.d, every file the linker read). The compiler's own
# header directories are allowed. (An empty find result is fine: a configure-only check has none.)
while IFS= read -r -d '' file; do
    tr -s ' \\\n' '\n\n\n' < "$file" | sed 's/:$//' | grep -E '^/(usr|lib|lib64)/' |
        grep -Ev "$allowed" | sed "s|^|$file: |" >> "$leaks" || true
done < <(find "$build" -name '*.d' -not -path '*/CMakeFiles/CMakeScratch/*' -print0 2>/dev/null)

# Link lines: the library directories and the library and start files named. (The compiler's own
# path, /usr/bin/g++-14, is a tool and not looked at.)
while IFS= read -r -d '' file; do
    tr -s ' \n' '\n\n' < "$file" | grep -E '^-[LB]/(usr|lib|lib64)(/|$)|^/(usr|lib|lib64)/.*(\.so[0-9.]*|\.a|\.o)$' |
        sed "s|^|$file: |" >> "$leaks" || true
done < <(find "$build" -path '*/CMakeFiles/*' -name link.txt -print0 2>/dev/null)

if [ -s "$leaks" ]; then
    echo "::error::the build read the runner's /usr or /lib instead of the Ubuntu 24.04 sysroot (host leaks):" >&2
    sort -u "$leaks" | head -n 50 >&2
    echo "$(sort -u "$leaks" | wc -l) distinct leak(s); the first 50 are listed above" >&2
    exit 1
fi
echo "Host-leak guard: clean ($build)"
