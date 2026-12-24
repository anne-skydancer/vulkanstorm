#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# The runtime smoke test of the Linux build (doc/release_channels.md): runs the loader of a real
# Ubuntu 24.04 (the pinned image, with packages.txt's runtime packages from the same snapshot as
# the sysroot, installed by the same container-install.sh) over every ELF file of the built viewer, with the viewer's own library directories
# on the library path, so that the claim "runs on Ubuntu 24.04" is tested and not only derived
# from symbol versions.
# usage: smoke_ldd.sh <viewer-directory>
# Fails on a symbol version the system does not provide ("version `GLIBC_2.43' not found").
# A library that is not found at all is listed but does not fail: the viewer's own runtime
# dependencies (CEF's NSS and ATK libraries, for example) are installed by the user, not by
# packages.txt.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
viewer=$(cd "${1:?usage: smoke_ldd.sh <viewer-directory>}" && pwd)
image=$(awk '$1 == "image" { print $2 }' "$here/packages.txt")
snapshot=$(awk '$1 == "snapshot" { print $2 }' "$here/packages.txt")
packages=$(awk '$1 == "runtime" { print $2 }' "$here/packages.txt" | tr '\n' ' ')

report=$(mktemp)
trap 'rm -f "$report"' EXIT
docker run --rm --network host \
    -e SNAPSHOT="$snapshot" -e PACKAGES="$packages" -e RUNTIME_ONLY=1 \
    -v "$here/container-install.sh:/container-install.sh:ro" \
    -v "$viewer:/viewer:ro" \
    "$image" bash -euo pipefail -c '
        bash /container-install.sh > /dev/null
        # Every directory of the viewer that holds a shared library.
        libpath=$(find /viewer -type f \( -name "*.so" -o -name "*.so.*" \) -printf "%h\n" | sort -u | paste -sd:)
        count=0
        while IFS= read -r -d "" file; do
            head -c4 "$file" | cmp -s - <(printf "\177ELF") || continue
            count=$((count + 1))
            LD_LIBRARY_PATH="$libpath" ldd "$file" 2>&1 | sed "s|^|${file#/viewer/}: |" || true
        done < <(find /viewer -type f \( -perm -u+x -o -name "*.so" -o -name "*.so.*" \) -print0)
        echo "SMOKE: $count ELF files checked"
        # The main executable alone, with relocations: a symbol without a version (most X11
        # libraries) that Ubuntu 24.04 lacks shows only here.
        main=$(find /viewer -type f -name "*vulkanstorm-bin" | head -n 1)
        if [ -n "$main" ]; then
            LD_LIBRARY_PATH="$libpath" ldd -r "$main" 2>&1 | sed "s|^|MAIN: |" || true
        else
            echo "MAIN: no vulkanstorm-bin found"
        fi
    ' > "$report"

grep '^SMOKE: ' "$report"
missing=$(grep -E 'not found' "$report" | grep -v 'version `' | sort -u || true)
versions=$(grep -E 'version `.*not found' "$report" | sort -u || true)
if [ -n "$missing" ]; then
    echo "Libraries not found in Ubuntu 24.04 (not failed: the user installs them):"
    sed 's/^/  /' <<<"$missing" | head -n 40
fi
undefined=$(grep -E '^MAIN: undefined symbol' "$report" | sort -u || true)
if grep -q '^MAIN: no vulkanstorm-bin' "$report"; then
    echo "::error::no main executable found to check in $viewer" >&2
    exit 1
fi
if [ -n "$undefined" ]; then
    echo "::error::the viewer has undefined symbols on Ubuntu 24.04:" >&2
    sed 's/^/  /' <<<"$undefined" | head -n 40 >&2
    exit 1
fi
if [ -n "$versions" ]; then
    echo "::error::the viewer needs symbol versions that Ubuntu 24.04 does not have:" >&2
    sed 's/^/  /' <<<"$versions" >&2
    exit 1
fi
echo "ldd smoke in $image: no missing symbol versions, no undefined symbols in the main executable"
