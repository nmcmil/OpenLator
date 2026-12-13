#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Install the built OpenLator binary and its data into a Flatpak prefix.
#   install-app.sh BINARY PREFIX
# Run from the source root inside the Flatpak build (see the manifests here).
set -euo pipefail
binary=$1 prefix=$2
id=io.github.nmcmil.OpenLator
licenses=$prefix/share/licenses/$id
install -Dm755 "$binary" "$prefix/libexec/openlator/openlator"
install -d "$prefix/bin"
ln -sf ../libexec/openlator/openlator "$prefix/bin/openlator"

install -Dm644 "Packaging/$id.desktop" "$prefix/share/applications/$id.desktop"
install -Dm644 "Packaging/flatpak/$id.metainfo.xml" "$prefix/share/metainfo/$id.metainfo.xml"
for size in 16 24 32 48 64 128 256 512; do
    install -Dm644 "Packaging/icons/openlator-$size.png" "$prefix/share/icons/hicolor/${size}x$size/apps/$id.png"
done
# The TV home's wide tile (X-Luma-TV-Tile): the shell reads a Flatpak's tile
# from share/luma-tv/<tile>.svg in its deploy. Not under hicolor: flatpak only
# exports square app icons.
install -Dm644 "Packaging/icons/$id-tv.svg" "$prefix/share/luma-tv/$id-tv.svg"

# App-owned Lucide glyphs, found through the icon theme.
for glyph in Native/LinuxPlatform/icons/*.svg; do
    install -Dm644 "$glyph" "$prefix/share/icons/hicolor/scalable/actions/$(basename "$glyph")"
done

# Console and controller illustrations.
for folder in Systems Controllers; do
    install -d "$prefix/share/openlator/$folder"
    install -m644 "Resources/$folder/"*.png "$prefix/share/openlator/$folder/"
done

# Touch skins (also compiled in; for people making their own, docs/skin-format.md).
install -d "$prefix/share/openlator/Skins"
install -m644 Resources/Skins/*.json "$prefix/share/openlator/Skins/"

# Community layouts for pads SDL does not know (zlib).
install -Dm644 Packaging/gamecontrollerdb.txt "$prefix/share/openlator/gamecontrollerdb.txt"

install -Dm644 LICENSE "$licenses/LICENSE"
install -Dm644 Packaging/LICENSE.gamecontrollerdb "$licenses/LICENSE.gamecontrollerdb"
install -Dm644 Native/LinuxPlatform/icons/LICENSE.Lucide "$licenses/LICENSE.Lucide"
for notice in docs/upstream-OPENEMU-LICENSE.txt docs/upstream-ILLUSTRATIONS.md CREDITS.md docs/source-register.md; do
    if [[ -f $notice ]]; then install -Dm644 "$notice" "$licenses/$(basename "$notice")"; fi
done

# Notices of every vendored crate compiled into the binary.
if [[ -d cargo/vendor ]]; then
    for crate in cargo/vendor/*/; do
        name=$(basename "$crate")
        for notice in "$crate"/{LICENSE,LICENCE,COPYING,COPYRIGHT,NOTICE}*; do
            [[ -f $notice ]] || continue
            install -Dm644 "$notice" "$licenses/rust/$name/$(basename "$notice")"
        done
    done
fi
