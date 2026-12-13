#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Phone skins end to end. First the skins crate: the layered format (merge
# patches, extends, fallback), CSS tokens, the editor model, the renderer and
# its cache, and every skin rendered at phone sizes with its render time. Then
# the production controller in the phone presentation at scale 2 and 3 with
# the synthetic fixture core: the cover morphs into the skin and back, every
# skin in both orientations is rendered and saved, a D-pad diagonal plus A held
# together reach the core, the skin rotates, and the editor drags, undoes,
# redoes and resets. Screenshots and render times go to $DEV_ARTIFACT_DIR.
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/gtk-log-guard.sh"
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
cd "$project_root"
# OE_PHONE_SCALES narrows the app runs; OE_PHONE_APP_ONLY=1 skips the crate (both for local iteration).
if [[ ${OE_PHONE_APP_ONLY:-0} != 1 ]]; then
    cargo test --offline --locked -p openlator-skins
    OPENLATOR_SKIN_RENDERS="$DEV_ARTIFACT_DIR/skin-renders" \
        cargo test --offline --locked --release -p openlator-skins render_every_skin_at_phone_sizes -- --ignored --nocapture
fi
for scale in ${OE_PHONE_SCALES:-2 3}; do
    profile=$(mktemp -d "$DEV_ARTIFACT_DIR/phone-skins-$scale.XXXXXXXX")
    mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
    chmod 700 "$profile/runtime"
    # The test-only diagnostic core, playing the NES fixture (text, not a game).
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
        LUMA_PRESENTATION_MODE=fullscreen-mobile LUMA_INPUT_MODE=touch GDK_SCALE="$scale" \
        G_DEBUG=fatal-criticals GTK_A11Y=none LIBGL_ALWAYS_SOFTWARE=1 \
        GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals \
        timeout 600s xvfb-run -a -s '-screen 0 2600x2600x24' dbus-run-session -- \
        cargo test --offline --locked --features native-ui --lib \
            application::tests::phone_skins_morph_render_touch_rotate_and_edit \
            -- --ignored --exact --nocapture --test-threads=1
    # The Continue sheet (scale 3 only, a fresh profile with the same core): dismiss
    # starts nothing; Start Over and Continue each do what they say.
    [[ $scale == 3 ]] || continue
    sheet=$(mktemp -d "$DEV_ARTIFACT_DIR/continue-sheet.XXXXXXXX")
    mkdir -p "$sheet/data/openlator" "$sheet/config" "$sheet/cache" "$sheet/runtime"
    chmod 700 "$sheet/runtime"
    cp -r "$profile/data/openlator/Cores" "$sheet/data/openlator/"
    gtk_log_guard env XDG_DATA_HOME="$sheet/data" XDG_CONFIG_HOME="$sheet/config" \
        XDG_CACHE_HOME="$sheet/cache" XDG_RUNTIME_DIR="$sheet/runtime" \
        LUMA_PRESENTATION_MODE=fullscreen-mobile LUMA_INPUT_MODE=touch GDK_SCALE="$scale" \
        G_DEBUG=fatal-criticals GTK_A11Y=none LIBGL_ALWAYS_SOFTWARE=1 \
        GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals \
        timeout 300s xvfb-run -a -s '-screen 0 2600x2600x24' dbus-run-session -- \
        cargo test --offline --locked --features native-ui --lib \
            application::tests::continue_sheet_dismiss_start_over_and_continue \
            -- --ignored --exact --nocapture --test-threads=1
done
ls "$DEV_ARTIFACT_DIR/skins"
