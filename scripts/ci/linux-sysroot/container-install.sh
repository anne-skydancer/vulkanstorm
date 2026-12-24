#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
# Runs INSIDE the pinned ubuntu:24.04 container (make-sysroot.sh and smoke_ldd.sh start it):
# installs packages.txt's packages from its archive snapshot, so that the sysroot and the
# runtime smoke test see exactly the same Ubuntu 24.04 packages.
# Reads SNAPSHOT and PACKAGES (space separated) from the environment; RUNTIME_ONLY (any value)
# installs them without Recommends (the smoke test's runtime set). All output goes to stderr,
# because make-sysroot.sh streams a tar archive on stdout.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
: "${SNAPSHOT:?}" "${PACKAGES:?}"
exec 1>&2

# The snapshot service is HTTPS, and the bare image has no CA certificates: take that one
# package from the live archive (it is not part of the sysroot).
apt-get -o Acquire::Retries=5 update
apt-get -o Acquire::Retries=5 install -y --no-install-recommends ca-certificates

rm -f /etc/apt/sources.list /etc/apt/sources.list.d/*
cat > /etc/apt/sources.list.d/snapshot.sources <<SOURCES
Types: deb
URIs: https://snapshot.ubuntu.com/ubuntu/${SNAPSHOT}
Suites: noble noble-updates noble-security
Components: main universe
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
SOURCES
apt-get -o Acquire::Retries=5 update
# shellcheck disable=SC2086
if [ -n "${RUNTIME_ONLY:-}" ]; then
    # The smoke test: only the runtime libraries, no Recommends and no -dev packages.
    apt-get -o Acquire::Retries=5 install -y --no-install-recommends $PACKAGES
else
    # Recommends are installed, as the runner's own install did: optional features are found
    # exactly as before (for example Wayland support, which arrives as a Recommends).
    apt-get -o Acquire::Retries=5 install -y $PACKAGES
fi
dpkg-query -W -f='${Package} ${Version}\n' | sort > /SYSROOT-MANIFEST.txt
echo "Installed $(wc -l < /SYSROOT-MANIFEST.txt) packages from snapshot ${SNAPSHOT}"
