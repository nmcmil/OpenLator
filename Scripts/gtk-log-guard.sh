# SPDX-License-Identifier: BSD-3-Clause
# Sourced by the test scripts. gtk_log_guard runs a command, passing its output
# through (stderr merged into stdout), and fails when the libraries under GTK
# report a bug in what it drew: pixman's "*** BUG ***" for an invalid rectangle.
gtk_log_guard() {
    local log status
    log=$(mktemp)
    { status=0; "$@" 2>&1 || status=$?; echo "$status" > "$log.status"; } | tee "$log"
    status=$(cat "$log.status" 2>/dev/null || echo 1)
    if grep -aq '\*\*\* BUG \*\*\*' "$log"; then
        echo 'A library under GTK reported a bug (*** BUG ***) while this test ran:' >&2
        grep -a -A1 '\*\*\* BUG \*\*\*' "$log" | head -4 >&2
        status=1
    fi
    rm -f "$log" "$log.status"
    return "$status"
}
