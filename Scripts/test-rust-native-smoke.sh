#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Synthetic frames only.
set -euo pipefail
cargo build --offline --locked --features native-ui --example native-smoke
output_directory=${DEV_ARTIFACT_DIR:-${TMPDIR:-/tmp}/openlator-tests}
mkdir -p "$output_directory"
profile=$(mktemp -d "$output_directory/rust-native.XXXXXXXX")
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
    XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    G_DEBUG=fatal-criticals GTK_A11Y=none LIBGL_ALWAYS_SOFTWARE=1 \
    GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals \
    timeout 30s xvfb-run -a dbus-run-session -- "$CARGO_TARGET_DIR/debug/examples/native-smoke"
