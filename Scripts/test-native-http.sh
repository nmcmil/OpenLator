#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Local synthetic HTTPS only; no external requests and no signing stores.
set -euo pipefail
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$project_root"
material="$DEV_ARTIFACT_DIR/tls-material"
if [[ ! -s "$material/ca.pem" || ! -s "$material/key.pem" ]]; then
    echo 'Run Scripts/prepare-http-fixture.sh in the same admitted server job before the builder.' >&2
    exit 1
fi
read -r -a transport_flags <<< "$(pkg-config --cflags libcurl)"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic -pthread \
    -I Native/LinuxPlatform/include "${transport_flags[@]}" \
    -c Native/Transport/openemu_http.c -o "$DEV_ARTIFACT_DIR/http-transport.o"
profile=$(mktemp -d "$DEV_ARTIFACT_DIR/tls-fixture.XXXXXXXX")
chmod 700 "$profile"
umask 077
python3 Tests/Native/http_fixture.py "$material/ca.pem" "$material/key.pem" "$profile/port" > "$profile/server.log" 2>&1 &
fixture_pid=$!
trap 'kill "$fixture_pid" 2>/dev/null || true; wait "$fixture_pid" 2>/dev/null || true' EXIT
for attempt in {1..100}; do
    if [[ -s "$profile/port" ]]; then break; fi
    if ! kill -0 "$fixture_pid" 2>/dev/null; then cat "$profile/server.log"; exit 1; fi
    sleep .02
done
test -s "$profile/port"
export OE_HTTP_FIXTURE_URL="https://127.0.0.1:$(cat "$profile/port")"
export OE_HTTP_FIXTURE_CA="$material/ca.pem"
timeout 60s cargo test --offline --locked --features native-ui http::tests::https_fixture -- --ignored --exact
# Box art: the thumbnail server empty or down, its GitHub mirror, retries.
timeout 120s cargo test --offline --locked --features native-ui \
    metadata::artwork::tests::thumbnail_mirror_fixture -- --ignored --exact
