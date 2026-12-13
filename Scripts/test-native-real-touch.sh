#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Real touch input, end to end. A headless Mutter with a virtual touchscreen
# (its RemoteDesktop API) sends genuine wl_touch sequences to the app in the
# phone presentation; Scripts/touch-inject.py taps whatever the app asks for.
# In the library: the bar keeps off both edges with nothing cut short and one
# view control; the Library picker opens with a tap and switches to Save states;
# the View button grows the bar and switches to List and back; one tap on a
# cover opens the game. Playing the fixture core: tap A, hold the D-pad and A,
# slide across the D-pad, rapid taps, taps shorter than a frame, two thumbs;
# every press and release must reach the core in order, nothing extra or stuck,
# and press-to-core latency (sent to the compositor -> the core's set_input)
# stays under 16 ms for 95% of edges with at most one at 32 ms or more. Then the
# in-game bar: tucked while playing, back with Menu, held while its Volume panel
# is open and while it is being tapped, tucked again after; Save > New snapshot
# writes a state and shows "Saved" with its picture; a close from the shell
# quick-saves and quits within a second. Pictures of each go next to report.txt.
#
#   test-native-real-touch.sh               start a compositor here, then test
#   test-native-real-touch.sh compositor D  only run the compositor in D (for a
#                                           test in a container without Mutter;
#                                           it stops when D/stop appears)
# OE_TOUCH_RUNTIME=D uses a compositor started that way. OE_TOUCH_SCALE (3)
# and OE_TOUCH_MONITOR (1290x2796: 430x932 pt at scale 3, the smallest Mutter
# allows at that scale; 390x844 and 360x780 run at scale 1) size the screen. Mutter's stream coordinates are device pixels
# (OE_TOUCH_STREAM_FACTOR, the scale by default). OE_TOUCH_CPUS (say 0,1) pins the app (its
# core included) to those CPUs, as on a small phone; the compositor stays free
# (a phone's composites on its GPU, this one in software).
set -euo pipefail
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
: "${DEV_ARTIFACT_DIR:=${TMPDIR:-/tmp}/openlator-tests}"; mkdir -p "$DEV_ARTIFACT_DIR"
scale=${OE_TOUCH_SCALE:-3}
# OE_TOUCH_DEBUG_BUILD=1 measures the debug build (quicker to build, slower to run).
profile_flag=(--release)
[[ ${OE_TOUCH_DEBUG_BUILD:-0} == 1 ]] && profile_flag=()
pin=()
[[ -n ${OE_TOUCH_CPUS:-} ]] && pin=(taskset -c "$OE_TOUCH_CPUS")

compositor() {
    local run=$1
    mkdir -p "$run"; chmod 700 "$run"
    rm -f "$run/ready" "$run/stop"
    export XDG_RUNTIME_DIR=$run DBUS_SESSION_BUS_ADDRESS="unix:path=$run/bus"
    dbus-daemon --session --address="$DBUS_SESSION_BUS_ADDRESS" --nofork --nopidfile >"$run/dbus.log" 2>&1 &
    local bus=$!
    for _ in $(seq 50); do [[ -S $run/bus ]] && break; sleep 0.1; done
    pipewire >"$run/pipewire.log" 2>&1 &
    local pw=$!
    mutter --wayland --headless --no-x11 --wayland-display=oe-touch \
        --virtual-monitor "${OE_TOUCH_MONITOR:-1290x2796}" >"$run/mutter.log" 2>&1 &
    local mutter=$!
    for _ in $(seq 100); do [[ -S $run/oe-touch ]] && break; sleep 0.1; done
    [[ -S $run/oe-touch ]] || { cat "$run/mutter.log" >&2; kill $mutter $pw $bus 2>/dev/null; return 1; }
    touch "$run/ready"
    COMPOSITOR_PIDS="$mutter $pw $bus"
}

if [[ ${1:-} == compositor ]]; then
    compositor "$2"
    trap 'kill $COMPOSITOR_PIDS 2>/dev/null' EXIT
    for _ in $(seq 1800); do [[ -e $2/stop ]] && break; sleep 1; done
    exit 0
fi

work=$(mktemp -d "$DEV_ARTIFACT_DIR/real-touch.XXXXXXXX")
if [[ -n ${OE_TOUCH_RUNTIME:-} ]]; then
    run=$OE_TOUCH_RUNTIME
    for _ in $(seq 100); do [[ -e $run/ready ]] && break; sleep 0.1; done
else
    # A short path of its own: a socket path is limited, and a D-Bus address
    # cannot hold every character an artifact directory might.
    run=$(mktemp -d "${TMPDIR:-/tmp}/oe-touch.XXXXXXXX")
    compositor "$run"
    trap 'kill $COMPOSITOR_PIDS 2>/dev/null; rm -rf "$run"' EXIT
fi
bus="unix:path=$run/bus"
python3 "$project_root/Scripts/touch-inject.py" scale "$bus" "$scale"

profile=$work/profile
mkdir -p "$profile/data" "$profile/config" "$profile/cache" "$profile/runtime"
chmod 700 "$profile/runtime"
bundle="$profile/data/openlator/Cores/TestPatternFixture"
mkdir -p "$bundle"
"${CC:-cc}" -shared -fPIC -std=c11 -Wall -Wextra -Werror \
    -Doe_test_pattern_core_get_api=oe_linux_core_get_api \
    -I "$project_root/Native/CoreAPI/include" -I "$project_root/Native/TestPatternCore/include" \
    "$project_root/Native/TestPatternCore/openemu_test_pattern_core.c" -lm -o "$bundle/fixture.so"
cat > "$bundle/core.json" <<'JSON'
{"id":"org.openemu.test-pattern","displayName":"Synthetic Test Pattern","version":"1.0.0","abiVersion":1,"library":"fixture.so","supportedSystemIDs":["openemu.system.nes"],"license":"BSD-3-Clause"}
JSON

cd "$project_root"
# Build first, so the timed part is only the run.
cargo test --offline --locked "${profile_flag[@]}" --features native-ui --lib --no-run
OE_TOUCH_STREAM_FACTOR=${OE_TOUCH_STREAM_FACTOR:-$scale} \
    python3 "$project_root/Scripts/touch-inject.py" run "$bus" "$work" >"$work/inject.log" 2>&1 &
injector=$!
status=0
env XDG_DATA_HOME="$profile/data" XDG_CONFIG_HOME="$profile/config" \
    XDG_CACHE_HOME="$profile/cache" XDG_RUNTIME_DIR="$profile/runtime" \
    WAYLAND_DISPLAY="$run/oe-touch" GDK_BACKEND=wayland GDK_DEBUG=no-portals GTK_A11Y=none \
    LUMA_PRESENTATION_MODE=fullscreen-mobile LUMA_INPUT_MODE=touch \
    OE_TOUCH_DIR="$work" OPENLATOR_DEBUG_TOUCH=${OPENLATOR_DEBUG_TOUCH:-1} \
    "${pin[@]}" timeout 300s dbus-run-session -- \
    cargo test --offline --locked "${profile_flag[@]}" --features native-ui --lib \
        application::tests::phone_real_touch_latency_and_drops \
        -- --ignored --exact --nocapture --test-threads=1 2>"$work/app.log" || status=$?
kill $injector 2>/dev/null; wait $injector || true
cat "$work/inject.log"
grep -E "openlator touch: ancestor" "$work/app.log" | sort -u || true
cat "$work/report.txt" 2>/dev/null || tail -40 "$work/app.log"
[[ $status == 0 ]] || { grep -E "real touch failures|expected|unexpected|still held|timed out|panic" -A2 "$work/app.log" | head -60; }
echo "real touch: $work (scale $scale${OE_TOUCH_CPUS:+, cpus $OE_TOUCH_CPUS})"
exit $status
