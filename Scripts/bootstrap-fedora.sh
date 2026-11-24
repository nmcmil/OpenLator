#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Build dependencies on Fedora.
set -euo pipefail

sudo dnf install -y \
  rust cargo clippy rustfmt clang pkgconf-pkg-config cmake \
  gtk4-devel libadwaita-devel libepoxy-devel \
  sqlite-devel pipewire-devel SDL3-devel libarchive-devel libcurl-devel

if ! pkg-config --exists luma-ui-1; then
  echo "LumaUI (luma-ui-1) is required. Install the Luma platform development package before building OpenLator." >&2
  exit 1
fi

echo "Dependencies installed. Build with: cargo build --release --features native-ui"
