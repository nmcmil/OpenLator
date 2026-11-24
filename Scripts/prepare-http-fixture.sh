#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Run inside the admitted server job before entering the native builder. Uses
# the existing server OpenSSL executable, no installs or signing-store access.
set -euo pipefail
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
umask 077
material="$DEV_ARTIFACT_DIR/tls-material"
mkdir -p "$material"
chmod 700 "$material"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1 \
    -subj '/CN=localhost' -addext 'subjectAltName=IP:127.0.0.1,DNS:localhost' \
    -keyout "$material/key.pem" -out "$material/ca.pem" > "$material/certificate.log" 2>&1
