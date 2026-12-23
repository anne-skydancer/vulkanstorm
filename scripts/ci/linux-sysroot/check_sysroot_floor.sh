#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# Checks that the floor CI enforces (.github/build-platforms.json: max_glibc, max_glibcxx,
# max_cxxabi) is what the sysroot itself provides: the newest symbol versions its libc.so.6 and
# libstdc++.so.6 define. A wrong sysroot (or limits set too high) then fails loudly instead of
# quietly raising the floor.
# usage: check_sysroot_floor.sh <sysroot> <max_glibc> <max_glibcxx> <max_cxxabi>
set -euo pipefail
sysroot=${1:?usage: check_sysroot_floor.sh <sysroot> <max_glibc> <max_glibcxx> <max_cxxabi>}
want_glibc=${2:?}; want_glibcxx=${3:?}; want_cxxabi=${4:?}
lib="$sysroot/usr/lib/x86_64-linux-gnu"
newest() { grep -o "$1_[0-9][0-9.]*" | sed "s/$1_//" | sort -V | tail -n 1; }
have_glibc=$(objdump -T "$lib/libc.so.6" | newest GLIBC)
have_glibcxx=$(objdump -T "$lib/libstdc++.so.6" | newest GLIBCXX)
have_cxxabi=$(objdump -T "$lib/libstdc++.so.6" | newest CXXABI)
echo "Sysroot defines GLIBC_${have_glibc}, GLIBCXX_${have_glibcxx}, CXXABI_${have_cxxabi}; the limits are ${want_glibc}, ${want_glibcxx}, ${want_cxxabi}"
status=0
for pair in "GLIBC:$have_glibc:$want_glibc" "GLIBCXX:$have_glibcxx:$want_glibcxx" "CXXABI:$have_cxxabi:$want_cxxabi"; do
    IFS=: read -r name have want <<<"$pair"
    if [ "$have" != "$want" ]; then
        echo "::error::the sysroot's newest $name is $have but the limit is $want: fix .github/build-platforms.json or packages.txt" >&2
        status=1
    fi
done
exit "$status"
