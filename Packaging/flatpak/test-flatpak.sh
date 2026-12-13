#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Headless check of an installed OpenLator Flatpak, with a throwaway HOME:
#   Packaging/flatpak/test-flatpak.sh WORK_DIR
# 1. The bundled cores boot generated test ROMs inside the app's sandbox
#    (Tests/Native/libretro_core_smoke.c, compiled with the app's SDK).
# 2. The app starts under Xvfb, builds its library, draws its window, answers
#    activation and quits cleanly, with no GTK criticals and no "*** BUG ***".
# Needs flatpak (with the app's SDK installed for --devel), xvfb-run,
# dbus-run-session, gdbus, python3, xdotool and ImageMagick's import.
set -euo pipefail
id=io.github.nmcmil.OpenLator
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
if [[ -z ${OPENLATOR_TEST_SESSION:-} ]]; then
    work=$(realpath -m "$1")
    rm -rf "$work"; mkdir -p "$work/home" "$work/src"
    # A short runtime folder: socket paths there must stay under 108 bytes.
    runtime=$(mktemp -d "${TMPDIR:-/tmp}/olrt.XXXXXX")
    trap 'rm -rf "$runtime"' EXIT
    status=0
    # flatpak run needs a session bus for its D-Bus proxy.
    HOME=$work/home XDG_RUNTIME_DIR=$runtime OPENLATOR_TEST_SESSION=1 \
        dbus-run-session -- "$0" "$@" || status=$?
    exit "$status"
fi
work=$(realpath -m "$1")
cp "$root/Tests/Native/libretro_core_smoke.c" "$work/src/"
cp -R "$root/Native/CoreAPI/include" "$work/src/include"
python3 "$root/Scripts/make-smoke-roms.py" "$work/roms" > /dev/null
failed=0
fail() { echo "FAILED $*"; failed=$((failed + 1)); }

# ── Cores ───────────────────────────────────────────────────────────────────
flatpak run --devel --filesystem="$work" --command=gcc "$id" -O1 -std=c11 -Wall -Wextra \
    -I"$work/src/include" "$work/src/libretro_core_smoke.c" -o "$work/smoke" -ldl -lm
listing=$(flatpak run --command=ls "$id" /app/share/openlator/Cores)
echo "bundled cores: $(echo "$listing" | wc -l)"
smoke() {
    local dir=$1 core=$2 rom=$3 button=$4; shift 4
    local bundle="$dir/org.openemu.libretro.NAME"
    bundle=${bundle/NAME/$core}
    if flatpak run --filesystem="$work" --command=env "$id" "$@" timeout 60 "$work/smoke" \
        "$bundle" "$work/roms/$rom" "$button" > "$work/smoke-$core-$rom.log" 2>&1; then
        echo "core ok: $core $rom"
    else
        fail "core $core $rom"; tail -5 "$work/smoke-$core-$rom.log"
    fi
}
smoke /app/share/openlator/Cores nestopia smoke.nes OENESButtonA
smoke /app/share/openlator/Cores gambatte smoke.gb OEGBButtonA
smoke /app/share/openlator/Cores stella2014 smoke.a26 OE2600ButtonFire1
smoke /app/share/openlator/Cores mednafen_pce_fast smoke.pce OEPCEButton1
smoke /app/share/openlator/Cores nestopia smoke.fds OENESButtonStart \
    OE_SMOKE_FRAMES=600 OE_SMOKE_SILENT=1 OE_SMOKE_EXPECT_TOP=255,255,255
smoke /app/share/openlator/Cores bsnes smoke.sfc OESNESButtonB
smoke /app/share/openlator/Cores clownmdemu smoke.md OEGenesisButtonA
smoke /app/share/openlator/Cores gearsystem smoke.sms OESMSButtonA
smoke /app/share/openlator/Cores gearsystem smoke.gg OEGGButtonA
smoke /app/share/openlator/Cores a5200 smoke.a52 OE5200ButtonFire1 OE_SMOKE_SILENT=1
smoke /app/share/openlator/Cores atari800 smoke.xex OEA8ButtonFire OE_SMOKE_SILENT=1
smoke /app/share/openlator/Cores virtualjaguar smoke.j64 OEJaguarButtonA OE_SMOKE_SILENT=1
smoke /app/share/openlator/Cores potator smoke.sv OESVButtonA OE_SMOKE_SILENT=1
# BIOS-only systems boot on stand-in system ROMs from make-smoke-roms.py.
for pair in o2em:smoke.o2:OEOdyssey2ButtonAction gearcoleco:smoke.col:OEColecoVisionButton1 \
    freeintv:smoke.int:OEIntellivisionButton1 vecx:smoke.vec:OEVectrexButton1; do
    IFS=: read -r core rom button <<< "$pair"
    smoke /app/share/openlator/Cores "$core" "$rom" "$button" OE_SMOKE_SILENT=1 \
        OE_LIBRETRO_SYSTEM_DIRECTORY="$work/roms/system/$core"
done
smoke /app/share/openlator/Cores mednafen_saturn smoke.cue OESaturnButtonA OE_SMOKE_SILENT=1 \
    OE_LIBRETRO_SYSTEM_DIRECTORY="$work/roms/system/mednafen_saturn"
# melonDS DS boots DS homebrew on its built-in free BIOS; the test ROM paints the top screen red.
smoke /app/share/openlator/Cores melondsds smoke.nds OENDSButtonA OE_SMOKE_SILENT=1 \
    OE_SMOKE_FRAMES=120 OE_SMOKE_EXPECT_TOP=255,0,0
# Without its system ROM vecx refuses the game instead of running without one.
mkdir -p "$work/no-system-files"
if flatpak run --filesystem="$work" --command=env "$id" OE_LIBRETRO_SYSTEM_DIRECTORY="$work/no-system-files" \
    timeout 60 "$work/smoke" /app/share/openlator/Cores/org.openemu.libretro.vecx "$work/roms/smoke.vec" \
    OEVectrexButton1 > "$work/smoke-vecx-nobios.log" 2>&1; then
    fail "vecx started without a system ROM"
else
    echo "core ok: vecx refuses to start without vectrex.bin"
fi
if flatpak run --filesystem="$work" --command=env "$id" OE_LIBRETRO_SYSTEM_DIRECTORY="$work/no-system-files" \
    timeout 60 "$work/smoke" /app/share/openlator/Cores/org.openemu.libretro.mednafen_saturn "$work/roms/smoke.cue" \
    OESaturnButtonA > "$work/smoke-saturn-nobios.log" 2>&1; then
    fail "mednafen_saturn started without a BIOS"
else
    echo "core ok: mednafen_saturn refuses to start without a BIOS"
fi

# ── App ─────────────────────────────────────────────────────────────────────
log=$work/app.log
cat > "$work/session.sh" <<SESSION
#!/usr/bin/env bash
set -u
flatpak run --env=GDK_BACKEND=x11 --env=GSK_RENDERER=cairo --env=LIBGL_ALWAYS_SOFTWARE=1 \
    --env=GTK_A11Y=none --env=G_DEBUG=fatal-criticals $id > "$log" 2>&1 &
app=\$!
database=$HOME/.var/app/$id/data/openlator/Library.sqlite3
for _ in \$(seq 1 120); do
    kill -0 \$app 2>/dev/null || { echo "app exited early"; exit 1; }
    if python3 -c "import sqlite3,sys; c=sqlite3.connect('file:\$database?mode=ro',uri=True,timeout=.1); sys.exit(c.execute('SELECT COUNT(*) FROM systems').fetchone()[0] < 40)" 2>/dev/null; then break; fi
    sleep 0.5
done
gdbus call --timeout 60 --session --dest $id --object-path /${id//./\/} \
    --method org.freedesktop.Application.Activate '{}' > /dev/null || { echo "activation failed"; exit 1; }
sleep 4
xdotool search --name '^OpenLator' > "$work/windows.txt" || true
import -window root "$work/library.png"
gdbus call --session --dest $id --object-path /${id//./\/} \
    --method org.gtk.Actions.Activate quit '[]' '{}' > /dev/null || { echo "quit failed"; exit 1; }
for _ in \$(seq 1 40); do kill -0 \$app 2>/dev/null || break; sleep 0.25; done
kill -0 \$app 2>/dev/null && { echo "app did not quit"; kill \$app; exit 1; }
wait \$app; echo "app exit status \$?"
SESSION
chmod +x "$work/session.sh"
if timeout 150 xvfb-run -a -s "-screen 0 1600x1000x24" dbus-run-session -- "$work/session.sh" > "$work/session.log" 2>&1; then
    cat "$work/session.log"
else
    cat "$work/session.log"; fail "app session"
fi
grep -q 'app exit status 0' "$work/session.log" || fail "app exit status"
[[ -s $work/windows.txt ]] && echo "window: OpenLator mapped" || fail "no OpenLator window"
if [[ -f $work/library.png ]]; then
    colors=$(convert "$work/library.png" -format %k info:)
    echo "library screenshot: $work/library.png ($colors colours)"
    (( colors > 64 )) || fail "library screenshot looks blank"
fi
bugs=$(grep -ac '\*\*\* BUG \*\*\*' "$log" || true)
criticals=$(grep -acE 'CRITICAL|WARNING \*\*' "$log" || true)
echo "*** BUG *** lines: $bugs; GTK warnings/criticals: $criticals"
(( bugs == 0 )) || fail "*** BUG *** in the app log"
echo "failures: $failed"
exit "$failed"
