#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
output_directory=${DEV_ARTIFACT_DIR:-${TMPDIR:-/tmp}/openlator-tests}
mkdir -p "$output_directory"
read -r -a flags <<< "$(pkg-config --cflags --libs gtk4 libadwaita-1 luma-ui-1)"
cc -std=c11 -Wall -Wextra -Werror "$project_root/Tests/Native/preferences_contract.c" "${flags[@]}" -o "$output_directory/preferences-contract"
profile=$(mktemp -d "$output_directory/preferences-contract.XXXXXXXX")
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    GTK_A11Y=none LIBGL_ALWAYS_SOFTWARE=1 GSK_RENDERER=cairo GDK_BACKEND=x11 \
    timeout 15s xvfb-run -a dbus-run-session -- "$output_directory/preferences-contract"
