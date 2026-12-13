#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/gtk-log-guard.sh"
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
read -r -a ui_flags <<< "$(pkg-config --cflags --libs gtk4 libadwaita-1 luma-ui-1 epoxy x11)"
sanitizer_flags=()
if [[ -n ${OE_NATIVE_SANITIZERS:-} ]]; then
    sanitizer_flags=("-fsanitize=$OE_NATIVE_SANITIZERS" -fno-omit-frame-pointer)
fi
"${CC:-cc}" "${sanitizer_flags[@]}" -g -std=c11 -Wall -Wextra -Werror \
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
    "$project_root/Tests/Native/touch_controls_test.c" "${ui_flags[@]}" -lm -o "$DEV_ARTIFACT_DIR/touch-controls-test"
profile=$(mktemp -d "$DEV_ARTIFACT_DIR/touch-controls.XXXXXXXX")
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
gtk_log_guard env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
    XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    LUMA_INPUT_MODE=touch GTK_A11Y=none GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals LIBGL_ALWAYS_SOFTWARE=1 \
    timeout 45s xvfb-run -a dbus-run-session -- "$DEV_ARTIFACT_DIR/touch-controls-test"
