#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Uses synthetic pixels and a private, temporary XDG profile.
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/gtk-log-guard.sh"
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
output_directory=${DEV_ARTIFACT_DIR:-"$project_root/.build/native-tests"}
mkdir -p "$output_directory"
# Window shape math first: no toolkit, so a failure names the rule it broke.
"${CC:-cc}" -g -std=c11 -Wall -Wextra -Werror -I "$project_root/Native/LinuxPlatform" \
    "$project_root/Tests/Native/window_shape_test.c" -lm -o "$output_directory/window-shape-test"
"$output_directory/window-shape-test"
# The legacy facade has pre-existing pixbuf deprecations, positional GActionEntry
# initializers and an unused back handler. Keep other diagnostics fatal.
read -r -a ui_flags <<< "$(pkg-config --cflags --libs gtk4 libadwaita-1 luma-ui-1 epoxy)"
"${CC:-cc}" -g -rdynamic -std=c11 -Wall -Wextra -Werror \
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
    "$project_root/Tests/Native/renderer_test.c" \
    "${ui_flags[@]}" -lm -o "$output_directory/renderer-test"
for api in gl gles; do
    profile=$(mktemp -d "$output_directory/renderer-$api.XXXXXXXX")
    mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
    chmod 700 "$profile/runtime"
    if [[ "$api" == gles ]]; then
        debug=gl-gles
    else
        debug=gl-prefer-gl
    fi
    gtk_log_guard env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
        XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
        LIBGL_ALWAYS_SOFTWARE=1 GDK_BACKEND=x11 GSK_RENDERER=cairo \
        GTK_A11Y=none GDK_DEBUG="$debug,no-portals" OE_TEST_GL_API="$api" \
        OE_TEST_SCREENSHOT_DIR="$profile" \
        timeout 40s xvfb-run -a dbus-run-session -- "$output_directory/renderer-test"
done
