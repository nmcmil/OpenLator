#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# The full production controller with synthetic frames and a private profile.
set -euo pipefail
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
source "$(dirname -- "${BASH_SOURCE[0]}")/gtk-log-guard.sh"
profile=$(mktemp -d "$DEV_ARTIFACT_DIR/rust-application.XXXXXXXX")
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
# A test-only dynamic plugin built from our own diagnostic core. The fixture
# ignores file contents; the input below is text, never a game/firmware image.
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
bundle="$profile/data/openlator/Cores/TestPatternFixture"
mkdir -p "$bundle"
"${CC:-cc}" -shared -fPIC -std=c11 -Wall -Wextra -Werror \
    -Doe_test_pattern_core_get_api=oe_linux_core_get_api \
    -I "$project_root/Native/CoreAPI/include" -I "$project_root/Native/TestPatternCore/include" \
    "$project_root/Native/TestPatternCore/openemu_test_pattern_core.c" -lm -o "$bundle/fixture.so"
cat > "$bundle/core.json" <<'JSON'
{"id":"org.openemu.test-pattern","displayName":"Synthetic Test Pattern","version":"1.0.0","abiVersion":1,"library":"fixture.so","supportedSystemIDs":["openemu.system.nes"],"license":"BSD-3-Clause"}
JSON
gtk_log_guard env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
    XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    G_DEBUG=fatal-criticals GTK_A11Y=none LIBGL_ALWAYS_SOFTWARE=1 \
    GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals \
    timeout 60s xvfb-run -a dbus-run-session -- \
    cargo test --offline --locked --features native-ui --lib \
        application::tests::controller_runs_real_ui_core_workers_and_durable_quit \
        -- --ignored --exact --nocapture --test-threads=1
# Controllers: SDL virtual pads through the production controller.
pads=$(mktemp -d "$DEV_ARTIFACT_DIR/rust-pads.XXXXXXXX")
mkdir -p "$pads/data" "$pads/config" "$pads/cache" "$pads/runtime"
chmod 700 "$pads/runtime"
env XDG_DATA_HOME="$pads/data" XDG_CONFIG_HOME="$pads/config" \
    XDG_CACHE_HOME="$pads/cache" XDG_RUNTIME_DIR="$pads/runtime" \
    G_DEBUG=fatal-criticals GTK_A11Y=none LIBGL_ALWAYS_SOFTWARE=1 \
    GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals \
    timeout 60s xvfb-run -a dbus-run-session -- \
    cargo test --offline --locked --features native-ui --lib \
        application::tests::controllers_hot_plug_mid_game_with_virtual_pads \
        -- --ignored --exact --nocapture --test-threads=1
# A game file and its save without a record: back in the window, and playable.
repair=$(mktemp -d "$DEV_ARTIFACT_DIR/rust-repair.XXXXXXXX")
mkdir -p "$repair/data/openlator" "$repair/config" "$repair/cache" "$repair/runtime"
chmod 700 "$repair/runtime"
cp -r "$profile/data/openlator/Cores" "$repair/data/openlator/"
env XDG_DATA_HOME="$repair/data" XDG_CONFIG_HOME="$repair/config" \
    XDG_CACHE_HOME="$repair/cache" XDG_RUNTIME_DIR="$repair/runtime" \
    G_DEBUG=fatal-criticals GTK_A11Y=none LIBGL_ALWAYS_SOFTWARE=1 \
    GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals \
    timeout 60s xvfb-run -a ${XVFB_ARGS:+-s "$XVFB_ARGS"} dbus-run-session -- \
    cargo test --offline --locked --features native-ui --lib \
        application::tests::a_lost_game_is_back_in_the_window_with_its_save \
        -- --ignored --exact --nocapture --test-threads=1
