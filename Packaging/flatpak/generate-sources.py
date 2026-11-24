#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Regenerate the Flatpak source lists from the pinned inputs.

    python3 Packaging/flatpak/generate-sources.py [--check]

Writes, next to this script:
- cargo-sources.json: every crates.io package in Cargo.lock, vendored offline
  (the format flatpak-cargo-generator emits).
- libretro-cores.json and libretro-cores-noncommercial.json: one module per
  bundled core in Packaging/libretro-cores.json, built by build-core.py. Cores
  whose license forbids commercial use go to the NonCommercial extension.
--check fails when a committed file differs from what would be generated.
"""
import json
import pathlib
import sys
import tomllib

here = pathlib.Path(__file__).resolve().parent
root = here.parent.parent
VENDOR = "cargo/vendor"
APP_ID = "io.github.nmcmil.OpenLator"
NONCOMMERCIAL_PREFIX = "/app/extensions/NonCommercial"


def cargo_sources():
    lock = tomllib.loads((root / "Cargo.lock").read_text())
    sources = []
    for package in sorted(lock["package"], key=lambda p: (p["name"], p["version"])):
        source = package.get("source", "")
        if not source:
            continue
        if source != "registry+https://github.com/rust-lang/crates.io-index":
            sys.exit(f"{package['name']}: unsupported source {source}")
        name, version, checksum = package["name"], package["version"], package["checksum"]
        dest = f"{VENDOR}/{name}-{version}"
        sources.append({
            "type": "archive",
            "archive-type": "tar-gzip",
            "url": f"https://static.crates.io/crates/{name}/{name}-{version}.crate",
            "sha256": checksum,
            "dest": dest,
        })
        sources.append({
            "type": "inline",
            "contents": json.dumps({"package": checksum, "files": {}}),
            "dest": dest,
            "dest-filename": ".cargo-checksum.json",
        })
    sources.append({
        "type": "inline",
        "contents": (
            "[source.vendored-sources]\n"
            f'directory = "{VENDOR}"\n\n'
            "[source.crates-io]\n"
            'replace-with = "vendored-sources"\n'
        ),
        "dest": "cargo",
        "dest-filename": "config.toml",
    })
    return sources


def noncommercial(core):
    return "non-commercial" in core["license"].lower()


def core_modules():
    catalog = json.loads((root / "Packaging/libretro-cores.json").read_text())
    tools = {tool["name"]: tool for tool in catalog.get("tools", [])}
    free, restricted = [], []
    for core in catalog["cores"]:
        if not core.get("bundle", True):
            continue
        name = core["name"]
        sources = [{
            "type": "git",
            "url": f"https://github.com/{core['repository']}.git",
            "commit": core["commit"],
            "dest": "engine",
        }]
        for item in catalog.get("systemFileReplacements", []):
            if item["core"] != name:
                continue
            # codeload URLs carry no file extension.
            sources.append({"type": "archive", "archive-type": "tar-gzip", "url": item["url"],
                            "sha256": item["sha256"], "dest": f"replacements/{item['name']}"})
            tool = tools[item["assembler"]]
            sources.append({"type": "archive", "archive-type": "tar-gzip", "url": tool["url"],
                            "sha256": tool["sha256"], "dest": f"tools/{tool['name']}"})
        prefix = NONCOMMERCIAL_PREFIX if noncommercial(core) else "/app/share/openlator"
        module = {
            "name": f"core-{name}",
            "buildsystem": "simple",
            "build-commands": [
                f"python3 /app/lib/openlator-build/build-core.py {name} {prefix}/Cores",
            ],
            "sources": sources,
        }
        if name == "mupen64plus_next":
            # The x86-64 dynarec is assembled with nasm; aarch64 builds use the interpreter.
            module["only-arches"] = ["x86_64"]
            # libco's assembly breaks under LTO, which some SDKs turn on.
            module["build-options"] = {"cflags": "-fno-lto", "cxxflags": "-fno-lto", "ldflags": "-fno-lto"}
        (restricted if noncommercial(core) else free).append(module)
    return free, restricted


def render(value):
    return json.dumps(value, indent=2, ensure_ascii=False) + "\n"


def main():
    check = "--check" in sys.argv[1:]
    free, restricted = core_modules()
    outputs = {
        "cargo-sources.json": cargo_sources(),
        "libretro-cores.json": {"name": "libretro-cores", "buildsystem": "simple",
                                "build-commands": [], "modules": free},
        "libretro-cores-noncommercial.json": {"name": "libretro-cores-noncommercial",
                                              "buildsystem": "simple", "build-commands": [],
                                              "modules": restricted},
    }
    stale = []
    for name, value in outputs.items():
        path = here / name
        text = render(value)
        if check:
            if not path.exists() or path.read_text() != text:
                stale.append(name)
        else:
            path.write_text(text)
    if stale:
        sys.exit("Regenerate: " + " ".join(stale))


if __name__ == "__main__":
    main()
