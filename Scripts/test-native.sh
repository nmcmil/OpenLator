#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
output_directory=${DEV_ARTIFACT_DIR:-"$project_root/.build/native-tests"}
mkdir -p "$output_directory"
sanitizer_flags=()
if [[ -n "${OE_NATIVE_SANITIZERS:-}" ]]; then
    sanitizer_flags=("-fsanitize=$OE_NATIVE_SANITIZERS" -fno-omit-frame-pointer)
fi
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic -g -O1 \
    "${sanitizer_flags[@]}" -pthread \
    -I "$project_root/Native/LinuxPlatform/include" \
    "$project_root/Native/LinuxPlatform/openemu_frame_mailbox.c" \
    "$project_root/Tests/Native/frame_mailbox_test.c" \
    -o "$output_directory/frame-mailbox-test"
"$output_directory/frame-mailbox-test"
