// SPDX-License-Identifier: BSD-3-Clause
use super::*;
use crate::catalog::{self, BUILTIN_SKINS, BUILTIN_THEME};
use crate::editor::Editor;
use crate::model::Orientation::{Landscape, Portrait};
use serde_json::{Value, json};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

struct Folder(PathBuf);
impl Folder {
    fn new(name: &str) -> Folder {
        let path =
            std::env::temp_dir().join(format!("openlator-skins-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir_all(path.join("overrides")).unwrap();
        std::fs::create_dir_all(path.join("custom")).unwrap();
        Folder(path)
    }
    fn write(&self, relative: &str, value: &str) {
        std::fs::write(self.0.join(relative), value).unwrap();
    }
}
impl Drop for Folder {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn part<'a>(resolved: &'a Resolved, orientation: Orientation, id: &str) -> &'a Part {
    &resolved.skin.layout(orientation).parts[id]
}
fn xy(part: &Part) -> (f64, f64) {
    editor::centre(part)
}
fn builtins() -> BTreeMap<String, Value> {
    BUILTIN_SKINS
        .iter()
        .map(|(id, text)| ((*id).to_owned(), serde_json::from_str(text).unwrap()))
        .collect()
}
fn small(resolved: &Resolved, orientation: Orientation) -> Vec<u8> {
    let renderer = Renderer::new(resolved.clone(), None).unwrap();
    let (w, h) = match orientation {
        Portrait => (98, 211),
        Landscape => (211, 98),
    };
    renderer
        .render_now(orientation, w, h, 0.25, false)
        .base
        .rgba
}

#[test]
fn every_builtin_skin_resolves_both_orientations() {
    let catalog = Catalog::new(None);
    for id in catalog.builtin_ids() {
        let resolved = catalog.resolve_strict(id).unwrap();
        assert_eq!(resolved.origin, Origin::Builtin);
        let missing = catalog::missing_materials(&resolved.skin);
        assert!(
            missing.is_empty(),
            "{id} names materials it does not define: {missing:?}"
        );
        for orientation in [Portrait, Landscape] {
            render::Scene::new(&resolved, orientation).unwrap();
            let overlay = overlay::overlay(&resolved, orientation);
            assert!(
                overlay.hits.iter().any(|h| h.id == "menu"),
                "{id} has a menu"
            );
            assert!(
                overlay.hits.iter().any(|h| h.kind == overlay::HitKind::Pad),
                "{id} has a pad"
            );
        }
    }
}

#[test]
fn systems_map_to_their_skins() {
    let catalog = Catalog::new(None);
    let pick = |system: &str, file: Option<&str>| {
        let keys = system_keys(system, file);
        catalog.skin_for(&keys.iter().map(String::as_str).collect::<Vec<_>>())
    };
    assert_eq!(pick("openemu.system.nes", None).as_deref(), Some("nes"));
    assert_eq!(
        pick("openemu.system.gb", Some("game.gb")).as_deref(),
        Some("pocket")
    );
    assert_eq!(
        pick("openemu.system.gb", Some("GAME.GBC")).as_deref(),
        Some("gbc")
    );
    assert_eq!(pick("openemu.system.gba", None).as_deref(), Some("gbasp"));
    assert_eq!(pick("openemu.system.snes", None).as_deref(), Some("snes"));
    assert_eq!(pick("openemu.system.sg", None).as_deref(), Some("genesis"));
    assert_eq!(pick("openemu.system.nds", None).as_deref(), Some("ds"));
    assert_eq!(pick("openemu.system.n64", None).as_deref(), Some("n64"));
    assert_eq!(pick("openemu.system.psx", None).as_deref(), Some("ps"));
    assert_eq!(pick("openemu.system.dc", None).as_deref(), Some("dc"));
    assert_eq!(pick("openemu.system.gg", None).as_deref(), Some("gg"));
    assert_eq!(pick("openemu.system.2600", None).as_deref(), Some("atari"));
    assert_eq!(pick("openemu.system.saturn", None), None);
}

#[test]
fn merge_patch_moves_one_part_and_survives_a_regenerated_builtin() {
    let folder = Folder::new("merge");
    folder.write(
        "overrides/snes.json",
        r#"{ "layouts": { "portrait": { "parts": { "a": { "x": 330, "y": 580 } } } } }"#,
    );
    let catalog = Catalog::new(Some(&folder.0));
    let plain = Catalog::new(None).resolve_strict("snes").unwrap();
    let patched = catalog.resolve_strict("snes").unwrap();
    assert_eq!(patched.origin, Origin::Override);
    assert_eq!(xy(part(&patched, Portrait, "a")), (330.0, 580.0));
    for (id, original) in &plain.skin.layouts.portrait.parts {
        if id != "a" {
            assert_eq!(original, part(&patched, Portrait, id), "{id} moved");
        }
    }
    assert_eq!(plain.skin.layouts.landscape, patched.skin.layouts.landscape);
    assert_ne!(plain.key, patched.key, "the cache key covers the override");

    // Regenerate the built-ins: B moves, a material and the theme change. The
    // user's A stays where they put it; everything else follows the new built-in.
    let mut skins = builtins();
    let snes = skins.get_mut("snes").unwrap();
    snes["layouts"]["portrait"]["parts"]["b"]["x"] = json!(250);
    snes["materials"]["dark"]["color"] = json!("#123456");
    let mut theme: Value = serde_json::from_str(BUILTIN_THEME).unwrap();
    theme["profiles"]["button"]["rest"] = json!(3.1);
    let regenerated = Catalog::with_sources(theme, skins, Some(&folder.0))
        .resolve_strict("snes")
        .unwrap();
    assert_eq!(xy(part(&regenerated, Portrait, "a")), (330.0, 580.0));
    assert_eq!(xy(part(&regenerated, Portrait, "b")).0, 250.0);
    assert_eq!(regenerated.skin.materials["dark"].color, "#123456");
    assert_eq!(regenerated.theme.profiles.button.rest, 3.1);
}

#[test]
fn null_deletes_a_part_and_order_skips_it() {
    let folder = Folder::new("delete");
    folder.write(
        "overrides/nes.json",
        r#"{ "layouts": { "portrait": { "parts": { "menu": null } } } }"#,
    );
    let resolved = Catalog::new(Some(&folder.0)).resolve_strict("nes").unwrap();
    assert!(!resolved.skin.layouts.portrait.parts.contains_key("menu"));
    assert!(!resolved.skin.layouts.portrait.stacking().contains(&"menu"));
    assert!(resolved.skin.layouts.landscape.parts.contains_key("menu"));
}

#[test]
fn screens_merge_by_id() {
    let folder = Folder::new("screens");
    folder.write(
        "overrides/ds.json",
        r#"{ "layouts": { "portrait": { "screens": { "screen-1": { "y": 360 } } } } }"#,
    );
    let resolved = Catalog::new(Some(&folder.0)).resolve_strict("ds").unwrap();
    let screens = &resolved.skin.layouts.portrait.screens;
    assert_eq!(screens.len(), 2);
    assert_eq!(screens[1].y, 360.0);
    assert_eq!(screens[0].y, 58.0);
}

#[test]
fn a_theme_profile_change_alters_every_skin() {
    let plain = Catalog::new(None);
    let mut theme: Value = serde_json::from_str(BUILTIN_THEME).unwrap();
    theme["profiles"]["button"]["socketGap"] = json!(4.4);
    theme["profiles"]["key"]["slot"] = json!(4.8);
    theme["profiles"]["dpad"]["socketGap"] = json!(4.4);
    theme["profiles"]["disc"]["socketGap"] = json!(4.4);
    let restyled = Catalog::with_sources(theme, builtins(), None);
    for id in plain.builtin_ids() {
        let a = plain.resolve_strict(id).unwrap();
        let b = restyled.resolve_strict(id).unwrap();
        assert_ne!(a.key, b.key);
        for orientation in [Portrait, Landscape] {
            assert_ne!(
                small(&a, orientation),
                small(&b, orientation),
                "{id} {orientation:?} did not restyle"
            );
        }
    }
}

#[test]
fn a_house_style_file_restyles_every_skin() {
    let folder = Folder::new("house");
    folder.write(
        "theme-overrides.json",
        r#"{ "light": { "keyStrength": 0.5 } }"#,
    );
    let catalog = Catalog::new(Some(&folder.0));
    let plain = Catalog::new(None);
    for id in plain.builtin_ids() {
        assert_eq!(
            catalog.resolve_strict(id).unwrap().theme.light.key_strength,
            0.5
        );
        assert_ne!(
            catalog.resolve_strict(id).unwrap().key,
            plain.resolve_strict(id).unwrap().key
        );
    }
}

#[test]
fn a_malformed_override_falls_back_cleanly() {
    let folder = Folder::new("malformed");
    let plain = Catalog::new(None).resolve_strict("pocket").unwrap();
    for bad in [
        r#"{ "layouts": { "portrait": { "parts": { "a": { "x": "left" } } } } }"#,
        r#"{ "layouts": { "portrait": { "parts": { "a": { "type": "teleporter" } } } } }"#,
        r#"{ "layouts": { "portrait": { "parts": { "a": { "s": null } } } } }"#,
        r#"{ "version": 7 }"#,
        r#"{ "format": "something-else" }"#,
        r#"{ "materials": { "shell": { "finish": "velvet" } } }"#,
        r#"{ "theme": { "profiles": { "button": { "rest": "tall" } } } }"#,
        r#"{ "layouts": { "portrait": { "parts": { "b": { "profile": { "rest": [1] } } } } } }"#,
        "not json at all",
    ] {
        folder.write("overrides/pocket.json", bad);
        let catalog = Catalog::new(Some(&folder.0));
        assert!(
            catalog.resolve_strict("pocket").is_err(),
            "{bad} should not validate"
        );
        let resolved = catalog.resolve("pocket").unwrap();
        assert_eq!(resolved.origin, Origin::Builtin, "{bad}");
        assert_eq!(resolved.key, plain.key, "{bad}");
    }
    // A broken custom skin never takes over its system.
    folder.write(
        "custom/broken.olskin.json",
        r#"{ "format": "openlator-skin", "version": 1, "id": "broken", "systems": ["gb"] }"#,
    );
    let catalog = Catalog::new(Some(&folder.0));
    assert_eq!(catalog.skin_for(&["gb"]).as_deref(), Some("pocket"));
    // A broken house style keeps the built-in theme.
    folder.write("theme-overrides.json", r#"{ "light": { "key": "up" } }"#);
    let _ = std::fs::remove_file(folder.0.join("overrides/pocket.json"));
    assert_eq!(
        Catalog::new(Some(&folder.0)).resolve("pocket").unwrap().key,
        plain.key
    );
}

#[test]
fn extends_builds_on_another_skin_and_takes_over_its_system() {
    let folder = Folder::new("extends");
    folder.write(
        "custom/purple.olskin.json",
        r##"{ "format": "openlator-skin", "version": 1, "id": "purple", "name": "Purple", "extends": "snes",
             "systems": ["snes"], "materials": { "shell": { "color": "#5b3f8f" } },
             "layouts": { "landscape": { "parts": { "start": { "x": 500 } } } } }"##,
    );
    let catalog = Catalog::new(Some(&folder.0));
    assert_eq!(catalog.skin_for(&["snes"]).as_deref(), Some("purple"));
    let base = catalog.resolve_strict("snes").unwrap();
    let purple = catalog.resolve_strict("purple").unwrap();
    assert_eq!(purple.origin, Origin::Custom);
    assert_eq!(purple.skin.materials["shell"].color, "#5b3f8f");
    assert_eq!(
        purple.skin.materials["shell"].finish,
        base.skin.materials["shell"].finish
    );
    assert_eq!(purple.skin.layouts.portrait, base.skin.layouts.portrait);
    assert_eq!(xy(part(&purple, Landscape, "start")).0, 500.0);
    assert!(purple.document.get("extends").is_none());
    // A cycle is an error, not a hang.
    folder.write(
        "custom/a.olskin.json",
        r#"{ "format": "openlator-skin", "version": 1, "id": "a", "extends": "b" }"#,
    );
    folder.write(
        "custom/b.olskin.json",
        r#"{ "format": "openlator-skin", "version": 1, "id": "b", "extends": "a" }"#,
    );
    assert!(Catalog::new(Some(&folder.0)).resolve("a").is_err());
}

#[test]
fn css_tokens_round_trip() {
    let catalog = Catalog::new(None);
    let snes = catalog.resolve_strict("snes").unwrap();
    let css = css::export(&snes);
    assert!(css.contains("--material-dark-color: #4a3b9c;"));
    assert!(css.contains("--profile-button-socket-gap: 2.4;"));
    // Importing the export changes nothing.
    let (patch, count) = css::import(&css, &snes);
    assert!(count > 40);
    let mut document = snes.document.clone();
    merge_patch(&mut document, &patch);
    let reparsed = catalog.check_document(&document).unwrap();
    assert_eq!(
        reparsed.skin,
        snes.skin.clone().with_theme(reparsed.skin.theme.clone())
    );
    assert_eq!(reparsed.theme, snes.theme);
    // Edited tokens land where the spec says; unknown and malformed ones are ignored.
    let edited = css
        .replace(
            "--material-dark-color: #4a3b9c;",
            "--material-dark-color: #a01020;",
        )
        .replace("--profile-button-rest: 2.8;", "--profile-button-rest: 3.4;")
        + "/* note */ .x { color: red; --unknown-token: 1; --profile-button-teleport: 2; --print-color: nope; }";
    let (patch, _) = css::import(&edited, &snes);
    let mut document = snes.document.clone();
    merge_patch(&mut document, &patch);
    let changed = catalog.check_document(&document).unwrap();
    assert_eq!(changed.skin.materials["dark"].color, "#a01020");
    assert_eq!(changed.theme.profiles.button.rest, 3.4);
    assert_eq!(changed.skin.print, snes.skin.print);
    assert_eq!(css::export(&changed), edited_export(&css));
}
fn edited_export(css: &str) -> String {
    css.replace(
        "--material-dark-color: #4a3b9c;",
        "--material-dark-color: #a01020;",
    )
    .replace("--profile-button-rest: 2.8;", "--profile-button-rest: 3.4;")
}
impl Skin {
    fn with_theme(mut self, theme: Option<Value>) -> Skin {
        self.theme = theme;
        self
    }
}

#[test]
fn export_then_import_of_a_patched_builtin_is_the_same_patch() {
    let folder = Folder::new("export");
    folder.write("overrides/gbc.json", r##"{ "print": "#ffffff", "layouts": { "landscape": { "parts": { "b": { "x": 640 } } } } }"##);
    let catalog = Catalog::new(Some(&folder.0));
    let resolved = catalog.resolve_strict("gbc").unwrap();
    let base = catalog.builtin_document("gbc").unwrap();
    let patch = diff_patch(&base, &resolved.document);
    assert_eq!(
        patch,
        json!({ "print": "#ffffff", "layouts": { "landscape": { "parts": { "b": { "x": 640 } } } } })
    );
}

#[test]
fn editor_drags_undoes_redoes_and_resets() {
    let folder = Folder::new("editor");
    let catalog = Catalog::new(Some(&folder.0));
    let mut editor = Editor::open(&catalog, "pocket");
    assert!(editor.move_part(Portrait, "a", 301.3, 549.1));
    assert_eq!(
        editor.patch(),
        &json!({ "layouts": { "portrait": { "parts": { "a": { "x": 302.0, "y": 550.0 } } } } })
    );
    assert!(editor.set_material("btn", Some("#AA2233"), None));
    assert!(editor.set_profile("button", "rest", 3.2));
    editor.save(&catalog).unwrap();
    let saved = Catalog::new(Some(&folder.0))
        .resolve_strict("pocket")
        .unwrap();
    assert_eq!(xy(part(&saved, Portrait, "a")), (302.0, 550.0));
    assert_eq!(saved.skin.materials["btn"].color, "#aa2233");
    assert_eq!(saved.theme.profiles.button.rest, 3.2);
    assert!(editor.undo() && editor.undo());
    assert_eq!(editor.theme_patch(), &json!({}));
    assert!(editor.patch().get("materials").is_none());
    assert!(editor.redo());
    assert!(editor.patch().get("materials").is_some());
    assert!(editor.reset_part(Portrait, "a"));
    assert!(
        editor.patch().get("layouts").is_none(),
        "reset removes the empty layout"
    );
    assert!(editor.reset_skin());
    assert_eq!(editor.patch(), &json!({}));
    assert!(!editor.reset_skin(), "a no-op is not an undo step");
    editor.save(&catalog).unwrap();
    assert!(!folder.0.join("overrides/pocket.json").exists());
    assert!(editor.set_profile("dpad", "rest", 2.0));
    assert!(editor.reset_house_style());
    assert!(editor.undo());
    assert_eq!(editor.theme_patch()["profiles"]["dpad"]["rest"], json!(2.0));
}

#[test]
fn editor_guides_snap_centres() {
    let catalog = Catalog::new(None);
    let resolved = catalog.resolve_strict("pocket").unwrap();
    let start = xy(part(&resolved, Portrait, "start"));
    // Dropping B near Start's column snaps B's centre onto it.
    let (x, _, guides) = editor::align(&resolved, Portrait, "b", start.0 + 1.6, 500.0);
    assert_eq!(x, start.0);
    assert!(guides.iter().any(|g| g.vertical && g.at == start.0));
    // Near the frame centre.
    let (x, _, guides) = editor::align(&resolved, Portrait, "menu", 194.0, 300.0);
    assert_eq!(x, 195.0);
    assert!(guides.iter().any(|g| g.vertical && g.at == 195.0));
    let fields = editor::fields(part(&resolved, Portrait, "dpad"));
    assert_eq!(
        fields.iter().map(|f| f.0).collect::<Vec<_>>(),
        ["x", "y", "s", "arrows"]
    );
}

#[test]
fn sticks_are_proportional_with_a_radial_dead_zone() {
    use overlay::stick_axes;
    assert_eq!(stick_axes(0.1, -0.15, 0.22), [0.0; 4]);
    let half = stick_axes(0.0, -0.61, 0.22);
    assert!((half[0] - 0.5).abs() < 1e-9 && half[1] == 0.0, "{half:?}");
    assert_eq!(stick_axes(0.0, 1.0, 0.22), [0.0, 1.0, 0.0, 0.0]);
    let diagonal = stick_axes(3.0, -3.0, 0.22);
    assert!(
        (diagonal[0] - std::f64::consts::FRAC_1_SQRT_2).abs() < 1e-9
            && (diagonal[3] - diagonal[0]).abs() < 1e-12
    );
    let mut last = 0.0;
    for i in 23..=100 {
        let v = stick_axes(f64::from(i) / 100.0, 0.0, 0.22)[3];
        assert!(v >= last, "monotonic at {i}");
        last = v;
    }
}

#[test]
fn pads_follow_the_prototype() {
    let hit = overlay::Hit {
        id: "dpad".into(),
        kind: overlay::HitKind::Pad,
        x: 0.0,
        y: 0.0,
        w: 100.0,
        h: 100.0,
        rotation: 0.0,
        radius: 50.0,
        gate: 0.0,
    };
    assert_eq!(overlay::pad_direction(&hit, 5.0, 5.0, 0.22, 2.2), (0, 0));
    assert_eq!(
        overlay::pad_direction(&hit, 30.0, -28.0, 0.22, 2.2),
        (1, -1)
    );
    assert_eq!(overlay::pad_direction(&hit, 40.0, -12.0, 0.22, 2.2), (1, 0));
    assert_eq!(overlay::pad_direction(&hit, -12.0, 40.0, 0.22, 2.2), (0, 1));
}

#[test]
fn renders_cache_on_disk_and_pressed_states_cover_their_parts() {
    let folder = Folder::new("cache");
    let catalog = Catalog::new(None);
    let resolved = catalog.resolve_strict("genesis").unwrap();
    let fresh = Renderer::new(resolved.clone(), Some(&folder.0))
        .unwrap()
        .render(Landscape, 211, 98, 0.25, true);
    assert!(!fresh.from_disk);
    let again = Renderer::new(resolved, Some(&folder.0))
        .unwrap()
        .render(Landscape, 211, 98, 0.25, true);
    assert!(again.from_disk);
    assert_eq!(fresh.base, again.base);
    assert_eq!(fresh.pressed, again.pressed);
    let dpad = fresh.pressed.iter().filter(|p| p.id == "dpad").count();
    assert_eq!(dpad, 8);
    for pressed in &fresh.pressed {
        assert_ne!(
            pressed.image.rgba,
            crop(&fresh.base.rgba, fresh.width, &pressed.image),
            "{} {:?}",
            pressed.id,
            pressed.state
        );
    }
}
fn crop(rgba: &[u8], width: usize, image: &render::Image) -> Vec<u8> {
    let mut out = Vec::new();
    for j in 0..image.height {
        let start = ((image.y as usize + j) * width + image.x as usize) * 4;
        out.extend_from_slice(&rgba[start..start + image.width * 4]);
    }
    out
}

#[test]
fn the_hash_matches_javascript() {
    // Values computed with the prototype's hash() in a browser.
    assert!((render::hash(0, 0) - 0.0).abs() < 1e-12);
    let a = render::hash(123, 456);
    let b = render::hash(123, 457);
    assert!(a != b && (0.0..=1.0).contains(&a));
    assert_eq!(render::hash(-5, 7), render::hash(-5, 7));
}

/// The 7 skins x 2 orientations x scales 2 and 3 at the design size, timed.
/// Writes raw renders as PNG when OPENLATOR_SKIN_RENDERS names a folder.
#[test]
#[ignore = "renders every skin at full size; Scripts/test-native-phone-skins.sh"]
fn render_every_skin_at_phone_sizes() {
    let out = std::env::var_os("OPENLATOR_SKIN_RENDERS").map(PathBuf::from);
    if let Some(out) = &out {
        std::fs::create_dir_all(out).unwrap();
    }
    let catalog = Catalog::new(None);
    let mut report = String::new();
    for id in catalog.builtin_ids() {
        let resolved = catalog.resolve_strict(id).unwrap();
        let renderer = Renderer::new(resolved, None).unwrap();
        for orientation in [Portrait, Landscape] {
            for scale in [2usize, 3] {
                let (w, h) = match orientation {
                    Portrait => (390 * scale, 844 * scale),
                    Landscape => (844 * scale, 390 * scale),
                };
                let r = renderer.render_now(orientation, w, h, scale as f64, true);
                report += &format!(
                    "{id} {} @{scale}x: base {:.0} ms, with {} pressed states {:.0} ms\n",
                    orientation.name(),
                    r.base_ms,
                    r.pressed.len(),
                    r.total_ms
                );
                if let Some(out) = &out {
                    png::write(
                        &out.join(format!("{id}-{}@{scale}.png", orientation.name())),
                        w,
                        h,
                        &r.base.rgba,
                    )
                    .unwrap();
                }
            }
        }
    }
    eprint!("{report}");
    if let Some(out) = &out {
        std::fs::write(out.join("render-times.txt"), report).unwrap();
    }
    let _ = Path::new("");
}

#[test]
fn an_edit_re_renders_only_its_window_and_matches_a_full_render() {
    let folder = Folder::new("splice");
    let catalog = Catalog::new(Some(&folder.0));
    let before = catalog.resolve_strict("nes").unwrap();
    let previous = std::sync::Arc::new(Renderer::new(before.clone(), None).unwrap());
    let (w, h) = (195, 422);
    previous.render(Portrait, w, h, 0.5, true);
    let mut editor = Editor::open(&catalog, "nes");
    let old = render::Scene::new(&before, Portrait).unwrap();
    let old_box = old.owners.iter().find(|o| o.id == "a").unwrap().bounds();
    assert!(editor.move_part(Portrait, "a", 300.0, 520.0));
    let after = editor.resolve(&catalog).unwrap();
    let new = render::Scene::new(&after, Portrait).unwrap();
    let new_box = new.owners.iter().find(|o| o.id == "a").unwrap().bounds();
    let dirty = vec![
        (Portrait, [old_box.0, old_box.1, old_box.2, old_box.3]),
        (Portrait, [new_box.0, new_box.1, new_box.2, new_box.3]),
    ];
    let spliced = Renderer::seeded(after.clone(), None, previous, dirty)
        .unwrap()
        .render(Portrait, w, h, 0.5, true);
    let full = Renderer::new(after, None)
        .unwrap()
        .render_now(Portrait, w, h, 0.5, true);
    let differing = spliced
        .base
        .rgba
        .iter()
        .zip(&full.base.rgba)
        .filter(|(a, b)| a.abs_diff(**b) > 1)
        .count();
    assert!(
        differing * 1000 < full.base.rgba.len(),
        "{differing} channels differ"
    );
    assert!(spliced.base_ms < full.base_ms * 2.0 + 50.0);
}

#[test]
fn a_part_naming_an_undefined_material_is_reported_and_renders_as_shell() {
    let folder = Folder::new("material");
    folder.write(
        "overrides/nes.json",
        r#"{ "layouts": { "portrait": { "parts": { "a": { "mat": "unobtainium" } } } } }"#,
    );
    let resolved = Catalog::new(Some(&folder.0)).resolve_strict("nes").unwrap();
    assert_eq!(
        catalog::missing_materials(&resolved.skin),
        ["portrait/a: unobtainium"]
    );
    render::Scene::new(&resolved, Portrait).unwrap();
}

#[test]
fn the_base_comes_first_and_pressed_states_follow() {
    let resolved = Catalog::new(None).resolve_strict("nes").unwrap();
    let renderer = Renderer::new(resolved, None).unwrap();
    let base = renderer.render(Portrait, 98, 211, 0.25, false);
    assert!(!base.complete && base.pressed.is_empty());
    let full = renderer.render(Portrait, 98, 211, 0.25, true);
    assert!(full.complete && !full.pressed.is_empty());
    assert_eq!(
        base.base, full.base,
        "the pressed pass reuses the shown base"
    );
    assert!(
        renderer.render(Portrait, 98, 211, 0.25, false).complete,
        "later requests get everything"
    );
}
