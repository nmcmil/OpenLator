#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause

set -euo pipefail

if [ "$#" -ne 2 ]; then
    printf 'usage: %s OPENLATOR_BINARY OUTPUT_DIRECTORY\n' "$0" >&2
    exit 2
fi

binary=$1
output_directory=$2
application_id=io.github.nmcmil.OpenLator

if [ ! -x "$binary" ]; then
    printf 'error: OpenLator binary is not executable: %s\n' "$binary" >&2
    exit 1
fi
if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
    printf 'error: run this smoke test inside dbus-run-session\n' >&2
    exit 1
fi
for command in Xvfb gdbus identify import openbox ps xdpyinfo xdotool xprop; do
    if ! command -v "$command" >/dev/null 2>&1; then
        printf 'error: required command is missing: %s\n' "$command" >&2
        exit 1
    fi
done

if [ -e "$output_directory" ] && [ ! -d "$output_directory" ]; then
    printf 'error: output path exists and is not a directory: %s\n' "$output_directory" >&2
    exit 1
fi
if [ -d "$output_directory" ] && \
    [ -n "$(find "$output_directory" -mindepth 1 -maxdepth 1 -print -quit)" ]; then
    printf 'error: output directory must be empty: %s\n' "$output_directory" >&2
    exit 1
fi

install -d -m 0750 "$output_directory"
install -d -m 0700 \
    "$output_directory/home" \
    "$output_directory/xdg/cache" \
    "$output_directory/xdg/config" \
    "$output_directory/xdg/data" \
    "$output_directory/xdg/runtime"

export HOME="$output_directory/home"
export XDG_CACHE_HOME="$output_directory/xdg/cache"
export XDG_CONFIG_HOME="$output_directory/xdg/config"
export XDG_DATA_HOME="$output_directory/xdg/data"
export XDG_RUNTIME_DIR="$output_directory/xdg/runtime"
export LIBGL_ALWAYS_SOFTWARE=1
export GDK_BACKEND=x11
# The lifecycle smoke validates GTK layout/painting under a virtual X server;
# it does not claim GPU or GtkGLArea gameplay coverage. GTK documents Cairo as
# its fallback/comparison renderer, which keeps that boundary explicit and
# produces capturable pixels on Xvfb. Override only for an additional renderer
# experiment, not to reinterpret this smoke as hardware-rendering evidence.
export GSK_RENDERER="${OE_HEADLESS_GSK_RENDERER:-cairo}"

xvfb_pid=
window_manager_pid=
application_pid=
secondary_pid=
cleanup_done=0

process_is_running() {
    local process_id=$1
    local process_state
    if [ -z "$process_id" ] || ! kill -0 "$process_id" 2>/dev/null; then
        return 1
    fi
    process_state=
    if ! read -r process_state < <(ps -o stat= -p "$process_id" 2>/dev/null); then
        # A transient inspection failure is not proof that a live child exited.
        kill -0 "$process_id" 2>/dev/null
        return
    fi
    case "$process_state" in
        ''|Z*) return 1 ;;
        *) return 0 ;;
    esac
}

stop_process() {
    local process_id=$1
    local attempt
    if [ -z "$process_id" ]; then
        return
    fi
    if process_is_running "$process_id"; then
        kill "$process_id" 2>/dev/null || true
        for ((attempt = 0; attempt < 40; attempt++)); do
            if ! process_is_running "$process_id"; then
                break
            fi
            sleep 0.125
        done
        if process_is_running "$process_id"; then
            kill -KILL "$process_id" 2>/dev/null || true
        fi
    fi
    wait "$process_id" 2>/dev/null || true
}

cleanup() {
    if [ "$cleanup_done" -eq 1 ]; then
        return
    fi
    cleanup_done=1
    stop_process "$secondary_pid"
    stop_process "$application_pid"
    stop_process "$window_manager_pid"
    stop_process "$xvfb_pid"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

display_file="$output_directory/display-number.txt"
Xvfb -displayfd 3 -screen 0 1280x800x24 -nolisten tcp -noreset \
    3>"$display_file" \
    >"$output_directory/xvfb.log" 2>&1 &
xvfb_pid=$!

display_ready=0
for ((attempt = 0; attempt < 80; attempt++)); do
    if ! process_is_running "$xvfb_pid"; then
        printf 'error: the launched Xvfb process exited during startup\n' >&2
        wait "$xvfb_pid" || true
        xvfb_pid=
        exit 1
    fi
    if [ -s "$display_file" ]; then
        break
    fi
    sleep 0.125
done
if [ ! -s "$display_file" ]; then
    printf 'error: Xvfb did not allocate a display\n' >&2
    exit 1
fi
read -r display_number <"$display_file"
case "$display_number" in
    ''|*[!0-9]*)
        printf 'error: Xvfb returned an invalid display number: %s\n' "$display_number" >&2
        exit 1
        ;;
esac
export DISPLAY=":$display_number"
for ((attempt = 0; attempt < 80; attempt++)); do
    if ! process_is_running "$xvfb_pid"; then
        printf 'error: the launched Xvfb process exited before becoming ready\n' >&2
        wait "$xvfb_pid" || true
        xvfb_pid=
        exit 1
    fi
    if xdpyinfo -display "$DISPLAY" >/dev/null 2>&1; then
        display_ready=1
        break
    fi
    sleep 0.125
done
if [ "$display_ready" -ne 1 ]; then
    printf 'error: Xvfb did not become ready\n' >&2
    exit 1
fi

openbox >"$output_directory/openbox.log" 2>&1 &
window_manager_pid=$!

window_manager_ready=0
for ((attempt = 0; attempt < 80; attempt++)); do
    if ! process_is_running "$window_manager_pid"; then
        printf 'error: Openbox exited during startup\n' >&2
        wait "$window_manager_pid" || true
        window_manager_pid=
        exit 1
    fi
    if xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | \
        grep -Eq 'window id # 0x[1-9a-fA-F][0-9a-fA-F]*'; then
        window_manager_ready=1
        break
    fi
    sleep 0.125
done
if [ "$window_manager_ready" -ne 1 ]; then
    printf 'error: Openbox did not publish its EWMH support window\n' >&2
    exit 1
fi

"$binary" >"$output_directory/primary.log" 2>&1 &
application_pid=$!

name_owned=0
window_id=
for ((attempt = 0; attempt < 80; attempt++)); do
    if ! process_is_running "$application_pid"; then
        printf 'error: primary OpenLator process exited during startup\n' >&2
        wait "$application_pid" || true
        application_pid=
        exit 1
    fi
    if gdbus call --session \
        --dest org.freedesktop.DBus \
        --object-path /org/freedesktop/DBus \
        --method org.freedesktop.DBus.NameHasOwner \
        "$application_id" 2>/dev/null | grep -q true; then
        name_owned=1
    fi
    window_id=$(xdotool search --onlyvisible --name '^OpenLator$' 2>/dev/null | head -n 1 || true)
    if [ "$name_owned" -eq 1 ] && [ -n "$window_id" ]; then
        break
    fi
    sleep 0.125
done
if [ "$name_owned" -ne 1 ] || [ -z "$window_id" ]; then
    printf 'error: OpenLator did not own its D-Bus name and map its window\n' >&2
    exit 1
fi

xdotool getwindowgeometry --shell "$window_id" >"$output_directory/window-geometry.txt"
sleep 0.5

validate_screenshot() {
    screenshot=$1
    image_info=$(identify -format '%w %h %k' "$screenshot")
    read -r image_width image_height image_colors <<<"$image_info"
    for image_value in "$image_width" "$image_height" "$image_colors"; do
        case "$image_value" in
            ''|*[!0-9]*)
                printf 'error: screenshot metadata is invalid: %s\n' "$image_info" >&2
                return 1
                ;;
        esac
    done
    if [ "$image_width" -lt 800 ] || [ "$image_height" -lt 600 ] || \
        [ "$image_colors" -le 8 ]; then
        printf 'error: screenshot lacks expected dimensions or painted content: %s\n' \
            "$image_info" >&2
        return 1
    fi
}

initial_screenshot="$output_directory/openemu-headless.png"
import -display "$DISPLAY" -window "$window_id" "$initial_screenshot"
validate_screenshot "$initial_screenshot"

xdotool windowminimize "$window_id"
window_minimized=0
for ((attempt = 0; attempt < 40; attempt++)); do
    if ! xdotool search --onlyvisible --name '^OpenLator$' 2>/dev/null | \
        grep -Fxq "$window_id"; then
        window_minimized=1
        break
    fi
    sleep 0.125
done
if [ "$window_minimized" -ne 1 ]; then
    printf 'error: could not minimize the primary OpenLator window\n' >&2
    exit 1
fi

"$binary" >"$output_directory/secondary.log" 2>&1 &
secondary_pid=$!
secondary_finished=0
for ((attempt = 0; attempt < 80; attempt++)); do
    if ! process_is_running "$secondary_pid"; then
        secondary_finished=1
        break
    fi
    sleep 0.125
done
if [ "$secondary_finished" -ne 1 ]; then
    printf 'error: second OpenLator instance did not finish forwarding\n' >&2
    exit 1
fi
set +e
wait "$secondary_pid"
secondary_status=$?
set -e
secondary_pid=
if [ "$secondary_status" -ne 0 ]; then
    printf 'error: second OpenLator instance exited with status %s\n' "$secondary_status" >&2
    exit 1
fi
if ! process_is_running "$application_pid"; then
    printf 'error: primary OpenLator process exited after second-instance forwarding\n' >&2
    exit 1
fi

window_reactivated=0
for ((attempt = 0; attempt < 80; attempt++)); do
    if ! process_is_running "$application_pid"; then
        printf 'error: primary OpenLator process exited before handling activation\n' >&2
        exit 1
    fi
    if xdotool search --onlyvisible --name '^OpenLator$' 2>/dev/null | \
        grep -Fxq "$window_id"; then
        window_reactivated=1
        break
    fi
    sleep 0.125
done
if [ "$window_reactivated" -ne 1 ]; then
    printf 'error: second-instance activation did not restore the primary window\n' >&2
    exit 1
fi
window_count=$(xdotool search --name '^OpenLator$' 2>/dev/null | sort -u | wc -l)
if [ "$window_count" -ne 1 ]; then
    printf 'error: expected one OpenLator window after forwarding, found %s\n' \
        "$window_count" >&2
    exit 1
fi
if ! gdbus call --session \
    --dest org.freedesktop.DBus \
    --object-path /org/freedesktop/DBus \
    --method org.freedesktop.DBus.NameHasOwner \
    "$application_id" 2>/dev/null | grep -q true; then
    printf 'error: primary lost its D-Bus name after forwarding\n' >&2
    exit 1
fi

sleep 0.5
forwarded_screenshot="$output_directory/openemu-forwarded.png"
import -display "$DISPLAY" -window "$window_id" "$forwarded_screenshot"
validate_screenshot "$forwarded_screenshot"

# Ask the client to close gracefully. xdotool's similarly named windowclose
# command destroys the X window directly and bypasses GtkWindow::close-request.
xdotool windowquit "$window_id"
closed=0
for ((attempt = 0; attempt < 80; attempt++)); do
    if ! process_is_running "$application_pid"; then
        closed=1
        break
    fi
    sleep 0.125
done
if [ "$closed" -ne 1 ] && ! process_is_running "$application_pid"; then
    closed=1
fi
if [ "$closed" -ne 1 ]; then
    ps -o pid=,ppid=,stat=,etime=,command= -p "$application_pid" \
        >"$output_directory/close-timeout-process.txt" 2>&1 || true
    xdotool search --name '^OpenLator$' \
        >"$output_directory/close-timeout-windows.txt" 2>&1 || true
    gdbus call --session \
        --dest org.freedesktop.DBus \
        --object-path /org/freedesktop/DBus \
        --method org.freedesktop.DBus.NameHasOwner \
        "$application_id" \
        >"$output_directory/close-timeout-dbus.txt" 2>&1 || true
    printf 'error: OpenLator did not exit after its window was closed\n' >&2
    exit 1
fi

set +e
wait "$application_pid"
application_status=$?
set -e
application_pid=
if [ "$application_status" -ne 0 ]; then
    printf 'error: OpenLator exited with status %s\n' "$application_status" >&2
    exit 1
fi

name_released=0
for ((attempt = 0; attempt < 40; attempt++)); do
    if ! gdbus call --session \
        --dest org.freedesktop.DBus \
        --object-path /org/freedesktop/DBus \
        --method org.freedesktop.DBus.NameHasOwner \
        "$application_id" 2>/dev/null | grep -q true; then
        name_released=1
        break
    fi
    sleep 0.125
done
if [ "$name_released" -ne 1 ]; then
    printf 'error: OpenLator retained its D-Bus name after clean exit\n' >&2
    exit 1
fi
if grep -Eq '(GLib(-GIO|-GObject)?|Gtk|Gdk)-CRITICAL' \
    "$output_directory/primary.log" "$output_directory/secondary.log"; then
    printf 'error: GTK/GLib emitted a critical diagnostic during the lifecycle smoke\n' >&2
    exit 1
fi

printf 'gdk_backend=x11\ngsk_renderer=%s\ndbus_name_owned=yes\nwindow_mapped=yes\nscreenshot_painted=yes\nsecond_instance_forwarded=yes\nwindow_reactivated=yes\nsingle_window=yes\ncritical_diagnostics=none\nclean_window_close=yes\ndbus_name_released=yes\n' \
    "$GSK_RENDERER" \
    >"$output_directory/results.txt"
printf 'OpenLator headless GTK smoke passed.\n'
