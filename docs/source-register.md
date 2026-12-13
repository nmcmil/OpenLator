# OpenLator source register

This register covers the native Linux/Luma application and the one core bundle
currently exercised by its Fedora VM. It is an engineering record, not a
substitute for release counsel reviewing the complete upstream core inventory
in `CORE_LICENSES.json`.

| Material | Exact source | License | Use and modifications |
|---|---|---|---|
| OpenEmu application and system definitions | [OpenEmu/OpenEmu](https://github.com/OpenEmu/OpenEmu), commit `1d205104640d8410659d321809889cbfd06b99a9` | BSD-3-Clause for OpenEmu application sources; individual cores retain their own licenses | Existing repository foundation. The Linux directory adds a native Swift/C host, GTK/Luma UI facade, XDG library services, core ABI, tests, and Fedora packaging. No Objective-C/AppKit binary is used on Linux. |
| Luma Developer Platform / AppKit | Project Luma source, commit `d58a6c5e9b2d34a11a085f3c4164d0510a0ac539` | Apache-2.0 | Consumed through the public `luma-ui-1` pkg-config/API and the Luma platform development package. No Luma source is copied into OpenEmu. |
| mGBA engine | [mGBA 0.10.2](https://github.com/mgba-emu/mgba/releases/tag/0.10.2), source archive SHA-256 `60afef8fb79ba1f7be565b737bae73c6604a790391c737f291482a7422d675ae` | MPL-2.0 | Optional GBA engine behind the BSD-2-Clause OpenLator adapter. The build accepts a compatible system engine or the checksum-pinned upstream archive and installs the upstream license in the core bundle. |
| bsnes Mercury engine | Fedora 44 `libretro-bsnes-mercury-0-0.12.26.20240513git60c204c.fc44`, [Fedora package](https://packages.fedoraproject.org/pkgs/libretro-bsnes-mercury/libretro-bsnes-mercury/) | GPL-3.0-or-later | Normal Fedora runtime dependency behind `Native/Cores/BSNES`, a BSD-3-Clause adapter from libretro callbacks to the OpenLator core ABI. The engine remains in Fedora's package and is not copied into OpenEmu's bundle. Snes9x remains excluded because its noncommercial license is not suitable for this distribution path. |
| OpenEmu controller illustrations | `OpenEmu/SystemPlugins/*/Images.xcassets/controller_*.imageset/controller_*.png` at OpenEmu commit `1d205104640d8410659d321809889cbfd06b99a9`; creator credits in repository `ILLUSTRATIONS.md` | OpenEmu repository BSD-3-Clause distribution terms, with creator credit retained | Original 1x controller illustrations used only by the native Controls preferences. Masks and 2x duplicates are not packaged. `docs/upstream-ILLUSTRATIONS.md` preserves the pinned creator register; `docs/upstream-OPENEMU-LICENSE.txt` preserves the upstream notice. The clean recovery omitted the illustration directory despite the historical notes. Restored 38 illustrations from the exact pinned asset sets, with source paths/Git blob IDs/SHA-256 in `docs/controller-assets.json`. `controller_computer` and `controller_sv` are absent at that pin and keep the native placeholder. |
| OpenVGDB metadata catalogue | [OpenVGDB v29.0](https://github.com/OpenVGDB/OpenVGDB/releases/tag/v29.0), `openvgdb.zip` SHA-256 `2441ff51ce4b8d942d342c057eaccc83bd3f4eba3118bc73bbc2ae269cb0f329` | No catalogue license is declared upstream; [license clarification remains open](https://github.com/OpenVGDB/OpenVGDB/issues/43) | Preserves upstream OpenEmu's metadata matching. The application downloads the pinned catalogue during the background missing-art pass after opening/import, or after an explicit **Download Cover Art** retry. It is runtime user data and is never packaged or redistributed. Review is required before any offline image includes a copy. |
| Libretro thumbnail service | [libretro-thumbnails](https://github.com/libretro-thumbnails/libretro-thumbnails) through `https://thumbnails.libretro.com/` | Individual artwork rights are not declared as one repository-wide software license | Background runtime fallback after import and on opening a library, plus explicit retry, for OpenVGDB matches whose legacy image host rejects a direct request. The app requests a title/region-matched box-art file; it does not package, mirror, or redistribute thumbnail repositories. Review is required before any artwork is included in a release image. |
| Luma OpenEmu simulator | Local visual study under `openemu-luma`; OpenEmu-derived assets identify the same upstream commit above | Reference only | Used as a visual/interaction oracle. Browser code, commercial box-art crops, supplied screenshots, ROMs, and BIOS files are not included in the native package. |
| Fedora build environment | `registry.fedoraproject.org/fedora@sha256:69b1219730fe52d6cbb0874cbc1a36dd43b722354a603f6cdf73acbff8dd7c59` | Fedora package licenses | Pinned clean builder used for debug/release tests and RPM generation. The generated RPM records normal dynamic dependencies rather than bundling Fedora or Luma libraries. |
| OpenLator test pattern | `Linux/Native/TestPatternCore` in this repository | BSD-3-Clause | Deterministic diagnostic core used for renderer, audio, input, state, and VM UI testing. It contains no game data. |

## Assets deliberately excluded

- ROMs and proprietary BIOS/firmware.
- Commercial box art and gameplay screenshots from the simulator.
- Browser simulator JavaScript/CSS.
- macOS frameworks, binaries, nibs/storyboards, and Objective-C runtime code.
- Core engines marked `blocked` in `CORE_LICENSES.json`.

Production game artwork is acquired only through an explicit user action and
remains outside the application package. Commercial console and game artwork
rights remain the property of their owners; controller illustrations are
presented only to identify the controls being configured.

### Controller layouts (SDL_GameControllerDB)

`Packaging/gamecontrollerdb.txt` holds the Linux mappings of the community
SDL_GameControllerDB (https://github.com/mdqinc/SDL_GameControllerDB, zlib
License), vendored from the snapshot the PPSSPP libretro core bundles. Other
platforms' lines and the mappings PPSSPP appended from its own older file were
removed; the remaining lines are unchanged. It is installed once, app-level,
as `/usr/share/openlator/gamecontrollerdb.txt` with
`Packaging/LICENSE.gamecontrollerdb`. The app consults it only for pads SDL's
own drivers and built-in database cannot map. It is data, not code.

### Lucide save glyph

The app-owned `Native/LinuxPlatform/icons/openemu-save-symbolic.svg` is Lucide
0.468.0 `icons/save.svg`, with GTK symbolic stroke classes and the native1.6px
stroke weight applied. Original geometry is retained at `icons/upstream/save.svg`, from
https://github.com/lucide-icons/lucide/tree/0.468.0 (SHA256
`ee9d56a7fec4b20dd6689546d41f68219ea8cbd67f99bd17a1bdaff5be6edb53` upstream).
Its ISC/Feather notices are retained in `icons/LICENSE.Lucide` and the private
package. This is an independently licensed icon asset, not toolkit code. Other
action-bar glyphs use the public shared Lucide icon names, including
`power` for quitting a game. No platform
icon fallback is used in these bars.

The Cover Flow view glyph, `icons/openemu-cover-flow-symbolic.svg`, is Lucide
0.468.0 `columns-3.svg` (original geometry at `icons/upstream/columns-3.svg`) with the
same symbolic classes and 1.6 px stroke; the touch controls' left arrow,
`icons/openemu-arrow-left-symbolic.svg`, is Lucide `arrow-left.svg` the same way
(original at `icons/upstream/arrow-left.svg`). They are bundled because not every
platform kit ships `columns-3` or `arrow-left` (luma.130 has no `arrow-left`); `Scripts/check-icons.py` keeps every glyph the app names
resolvable in its own bundle or in the oldest supported kit.

The player's play and pause glyphs are filled, as Luma's shared media transport fills
them: `icons/openemu-play-filled-symbolic.svg` and `icons/openemu-pause-filled-symbolic.svg`
keep Lucide 0.468.0 `play.svg` and `pause.svg` geometry (originals in `icons/upstream/`,
from lucide-static@0.468.0; SHA256 `f0cab5b458fdf5e5d5d1a8aeb3d368ccab337cc578b1f8081807b8e39f68f1a1`
and `7babb01e85dae42b66c9b1e399cd1c50380d3d9a586ff025685bcc45e726fea9`) with a
foreground fill and the native 1.6px stroke. Fullscreen uses Lucide's corner
`maximize.svg`/`minimize.svg` (SHA256 `0864b30f3a6b95b49375c93ad874db47474a56bd2d6276c51e938f0b5e4ade9e`,
`043ddac5e95b96c443d42d15a4444f70fc24aa57d7642ce7c782bb2644ed5be4`) as
`openemu-fullscreen-symbolic`/`openemu-fullscreen-exit-symbolic`, because the window's
own maximize control already uses `maximize-2`. Same ISC notice.
