#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Build one libretro core into an OpenLator core bundle, inside a Flatpak build.

    build-core.py engine NAME DESTINATION   upstream engine, licenses, assets, metadata
    build-core.py bridge DESTINATION        the OpenLator bridge for every built engine

The two stages are separate Flatpak modules so the slow engine builds stay cached
when only the bridge or the app changes. For an engine, run from the module's build
directory: the core's pinned source is in engine/, free system-file replacements in
replacements/<name>/ and their assemblers in tools/<name>/ (generate-sources.py lays
these out). The core catalogue and the license come from the openlator-core-catalog
module; the bridge source from the openlator-bridge module.
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys

support = pathlib.Path(__file__).resolve().parent
catalog = json.loads((support / "libretro-cores.json").read_text())


def run(*command, cwd=None):
    print("+", " ".join(map(str, command)), flush=True)
    subprocess.run(list(map(str, command)), cwd=cwd, check=True)


def build_bridge(core, bundle):
    identifier = bundle.name
    options = ";".join(f"{key}={value}" for key, value in core.get("options", {}).items())
    run(os.environ.get("CC", "cc"), "-O2", "-fPIC", "-shared", "-std=c11", "-Wall", "-Wextra",
        f'-DOE_LR_ID="{identifier}"', f'-DOE_LR_NAME="{core["displayName"]}"',
        f'-DOE_LR_VERSION="{core["commit"][:12]}"', f'-DOE_LR_LIBRARY="{core["library"]}"',
        f'-DOE_LR_OPTIONS="{options}"',
        f"-I{support}/CoreAPI/include", f"-I{support}/Libretro",
        support / "Libretro/openemu_libretro_core.c", "-o", bundle / "openemu_libretro_core.so",
        "-ldl", "-lm")
    (bundle / "openemu_libretro_core.so").chmod(0o644)


if sys.argv[1] == "bridge":
    destination = pathlib.Path(sys.argv[2])
    built = 0
    for core in catalog["cores"]:
        bundle = destination / "org.openemu.libretro.NAME".replace("NAME", core["name"])
        if bundle.is_dir():
            build_bridge(core, bundle)
            built += 1
    if built == 0:
        sys.exit("bridge: no engines installed")
    print(f"bridge: built for {built} cores")
    sys.exit(0)
if sys.argv[1] != "engine":
    sys.exit("usage: build-core.py engine NAME DESTINATION | bridge DESTINATION")
name, destination = sys.argv[2], pathlib.Path(sys.argv[3])
core = next(c for c in catalog["cores"] if c["name"] == name)
jobs = os.environ.get("FLATPAK_BUILDER_N_JOBS", str(os.cpu_count() or 2))
source = pathlib.Path.cwd() / "engine"
directory = source / core["directory"]


def vendor_args():
    """CMake FetchContent dependencies, pinned in the catalog and laid out in vendor/NAME."""
    args = [f"-DFETCHCONTENT_SOURCE_DIR_{item['name'].upper()}={source / 'vendor' / item['name']}"
            for item in core.get("vendor", [])]
    # Some projects add <name>-src/cmake under FETCHCONTENT_BASE_DIR to the module path,
    # which stays empty when the sources come from vendor/; point at the vendored copies.
    modules = [str(source / "vendor" / item["name"] / "cmake") for item in core.get("vendor", [])
               if (source / "vendor" / item["name"] / "cmake").is_dir()]
    if modules:
        args.append("-DCMAKE_MODULE_PATH=" + ";".join(modules))
    return ["-DFETCHCONTENT_FULLY_DISCONNECTED=ON", *args] if args else []


if core.get("build") == "cmake":
    tree = source / "build-flatpak"
    run("cmake", "-S", directory, "-B", tree, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        *vendor_args(), *core.get("cmakeArgs", []))
    run("cmake", "--build", tree, "-j", jobs)
else:
    run("make", "-C", directory, "-f", core["makefile"], "platform=unix", f"-j{jobs}",
        *core.get("makeArgs", []))
engine = directory / core["library"]
if not engine.exists():
    found = sorted(source.rglob(core["library"]))
    if not found:
        sys.exit(f"{name}: {core['library']} was not built")
    engine = found[0]

identifier = "org.openemu.libretro.NAME".replace("NAME", name)
bundle = destination / identifier
bundle.mkdir(parents=True, exist_ok=True)
shutil.copyfile(engine, bundle / core["library"])
run("strip", "--strip-unneeded", bundle / core["library"])

prefixes = ("LICENSE", "COPYING", "LICENCE")
licenses = sorted(p for p in source.iterdir() if p.is_file() and p.name.upper().startswith(prefixes))
if not licenses:
    # Some keep it one level down (Handy: lynx/license.txt, Stella: stella/license.txt).
    licenses = sorted(p for p in source.glob("*/*") if p.is_file() and p.name.upper().startswith(prefixes))
licenses += sorted(p for p in source.glob("docs/*") if p.name.upper().startswith(("LICENSE", "COPYING")))
if not licenses:
    sys.exit(f"{name}: no license file found upstream")
for index, path in enumerate(licenses):
    shutil.copyfile(path, bundle / f"LICENSE.{name}{'' if index == 0 else '.' + str(index)}")
for item in core.get("vendor", []):
    found = sorted(p for p in (source / "vendor" / item["name"]).iterdir()
                   if p.is_file() and p.name.upper().startswith(prefixes + ("COPYRIGHT",)))
    for index, path in enumerate(found):
        shutil.copyfile(path, bundle / f"LICENSE.{name}.{item['name']}{'' if index == 0 else '.' + str(index)}")
shutil.copyfile(support / "LICENSE", bundle / "LICENSE")

if core.get("assets"):
    # Support files the engine reads from the system folder (see the bridge).
    target = bundle / "system" / core["systemFolder"]
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(source / core["assets"], target, ignore=shutil.ignore_patterns("debugger"))

replaced = []
for item in catalog.get("systemFileReplacements", []):
    if item["core"] != name:
        continue
    # A free replacement for a system file, assembled from its pinned source; an
    # installed real file always wins.
    tool_dir = pathlib.Path.cwd() / "tools" / item["assembler"]
    tool = tool_dir / item["assembler"]
    run(os.environ.get("CC", "cc"), "-O2", "-o", tool, tool_dir / f"{item['assembler']}.c")
    tree = pathlib.Path.cwd() / "replacements" / item["name"]
    output = bundle / "system" / item["fileName"]
    output.parent.mkdir(parents=True, exist_ok=True)
    run(tool, item["source"], output, cwd=tree)
    shutil.copyfile(tree / "LICENSE", bundle / f"LICENSE.{item['name']}")
    replaced.append(f"{item['displayName']} (system/{item['fileName']}, {item['license']}): "
                    f"https://github.com/{item['repository']}/tree/{item['commit']}\n")

(bundle / "SOURCE.txt").write_text(
    f"{core['displayName']}\nhttps://github.com/{core['repository']}/tree/{core['commit']}\n"
    f"License: {core['license']}\nBridge: OpenLator libretro bridge (BSD-3-Clause)\n"
    + "".join(f"Vendored: https://github.com/{item['repository']}/tree/{item['commit']}\n"
              for item in core.get("vendor", []))
    + "".join(replaced))
(bundle / "core.json").write_text(json.dumps({
    "id": identifier, "displayName": core["displayName"], "version": core["commit"][:12],
    "abiVersion": 1, "library": "openemu_libretro_core.so", "supportedSystemIDs": core["systems"],
    "license": f"BSD-3-Clause AND {core['license']}", "projectURL": f"https://github.com/{core['repository']}",
    **({"systemFiles": core["systemFiles"]} if core.get("systemFiles") else {}),
    **({"systemFileNames": core["systemFileNames"]} if core.get("systemFileNames") else {})},
    indent=2) + "\n")
for path in bundle.rglob("*"):
    path.chmod(0o755 if path.is_dir() else 0o644)
print(f"{identifier}: installed in {bundle}")
