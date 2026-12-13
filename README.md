# OpenLator

OpenLator is a fork and spiritual successor of [OpenEmu](https://github.com/OpenEmu/OpenEmu),
the game library and emulator frontend, made for Linux.

All original work — code, illustrations, designs and artwork from the OpenEmu
project — belongs to its original developers, artists and designers. OpenLator
is not affiliated with or endorsed by the OpenEmu project. See
[CREDITS.md](CREDITS.md) for the full credits, including the controller
illustrators, and [docs/source-register.md](docs/source-register.md) for where
every upstream file comes from.

## Install

Download `io.github.nmcmil.OpenLator.flatpak` from the
[latest release](https://github.com/nmcmil/OpenLator/releases/latest) and install it:

```sh
flatpak install --user io.github.nmcmil.OpenLator.flatpak
```

It runs on the GNOME 51 runtime from Flathub, which Flatpak installs if it is missing.

## Build

OpenLator is written in Rust and C on GTK 4, libadwaita and LumaUI. On Fedora,
`Scripts/bootstrap-fedora.sh` installs the build dependencies:
GTK 4, libadwaita, LumaUI (`luma-ui-1`), SDL3, PipeWire, libarchive, libcurl,
SQLite and libepoxy, plus Rust 1.85 or newer.

```sh
cargo build --release --features native-ui
cargo test --features native-ui --lib
```

The application binary is `target/release/openlator`. The GUI tests in
`Scripts/test-native-*.sh` and `Scripts/test-rust-application.sh` run under
Xvfb and a private D-Bus session (`xvfb-run`, `dbus-run-session`).

Every emulator core is built in: the Flatpak bundles the libretro cores pinned
in `Packaging/libretro-cores.json` and OpenLator's own core adapters
(`Native/Cores`), so there is nothing extra to install. A few systems (3DO and
32X) are left out only because their emulators' licences forbid redistribution.
Each core keeps its own licence; see [CORE_LICENSES.json](CORE_LICENSES.json).

## Licence

OpenLator is distributed under the BSD 3-Clause licence ([LICENSE](LICENSE)).
OpenEmu's notice for derived code is kept in
[docs/upstream-OPENEMU-LICENSE.txt](docs/upstream-OPENEMU-LICENSE.txt).
