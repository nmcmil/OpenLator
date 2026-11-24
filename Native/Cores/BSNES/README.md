# OpenLator bsnes adapter

This BSD-3-Clause adapter translates Fedora's separately packaged GPL-3.0-or-later
`libretro-bsnes-mercury` core to OpenEmu's versioned Linux core ABI. It does not
contain Snes9x or any ROM, firmware, controller art, or other proprietary data.

The adapter provides native frame/audio callbacks, the twelve standard SNES
controls, reset/pause, save states, and adjacent `.srm` battery-save loading and
atomic writing. The engine defaults to Fedora's x86_64 path and can be overridden
for testing with `OE_BSNES_LIBRETRO_PATH`.

Build and install it with:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build --prefix "$HOME/.local"
```

Fedora's `libretro-bsnes-mercury` package remains a normal runtime dependency;
the GPL engine is not copied into this core bundle.
