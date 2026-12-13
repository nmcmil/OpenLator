#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/gtk-log-guard.sh"
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
# Every glyph the app names resolves in its own icons or in each kit at hand: the
# oldest supported one (luma.130, the builder's /opt/luma-platform-api9) and the
# build's own. OE_ICON_KITS names other kit icon directories.
kits=()
for kit in ${OE_ICON_KITS:-/opt/luma-platform-api9/usr/share/icons/hicolor/scalable/actions \
        /usr/lib/python3.14/site-packages/luma_appkit/icons}; do
    [[ -d $kit ]] && kits+=("$kit")
done
if (( ${#kits[@]} )); then python3 "$project_root/Scripts/check-icons.py" "${kits[@]}"; fi
if [[ ${OE_VISUAL_DARK:-0} == 1 ]]; then
    export ADW_DEBUG_COLOR_SCHEME=prefer-dark
fi
sanitize_flags=()
if [[ ${OE_NATIVE_SANITIZE:-0} == 1 ]]; then
    sanitize_flags=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
read -r -a ui_flags <<< "$(pkg-config --cflags --libs gtk4 libadwaita-1 luma-ui-1 epoxy)"
"${CC:-cc}" "${sanitize_flags[@]}" -g -std=c11 -Wall -Wextra -Werror \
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
    "$project_root/Tests/Native/library_polish_test.c" "${ui_flags[@]}" -lm -o "$DEV_ARTIFACT_DIR/library-polish-test"
profile=$(mktemp -d "$DEV_ARTIFACT_DIR/library-polish.XXXXXXXX")
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
# The app icon, found the way an installed copy finds it.
for size in 16 32 48 64 128 256 512; do
    install -D -m 0644 "$project_root/Packaging/icons/openlator-$size.png" \
        "$profile/data/icons/hicolor/${size}x$size/apps/io.github.nmcmil.OpenLator.png"
done
gtk_log_guard env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
    XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    GSETTINGS_BACKEND=memory GTK_A11Y=none GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals LIBGL_ALWAYS_SOFTWARE=1 \
    timeout 90s xvfb-run -a -s "-screen 0 1600x1000x24" dbus-run-session -- "$DEV_ARTIFACT_DIR/library-polish-test"
