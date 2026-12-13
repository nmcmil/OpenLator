#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Every glyph the app names must resolve without depending on a newer kit.

  check-icons.py KIT_ICON_DIR [KIT_ICON_DIR...]

Collects the icon names the native UI passes to LumaUI and GTK (string literals
in icon arguments, icon tables and glyph defines) and checks each one: an app
glyph ("openemu-*") must be in Native/LinuxPlatform/icons; a shared name ("power",
or "lumaui-power-symbolic") must be in every kit directory given, as
lumaui-<name>-symbolic.svg. Pass the oldest supported kit (luma.130) and any newer
one at hand; a name missing from one of them is a failure.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCES = sorted((ROOT / "Native/LinuxPlatform").glob("*.c"))
BUNDLE = ROOT / "Native/LinuxPlatform/icons"
NAME = re.compile(r'"([a-z0-9]+(?:-[a-z0-9]+)*)"')
# Calls whose first string argument (or the one after a label) is an icon name.
ICON_CALL = re.compile(
    r"(luma_ui_icon_new|luma_icon_button_new|luma_bar_item_new_action|luma_bar_item_new_context|"
    r"oe_icon_button|gtk_image_new_from_icon_name|gtk_button_new_from_icon_name|"
    r"luma_title_island_set_lead_icon|oe_linux_ui_build_section_empty|oe_player_bar_notice)\s*\(([^;]*)")
SECOND = re.compile(r"(luma_bar_panel_add_row|luma_bar_tiles_add)\s*\(\s*[^,]+,\s*(\"[^\"]*\"|[a-z_]+\[[a-z]+\]\.icon)")
THIRD = re.compile(r"(luma_floating_menu_add_item)\s*\(\s*[^,]+,\s*[^,]+,\s*(\"[^\"]*\")")
FOURTH = re.compile(r"luma_mode_switch_add\s*\(\s*[^,]+,\s*[^,]+,\s*[^,]+,\s*(\"[^\"]*\")")
TABLE = re.compile(r"\bicons?\s*(?:\[\s*\])?\s*=\s*\{([^}]*)\}")
# Row tables whose rows start with an icon and then words ({"square-pen","Edit Layout",...}).
ROW = re.compile(r'\{\s*"([a-z0-9]+(?:-[a-z0-9]+)*)"\s*,\s*"[A-Z]')
ASSIGN = re.compile(r"\bicon\s*=\s*\"([^\"]+)\"")
DEFINE = re.compile(r"#define\s+OE_\w*GLYPH\s+\"([^\"]+)\"")
RETURN = re.compile(r"oe_view_icon\(const char \*key\)\s*\{[^}]*\}", re.S)


def names():
    found = {}
    for source in SOURCES:
        text = source.read_text()
        def add(name, where):
            found.setdefault(name, f"{source.name}:{text.count(chr(10), 0, where) + 1}")
        for match in ICON_CALL.finditer(text):
            first = NAME.match(match.group(2).strip())
            if first:
                add(first.group(1), match.start())
        for pattern in (SECOND, THIRD, FOURTH):
            for match in pattern.finditer(text):
                literal = NAME.fullmatch(match.groups()[-1])
                if literal:
                    add(literal.group(1), match.start())
        for match in TABLE.finditer(text):
            for literal in NAME.finditer(match.group(1)):
                add(literal.group(1), match.start())
        for match in ROW.finditer(text):
            add(match.group(1), match.start())
        for pattern in (ASSIGN, DEFINE):
            for match in pattern.finditer(text):
                add(match.group(1), match.start())
        for match in RETURN.finditer(text):
            # The returned glyphs only (after "?" or ":"), not the keys compared.
            for literal in re.finditer(r'[?:]\s*"([a-z0-9-]+)"', match.group(0)):
                add(literal.group(1), match.start())
    return found


def main():
    kits = [pathlib.Path(path) for path in sys.argv[1:]]
    if not kits or not all(kit.is_dir() for kit in kits):
        sys.exit(__doc__)
    missing = []
    found = names()
    for name, where in sorted(found.items()):
        if name.startswith("openemu-"):
            if not (BUNDLE / f"{name}.svg").is_file():
                missing.append(f"{name} ({where}): not in the app's icons")
            continue
        file = name if name.startswith("lumaui-") else f"lumaui-{name}-symbolic"
        for kit in kits:
            if not (kit / f"{file}.svg").is_file():
                missing.append(f"{name} ({where}): not in {kit}")
    if missing:
        print("icons that would not resolve:", *missing, sep="\n  ")
        sys.exit(1)
    print(f"icons: {len(found)} names resolve in the app bundle or every kit given ({len(kits)})")


if __name__ == "__main__":
    main()
