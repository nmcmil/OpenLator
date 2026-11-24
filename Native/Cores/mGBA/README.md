# OpenLator mGBA adapter

This directory is the first native-engine adapter for the Linux core ABI. It wraps the
legacy `mCore` API used by OpenEmu's vendored mGBA snapshot and does not depend on
Objective-C, Cocoa, OpenGL, GTK, or Swift.

Implemented boundaries:

- GBA ROM loading and adjacent battery-save autoloading through mGBA's VFS;
- one-frame execution with RGBA8888 video callbacks;
- mGBA signed-16 stereo conversion to the Linux host's interleaved Float32 audio;
- all ten `OEGBAButton*` logical controls (player index 0 or 1 is accepted while the
  Linux input data is normalized);
- lifecycle, reset, pause/rate metadata, video/audio descriptors; and
- in-memory mGBA save-state containers, including battery savedata.

The adapter calls host callbacks synchronously. Video and audio pointers remain owned by
the adapter and must not be retained past the callback/next frame.

## System libmgba

Configure from this directory:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build --prefix "$HOME/.local"
```

With the default XDG paths, installation creates this directly loadable bundle:

```text
~/.local/share/openlator/Cores/org.openemu.mGBA/
├── core.json
├── openemu_mgba_core.so
├── LICENSE
└── LICENSE.mGBA
```

`CoreRegistry` discovers `core.json`, then opens the relative library named in the
manifest. The manifest identifies `org.openemu.mGBA`, ABI 1, and compatibility with
`openemu.system.gba`.

If `XDG_DATA_HOME` is customized, point the install root at its OpenLator Cores directory:

```sh
cmake -S . -B build \
  -DOE_MGBA_CORE_INSTALL_ROOT="$XDG_DATA_HOME/openlator/Cores"
cmake --build build
cmake --install build
```

`OE_MGBA_CORE_INSTALL_ROOT` may be relative to `CMAKE_INSTALL_PREFIX` or absolute. Use
`OE_MGBA_BUNDLE_VERSION` to override the discovered engine version written to both the
manifest and exported core descriptor; values are restricted to JSON-safe version
characters. `OE_MGBA_LICENSE_FILE` defaults to the repository's MPL-2.0 mGBA license;
set it to the matching upstream license when building this adapter standalone.

CMake first asks pkg-config for `mgba` or `libmgba`. Upstream mGBA does not currently
install a `.pc` file, and Fedora currently packages the libretro core rather than a
public `libmgba` development package, so this route is opportunistic. A compile probe
also rejects current mGBA releases whose `mCore` video/audio API has changed from the
OpenEmu snapshot (`currentVideoSize`/`mAudioBuffer` instead of
`desiredVideoDimensions`/blip channels). Linking mismatched `mCore` layouts is unsafe.

For a compatible library installed without pkg-config, pass both paths explicitly:

```sh
cmake -S . -B build \
  -DOE_MGBA_INCLUDE_DIR=/path/to/mgba/include \
  -DOE_MGBA_LIBRARY=/path/to/libmgba.so \
  '-DOE_MGBA_ENGINE_DEFINITIONS=MINIMAL_CORE=1;DISABLE_THREADING;M_CORE_GBA'
```

Omit `OE_MGBA_ENGINE_DEFINITIONS` for a normal full-library build. It is required when
the supplied engine was compiled with layout-affecting options such as
`MINIMAL_CORE=1` or `COLOR_16_BIT`; the adapter and engine must see the same `mCore`
and `color_t` definitions.

If this directory is added from a parent CMake build that already defines the engine,
set `OE_MGBA_TARGET` to that target name.

## Building a vendored engine

The repository's top-level `mGBA/` directory is an OpenEmu core snapshot, not a complete
upstream mGBA checkout: it has no root `CMakeLists.txt`, generated `mgba/flags.h`, or
generated version source. It therefore cannot be passed directly to
`OE_MGBA_SOURCE_DIR`.

For a reproducible development/CI build, the adapter can download the complete upstream
mGBA 0.10.2 source archive. The URL is pinned to the release tag and guarded by a
SHA-256 checksum in CMake:

```sh
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DOE_MGBA_FETCH_UPSTREAM=ON \
  -DOE_MGBA_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix "$HOME/.local"
```

This route requires CMake 3.28 or newer and builds only the static GBA engine and the OpenLator module; it does not
build mGBA's Qt/SDL frontends or its GB/GBC engine. Network access is confined to the
configure step. Offline/release builders can pre-supply the same extracted source tree
through `OE_MGBA_SOURCE_DIR`.

This fetched-engine route has been verified in a pinned Fedora 44 container: the
adapter and upstream 0.10.2 GBA engine built, the runtime bundle installed into a
private prefix, and the linked legal-ROM ABI smoke passed. That smoke covers core
lifecycle, frames, Float32 audio callbacks, logical input, pause/reset, and in-memory
state round trips. It does not cover the GTK presentation path, PipeWire output, SDL
hardware, writable battery persistence, or interactive gameplay.

There are two practical paths:

1. Restore the complete upstream mGBA 0.10.2 source tree (the version tagged by this
   OpenEmu snapshot), retaining its MPL-2.0 license and notices. Give that tree to
   `OE_MGBA_SOURCE_DIR`; this CMake file requests `LIBMGBA_ONLY=ON`, GBA enabled, and GB
   disabled.
2. Create a parent static-library target from the files enumerated by
   `mGBA/mGBA.xcodeproj/project.pbxproj`, excluding `src/platform/openemu/`. Use
   `mGBA/include` and `mGBA/src` as include roots and preserve the snapshot definitions
   `M_CORE_GBA`, `DISABLE_THREADING`, `MINIMAL_CORE=1`, and `MGBA_STANDALONE`. On Linux,
   include the POSIX/VFS implementations (`src/util/vfs.c`, `vfs-fd.c`,
   `vfs-dirent.c`, and `vfs-mem.c`) and generate the feature/configuration headers that
   upstream CMake normally produces. Pass the resulting target as `OE_MGBA_TARGET`.
   The adapter copies that target's private compile definitions so its view of the
   legacy function table stays ABI-compatible.

The second route still needs a reviewed source manifest and Linux link test; this
groundwork intentionally does not pretend the macOS Xcode source list is already a
supported Fedora build system.

## Known integration limits

- Battery saves default to a `.sav` beside the ROM because ABI v1 has no host-provided
  save directory. A read-only ROM location therefore prevents persistence.
- This adapter targets GBA only, matching `GBACoreCreate`; mGBA's GB/GBC engine needs a
  separate system adapter/identifier.
- A current-upstream mGBA backend needs a second implementation for its newer
  `mColor`/`mAudioBuffer` API before it can be selected safely.

## Licensing

The adapter is BSD-2-Clause and retains the notice from OpenEmu's original mGBA game
core. mGBA itself is MPL-2.0; keep the upstream `LICENSE` and source-file notices with
any vendored or redistributed engine build. See [LICENSE](LICENSE) for the adapter text.
