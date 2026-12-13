#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Fetch every pinned core in Packaging/libretro-cores.json (with its git submodules) as
a source tarball into the core cache, recording SHA-256s in the cache's lock file.
Submodules are followed recursively; a core's "excludeSubmodules" names ones (at any depth,
relative to the core's top folder) its libretro build does not use.
Network and the GitHub CLI are needed; run on the host, not in the offline builder.

    python3 Scripts/fetch-libretro-cores.py CACHE_DIR
"""
import hashlib, io, json, pathlib, subprocess, sys, tarfile, urllib.request, configparser

root = pathlib.Path(__file__).resolve().parent.parent
cache = pathlib.Path(sys.argv[1])
cache.mkdir(parents=True, exist_ok=True)
catalog = json.loads((root / "Packaging/libretro-cores.json").read_text())["cores"]

def download(repository, commit):
    with urllib.request.urlopen(f"https://codeload.github.com/{repository}/tar.gz/{commit}", timeout=120) as reply:
        return reply.read()

def gh(path):
    return json.loads(subprocess.check_output(["gh", "api", path], text=True))

def add_repository(bundle, repository, commit, prefix, excluded, depth=0):
    """Add a repository at commit under prefix, then its submodules (recursively)."""
    archive = tarfile.open(fileobj=io.BytesIO(download(repository, commit)))
    members = archive.getmembers()
    top = members[0].name.split("/")[0]
    gitmodules = None
    for member in members:
        relative = member.name[len(top):].lstrip("/")
        if relative == ".gitmodules":
            gitmodules = archive.extractfile(member).read().decode()
        member.name = prefix + ("/" + relative if relative else "")
        bundle.addfile(member, archive.extractfile(member) if member.isfile() else None)
    if gitmodules is None:
        return
    parser = configparser.ConfigParser()
    parser.read_string(gitmodules)
    for section in parser.sections():
        path, url = parser[section]["path"], parser[section]["url"]
        # Excluded paths are relative to the core's top folder, at any depth.
        relative = "/".join(prefix.split("/")[1:] + [path])
        if relative in excluded:
            continue
        if "github.com" not in url:
            sys.exit(f"{repository}: submodule {path} is not on GitHub ({url}); exclude it or vendor it")
        # .gitmodules can list paths the commit no longer has; git ignores those too.
        try:
            entry = gh(f"repos/{repository}/contents/{path}?ref={commit}")
        except subprocess.CalledProcessError:
            print(f"  {prefix}/{path}: not in this commit, skipped")
            continue
        if not isinstance(entry, dict) or entry.get("type") != "submodule":
            print(f"  {prefix}/{path}: not a submodule in this commit, skipped")
            continue
        sub_repo = url.rstrip("/").removesuffix(".git").split("github.com")[-1].lstrip("/:")
        add_repository(bundle, sub_repo, entry["sha"], f"{prefix}/{path}", excluded, depth + 1)
        print(f"  {prefix}/{path} @ {entry['sha'][:12]}")

lock = {}
for core in catalog:
    target = cache / f"{core['name']}-{core['commit'][:12]}.tar.gz"
    if not target.exists():
        output = io.BytesIO()
        with tarfile.open(fileobj=output, mode="w:gz") as bundle:
            add_repository(bundle, core["repository"], core["commit"], core["name"],
                           set(core.get("excludeSubmodules", [])))
            # A cmake core's FetchContent dependencies, built offline from vendor/NAME.
            for item in core.get("vendor", []):
                add_repository(bundle, item["repository"], item["commit"],
                               f"{core['name']}/vendor/{item['name']}", set())
        target.write_bytes(output.getvalue())
    lock[core["name"]] = {"archive": target.name, "sha256": hashlib.sha256(target.read_bytes()).hexdigest()}
    print(core["name"], lock[core["name"]]["sha256"][:16])
# Build tools the offline image lacks, pinned by URL and SHA-256 in the catalog.
full = json.loads((root / "Packaging/libretro-cores.json").read_text())
for tool in full.get("tools", []) + full.get("systemFileReplacements", []):
    target = cache / tool.get("file", tool["url"].rsplit("/", 1)[-1])
    if not target.exists():
        with urllib.request.urlopen(tool["url"], timeout=120) as reply:
            data = reply.read()
        if hashlib.sha256(data).hexdigest() != tool["sha256"]:
            sys.exit(f"{tool['name']}: checksum mismatch")
        target.write_bytes(data)
    print(tool["name"], "verified")
(cache / "libretro-cores.lock.json").write_text(json.dumps(lock, indent=2) + "\n")
