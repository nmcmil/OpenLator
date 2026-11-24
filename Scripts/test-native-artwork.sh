#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/gtk-log-guard.sh"
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
output_directory=${DEV_ARTIFACT_DIR:-"$project_root/.build/native-tests"}
mkdir -p "$output_directory"
read -r -a ui_flags <<< "$(pkg-config --cflags --libs gtk4)"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    "$project_root/Native/LinuxPlatform/openemu_artwork.c" \
    "$project_root/Tests/Native/artwork_test.c" "${ui_flags[@]}" -o "$output_directory/artwork-test"
profile=$(mktemp -d "$output_directory/artwork.XXXXXXXX")
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
gtk_log_guard env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
    XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    LIBGL_ALWAYS_SOFTWARE=1 GTK_A11Y=none GDK_BACKEND=x11 GSK_RENDERER=cairo GDK_DEBUG=no-portals \
    timeout 30s xvfb-run -a dbus-run-session -- "$output_directory/artwork-test"
