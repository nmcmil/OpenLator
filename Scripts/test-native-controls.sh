#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# SDL adapter (mapping fallback, virtual-pad hot-plug) and Settings → Controls.
set -euo pipefail
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
if [[ ${OE_VISUAL_DARK:-1} == 1 ]]; then
    export ADW_DEBUG_COLOR_SCHEME=prefer-dark
fi
read -r -a ui_flags <<< "$(pkg-config --cflags --libs gtk4 libadwaita-1 luma-ui-1 epoxy sdl3)"
"${CC:-cc}" -g -std=c11 -Wall -Wextra -Werror \
    -Wno-deprecated-declarations -Wno-missing-field-initializers -Wno-unused-function \
    -pthread -I "$project_root/Native/LinuxPlatform/include" \
    "$project_root/Native/LinuxPlatform/openlator_ui.c" \
    "$project_root/Native/LinuxPlatform/openlator_tv.c" \
    "$project_root/Native/LinuxPlatform/openemu_touch_controls.c" \
    "$project_root/Native/LinuxPlatform/openemu_skin_view.c" \
    "$project_root/Native/LinuxPlatform/openemu_skin_editor.c" \
    "$project_root/Native/LinuxPlatform/openemu_frame_mailbox.c" \
    "$project_root/Native/LinuxPlatform/openemu_artwork.c" \
    "$project_root/Native/LinuxPlatform/openemu_cover_flow.c" \
    "$project_root/Native/LinuxPlatform/openemu_scroll_fade.c" \
    "$project_root/Native/LinuxPlatform/openemu_sdl_gamepads.c" \
    "$project_root/Tests/Native/controls_page_test.c" "${ui_flags[@]}" -lm -o "$DEV_ARTIFACT_DIR/controls-page-test"
profile=$(mktemp -d "$DEV_ARTIFACT_DIR/controls-page.XXXXXXXX")
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
    XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    GSETTINGS_BACKEND=memory GTK_A11Y=none GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals LIBGL_ALWAYS_SOFTWARE=1 \
    OE_GAMECONTROLLERDB="$project_root/Packaging/gamecontrollerdb.txt" \
    OE_CONTROLLER_IMAGE="$project_root/Resources/Controllers/controller_snes_eu.png" \
    timeout 90s xvfb-run -a -s "-screen 0 1600x1000x24" dbus-run-session -- "$DEV_ARTIFACT_DIR/controls-page-test"
