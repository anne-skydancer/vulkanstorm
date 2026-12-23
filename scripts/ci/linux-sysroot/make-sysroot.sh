#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# Builds the Ubuntu 24.04 sysroot of the Linux build (doc/release_channels.md): the headers
# and libraries of packages.txt's packages, taken out of the pinned ubuntu:24.04 image.
# usage: make-sysroot.sh <output-directory>
# Writes <output-directory>/sysroot.tar.zst and sysroot.tar.zst.sha256 (the cache entry), and
# SYSROOT-MANIFEST.txt (every installed package and version). Needs docker, python3, zstd.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
out=${1:?usage: make-sysroot.sh <output-directory>}
mkdir -p "$out"
out=$(cd "$out" && pwd)

image=$(awk '$1 == "image" { print $2 }' "$here/packages.txt")
snapshot=$(awk '$1 == "snapshot" { print $2 }' "$here/packages.txt")
packages=$(awk '$1 == "package" { print $2 }' "$here/packages.txt" | tr '\n' ' ')
test -n "$image" && test -n "$snapshot" && test -n "$packages"

work=$(mktemp -d "$out/work.XXXXXX")
trap 'rm -rf "$work"' EXIT

# Host networking: the default bridge once resolved no names in the runner's containers.
# The archive streamed on stdout is the sysroot's content (everything the viewer's compile and
# link read); the other output goes to stderr.
docker run --rm --network host \
    -e SNAPSHOT="$snapshot" -e PACKAGES="$packages" \
    -v "$here/container-install.sh:/container-install.sh:ro" \
    "$image" bash -euo pipefail -c '
        bash /container-install.sh
        cd /
        tar -cf - SYSROOT-MANIFEST.txt lib lib64 usr/include usr/lib usr/lib64 usr/share/pkgconfig
    ' > "$work/sysroot.tar"

mkdir "$work/root"
tar -xf "$work/sysroot.tar" -C "$work/root" --no-same-owner
rm "$work/sysroot.tar"

# An absolute symlink (usr/lib/gcc/x86_64-linux-gnu/14/libgcc_s.so -> /lib/x86_64-linux-gnu/libgcc_s.so.1)
# would resolve on the HOST, not in the sysroot: make every one relative.
python3 - "$work/root" <<'PY'
import os
import sys

root = sys.argv[1]
fixed = 0
for directory, names, files in os.walk(root):
    for name in names + files:
        path = os.path.join(directory, name)
        if not os.path.islink(path):
            continue
        target = os.readlink(path)
        if not os.path.isabs(target):
            continue
        os.unlink(path)
        os.symlink(os.path.relpath(os.path.join(root, target.lstrip("/")), directory), path)
        fixed += 1
print(f"{fixed} absolute symlinks made relative", file=sys.stderr)
PY

cp "$work/root/SYSROOT-MANIFEST.txt" "$out/SYSROOT-MANIFEST.txt"
tar --sort=name --owner=0 --group=0 --numeric-owner -C "$work/root" -c . | zstd -T0 -10 -q -o "$out/sysroot.tar.zst" -f
(cd "$out" && sha256sum sysroot.tar.zst > sysroot.tar.zst.sha256)
echo "Sysroot: $(du -h "$out/sysroot.tar.zst" | cut -f1) compressed, $(du -sh "$work/root" | cut -f1) unpacked, $(wc -l < "$out/SYSROOT-MANIFEST.txt") packages"
