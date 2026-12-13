// SPDX-License-Identifier: BSD-3-Clause
//! Console skins for the phone player: which skin a game gets, what each part
//! sends to the core, import/export, CSS tokens and the editor session.
use crate::domain::SystemDefinition;
use crate::native::EditorField;
use crate::native_skin::{Controls, SkinHandle};
use openlator_skins::editor::{self, Editor, Guide};
use openlator_skins::overlay::overlay;
use openlator_skins::render::{Grid, Scene};
use openlator_skins::{Catalog, Orientation, Origin, Renderer, Resolved, css, diff_patch};
use serde_json::Value;
use std::path::{Path, PathBuf};
use std::sync::Arc;

/// Control-name suffixes (lowercase) per part id, tried in order.
fn suffixes(system: &str, role: &str) -> &'static [&'static str] {
    let playstation = system == "openemu.system.psx";
    let atari = system == "openemu.system.2600";
    match role {
        "up" => &["buttonup", "dpadup"],
        "down" => &["buttondown", "dpaddown"],
        "left" => &["buttonleft", "dpadleft"],
        "right" => &["buttonright", "dpadright"],
        "a" if playstation => &["buttoncircle"],
        "b" if playstation => &["buttoncross"],
        "x" if playstation => &["buttontriangle"],
        "y" if playstation => &["buttonsquare"],
        "a" if atari => &["buttonfire1", "buttonfire"],
        "start" if atari => &["buttonreset"],
        "a" => &["buttona"],
        "b" => &["buttonb"],
        "c" => &["buttonc"],
        "x" => &["buttonx"],
        "y" => &["buttony"],
        "z" => &["buttonz"],
        "l" => &["buttonl1", "buttonl", "triggerleft", "analogl"],
        "r" => &["buttonr1", "buttonr", "triggerright", "analogr"],
        "l2" => &["buttonl2"],
        "r2" => &["buttonr2"],
        "cu" => &["buttoncup"],
        "cd" => &["buttoncdown"],
        "cl" => &["buttoncleft"],
        "cr" => &["buttoncright"],
        "start" => &["buttonstart"],
        "select" => &["buttonselect", "buttonmode"],
        _ => &[],
    }
}
/// Every logical control name a system has: its control list, then names only
/// its controller layout knows (some libretro systems list no controls).
pub fn control_names(system: &SystemDefinition) -> Vec<String> {
    let mut names: Vec<String> = system.controls.iter().map(|c| c.name.clone()).collect();
    if let Some(controller) = &system.controller {
        for name in controller.control_positions.keys() {
            if !names.contains(name) {
                names.push(name.clone());
            }
        }
    }
    names
}
fn find(names: &[String], system: &str, role: &str) -> Option<String> {
    suffixes(system, role).iter().find_map(|suffix| {
        names
            .iter()
            .find(|n| n.to_ascii_lowercase().ends_with(suffix))
            .cloned()
    })
}
fn stick(names: &[String], second: bool) -> Option<[Option<String>; 4]> {
    let prefixes: &[&str] = if second {
        &["rightanalog"]
    } else {
        &["leftanalog", "analog", "joystick"]
    };
    let pick = |direction: &str| {
        prefixes.iter().find_map(|p| {
            let suffix = format!("{p}{direction}");
            names
                .iter()
                .find(|n| {
                    let lower = n.to_ascii_lowercase();
                    lower.ends_with(&suffix) && (second || !lower.contains("rightanalog"))
                })
                .cloned()
        })
    };
    let found = [pick("up"), pick("down"), pick("left"), pick("right")];
    found.iter().any(Option::is_some).then_some(found)
}

/// What each interactive part sends. Sticks drive the core's analog axes and
/// fall back to the D-pad where it has none.
pub fn controls(system: &SystemDefinition, resolved: &Resolved) -> Controls {
    let names = control_names(system);
    let id = system.id.as_str();
    let pad = || ["up", "down", "left", "right"].map(|role| find(&names, id, role));
    let mut controls = Controls {
        dead_zone: resolved.theme.touch.dead_zone,
        ..Controls::default()
    };
    for layout in [
        &resolved.skin.layouts.portrait,
        &resolved.skin.layouts.landscape,
    ] {
        for (part_id, part) in &layout.parts {
            if !part.interactive() || part_id == "menu" {
                continue;
            }
            match part {
                openlator_skins::Part::Stick { .. } => {
                    // Proportional on the core's analog axes; eight-way on its D-pad otherwise.
                    let axes = match stick(&names, part_id == "stick2") {
                        Some(axes) => {
                            controls.analog.insert(part_id.clone());
                            axes
                        }
                        None => pad(),
                    };
                    controls.pads.insert(part_id.clone(), axes);
                }
                openlator_skins::Part::Dpad { .. } | openlator_skins::Part::Disc { .. } => {
                    controls.pads.insert(part_id.clone(), pad());
                }
                _ => {
                    if let Some(name) = find(&names, id, part_id) {
                        controls.buttons.insert(part_id.clone(), name);
                    }
                }
            }
        }
    }
    controls
}

fn shell(scene: &Scene) -> u32 {
    // A flat patch of shell well outside every part.
    let frame = scene.frame();
    let grid = Grid {
        density: 1.0,
        origin_x: frame[0] + 400.0,
        origin_y: -frame[1] / 2.0,
    };
    let image = scene.render(grid, 0, 0, 1, 1, &[]);
    (u32::from(image.rgba[0]) << 16) | (u32::from(image.rgba[1]) << 8) | u32::from(image.rgba[2])
}

/// A part an editor drop moved, and the design box its render covered before.
#[derive(Clone, Debug)]
pub struct Moved {
    pub orientation: Orientation,
    pub part: String,
    pub before: (f64, f64, f64, f64),
}

pub struct EditorSession {
    pub editor: Editor,
    pub landscape: bool,
    pub selected: Option<String>,
    pub guides: Vec<Guide>,
    pub system: Option<SystemDefinition>,
    renderer: Option<Arc<Renderer>>,
}

pub struct Skins {
    pub catalog: Catalog,
    cache: PathBuf,
    pub editor: Option<EditorSession>,
}

impl Skins {
    pub fn new(data: &Path, cache: &Path) -> Skins {
        Skins {
            catalog: Catalog::new(Some(&data.join("skins"))),
            cache: cache.join("skins"),
            editor: None,
        }
    }
    pub fn for_game(&self, system: &str, file: Option<&Path>) -> Option<String> {
        let name = file
            .and_then(|f| f.file_name())
            .map(|n| n.to_string_lossy().into_owned());
        let keys = openlator_skins::system_keys(system, name.as_deref());
        self.catalog
            .skin_for(&keys.iter().map(String::as_str).collect::<Vec<_>>())
    }
    fn handle(
        &self,
        resolved: Resolved,
        system: Option<&SystemDefinition>,
        renderer: Renderer,
    ) -> SkinHandle {
        let shells = [
            shell(renderer.scene(Orientation::Portrait)),
            shell(renderer.scene(Orientation::Landscape)),
        ];
        let overlays = [
            overlay(&resolved, Orientation::Portrait),
            overlay(&resolved, Orientation::Landscape),
        ];
        let controls = system.map(|s| controls(s, &resolved)).unwrap_or_default();
        SkinHandle {
            id: resolved.skin.id.clone(),
            name: resolved.skin.name.clone(),
            renderer: Arc::new(renderer),
            overlays,
            shells,
            controls,
        }
    }
    /// The resolved skin (built-in fallback on any error) ready for the UI.
    pub fn game_skin(&self, id: &str, system: Option<&SystemDefinition>) -> Option<SkinHandle> {
        let resolved = self.catalog.resolve(id).ok()?;
        let renderer = Renderer::new(resolved.clone(), Some(&self.cache)).ok()?;
        Some(self.handle(resolved, system, renderer))
    }

    // ---------- Menu commands ----------
    /// Imports a .olskin.json: the patched version of a built-in becomes that
    /// skin's override patch; anything else becomes a custom skin.
    pub fn import(&mut self, path: &Path) -> Result<String, String> {
        let text =
            std::fs::read_to_string(path).map_err(|e| format!("Could not read the skin: {e}"))?;
        let document: Value =
            serde_json::from_str(&text).map_err(|e| format!("That file is not a skin: {e}"))?;
        let resolved = self
            .catalog
            .check_document(&document)
            .map_err(|e| format!("That skin is not valid: {e}"))?;
        let id = resolved.skin.id.clone();
        if !id
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_')
            || id.is_empty()
        {
            return Err("That skin's id has characters a file name cannot use.".into());
        }
        if self.catalog.is_builtin(&id) && document.get("extends").is_none() {
            let base = self.catalog.builtin_document(&id).ok_or("no built-in")?;
            let patch = diff_patch(&base, &resolved.document);
            write_json(
                &self.catalog.override_path(&id).ok_or("no user folder")?,
                &patch,
            )?;
        } else {
            write_json(
                &self.catalog.custom_path(&id).ok_or("no user folder")?,
                &document,
            )?;
            self.catalog.reload();
        }
        Ok(id)
    }
    pub fn export(&self, id: &str, path: &Path) -> Result<(), String> {
        let resolved = self.catalog.resolve(id).map_err(|e| e.to_string())?;
        write_json(path, &resolved.document)
    }
    /// Removes the override patch; a custom skin that took over is set aside.
    pub fn reset(&mut self, id: &str) -> Result<(), String> {
        if let Some(path) = self.catalog.override_path(id) {
            let _ = std::fs::remove_file(path);
        }
        if let Some(path) = self.catalog.custom_path(id).filter(|p| p.exists()) {
            let aside = path.with_extension("json.disabled");
            std::fs::rename(&path, aside).map_err(|e| e.to_string())?;
            self.catalog.reload();
        }
        Ok(())
    }
    pub fn css(&self, id: &str) -> Result<String, String> {
        Ok(css::export(
            &self.catalog.resolve(id).map_err(|e| e.to_string())?,
        ))
    }
    /// Applies CSS tokens to the skin's override patch. Returns the token count.
    pub fn import_css(&mut self, id: &str, path: &Path) -> Result<usize, String> {
        let text =
            std::fs::read_to_string(path).map_err(|e| format!("Could not read the tokens: {e}"))?;
        let resolved = self.catalog.resolve(id).map_err(|e| e.to_string())?;
        let (patch, count) = css::import(&text, &resolved);
        if count == 0 {
            return Err("That file has no skin tokens.".into());
        }
        let mut editor = Editor::open(&self.catalog, id);
        editor.apply(&patch, &Value::Object(Default::default()));
        editor
            .resolve(&self.catalog)
            .map_err(|e| format!("Those tokens do not make a valid skin: {e}"))?;
        editor.save(&self.catalog).map_err(|e| e.to_string())?;
        Ok(count)
    }

    // ---------- Editor ----------
    pub fn open_editor(&mut self, id: &str, system: Option<SystemDefinition>) {
        let editor = Editor::open(&self.catalog, id);
        let selected = self.catalog.resolve(id).ok().and_then(|r| {
            r.skin
                .layouts
                .portrait
                .stacking()
                .into_iter()
                .find(|p| r.skin.layouts.portrait.parts[*p].interactive())
                .map(str::to_owned)
        });
        self.editor = Some(EditorSession {
            editor,
            landscape: false,
            selected,
            guides: Vec::new(),
            system,
            renderer: None,
        });
    }
    pub fn editor_orientation(&self) -> Orientation {
        if self.editor.as_ref().is_some_and(|e| e.landscape) {
            Orientation::Landscape
        } else {
            Orientation::Portrait
        }
    }
    pub fn editor_resolved(&self) -> Option<Resolved> {
        let session = self.editor.as_ref()?;
        session.editor.resolve(&self.catalog).ok()
    }
    /// A render handle for the editor's preview. With `moved`, only that part's
    /// old and new windows are re-rendered.
    pub fn editor_skin(&mut self, moved: Option<&Moved>) -> Option<SkinHandle> {
        let resolved = self.editor_resolved()?;
        let session = self.editor.as_ref()?;
        let renderer = match (moved, &session.renderer) {
            (Some(moved), Some(previous)) => {
                let (orientation, old) = (moved.orientation, moved.before);
                let scene = Scene::new(&resolved, orientation).ok()?;
                let new = scene
                    .owners
                    .iter()
                    .find(|o| o.id == moved.part)
                    .map(|o| o.bounds());
                let mut dirty = vec![(orientation, [old.0, old.1, old.2, old.3])];
                if let Some(b) = new {
                    dirty.push((orientation, [b.0, b.1, b.2, b.3]));
                }
                Renderer::seeded(resolved.clone(), Some(&self.cache), previous.clone(), dirty)
                    .ok()?
            }
            _ => Renderer::new(resolved.clone(), Some(&self.cache)).ok()?,
        };
        let system = session.system.clone();
        let handle = self.handle(resolved, system.as_ref(), renderer);
        if let Some(session) = self.editor.as_mut() {
            session.renderer = Some(handle.renderer.clone());
        }
        Some(handle)
    }
    /// The design box a part's render covers now (for a seeded re-render).
    pub fn owner_box(&self, orientation: Orientation, id: &str) -> Option<(f64, f64, f64, f64)> {
        let resolved = self.editor_resolved()?;
        let scene = Scene::new(&resolved, orientation).ok()?;
        scene.owners.iter().find(|o| o.id == id).map(|o| o.bounds())
    }
    /// Turns a dragged hit centre into the part's anchor, snapped and aligned.
    pub fn drag(&mut self, id: &str, cx: f64, cy: f64) -> Option<(f64, f64)> {
        let orientation = self.editor_orientation();
        let resolved = self.editor_resolved()?;
        let part = resolved.skin.layout(orientation).parts.get(id)?;
        let (ox, oy) = editor::centre(part);
        let (ax, ay) = match part {
            openlator_skins::Part::Panel { shape, x, y, .. } if shape != "circle" => (*x, *y),
            openlator_skins::Part::Hinge { x, y, .. } => (*x, *y),
            _ => (ox, oy),
        };
        let (x, y, guides) =
            editor::align(&resolved, orientation, id, cx - (ox - ax), cy - (oy - ay));
        if let Some(session) = self.editor.as_mut() {
            session.guides = guides;
            session.selected = Some(id.to_owned());
        }
        Some((x, y))
    }
    pub fn save_editor(&self) -> Result<(), String> {
        let session = self.editor.as_ref().ok_or("no editor")?;
        session
            .editor
            .save(&self.catalog)
            .map_err(|e| e.to_string())
    }
    pub fn origin(&self, id: &str) -> Option<Origin> {
        self.catalog.resolve(id).ok().map(|r| r.origin)
    }
}

fn field(kind: u32, group: &str, key: &str, label: &str) -> EditorField {
    EditorField {
        kind,
        group: group.into(),
        key: key.into(),
        label: label.into(),
        ..Default::default()
    }
}
/// The editor's rows: the part list, the selected part's inspector, materials
/// and the house style.
pub fn editor_fields(resolved: &Resolved, session: &EditorSession) -> Vec<EditorField> {
    let orientation = if session.landscape {
        Orientation::Landscape
    } else {
        Orientation::Portrait
    };
    let layout = resolved.skin.layout(orientation);
    let mut rows = Vec::new();
    for id in layout.stacking() {
        rows.push(field(
            4,
            "parts",
            id,
            &format!("{id} · {}", layout.parts[id].kind()),
        ));
    }
    let materials: Vec<&String> = resolved.skin.materials.keys().collect();
    if let Some(part) = session
        .selected
        .as_ref()
        .and_then(|id| layout.parts.get(id))
    {
        for (key, label, value) in editor::fields(part) {
            let fine = matches!(key, "dome" | "arrows" | "z");
            rows.push(EditorField {
                value,
                step: if fine { 0.1 } else { 1.0 },
                minimum: if matches!(key, "x" | "y" | "dome" | "z" | "r") {
                    -2000.0
                } else {
                    0.0
                },
                maximum: 2000.0,
                ..field(0, "part", key, label)
            });
        }
        if let Some(material) = part.materials().first() {
            rows.push(EditorField {
                text: (*material).to_owned(),
                choices: materials
                    .iter()
                    .map(|m| m.as_str())
                    .collect::<Vec<_>>()
                    .join("\n"),
                ..field(3, "part", "mat", "Material")
            });
        }
    }
    let finishes: Vec<&String> = resolved.theme.finishes.keys().collect();
    for (name, material) in &resolved.skin.materials {
        rows.push(EditorField {
            text: material.color.clone(),
            ..field(2, "materials", name, name)
        });
        rows.push(EditorField {
            text: material.finish.clone(),
            choices: finishes
                .iter()
                .map(|f| f.as_str())
                .collect::<Vec<_>>()
                .join("\n"),
            ..field(3, "materials", name, "Finish")
        });
    }
    rows.push(EditorField {
        text: resolved.skin.print.clone(),
        ..field(2, "materials", "print", "Print")
    });
    let profiles = serde_json::to_value(&resolved.theme.profiles).unwrap_or_default();
    for (profile, key, label, minimum, maximum, step) in editor::HOUSE {
        let value = profiles
            .get(profile)
            .and_then(|p| p.get(key))
            .and_then(Value::as_f64)
            .unwrap_or_default();
        rows.push(EditorField {
            value,
            minimum: *minimum,
            maximum: *maximum,
            step: *step,
            text: (*profile).to_owned(),
            ..field(1, "house", key, label)
        });
    }
    rows
}

fn write_json(path: &Path, value: &Value) -> Result<(), String> {
    if let Some(folder) = path.parent() {
        std::fs::create_dir_all(folder).map_err(|e| e.to_string())?;
    }
    let text = serde_json::to_string_pretty(value).map_err(|e| e.to_string())? + "\n";
    std::fs::write(path, text).map_err(|e| format!("Could not write {}: {e}", path.display()))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn every_skin_maps_its_parts_to_the_system_controls() {
        let systems = SystemDefinition::bundled().unwrap();
        let catalog = Catalog::new(None);
        for (system, skin, expect) in [
            (
                "openemu.system.nes",
                "nes",
                vec![("a", "OENESButtonA"), ("start", "OENESButtonStart")],
            ),
            (
                "openemu.system.snes",
                "snes",
                vec![("l", "OESNESButtonTriggerLeft"), ("x", "OESNESButtonX")],
            ),
            ("openemu.system.gba", "gbasp", vec![("r", "OEGBAButtonR")]),
            (
                "openemu.system.sg",
                "genesis",
                vec![("c", "OEGenesisButtonC")],
            ),
            (
                "openemu.system.psx",
                "ps",
                vec![
                    ("x", "OEPSXButtonTriangle"),
                    ("b", "OEPSXButtonCross"),
                    ("l2", "OEPSXButtonL2"),
                ],
            ),
            (
                "openemu.system.n64",
                "n64",
                vec![("z", "OEN64ButtonZ"), ("cu", "OEN64ButtonCUp")],
            ),
            (
                "openemu.system.2600",
                "atari",
                vec![("a", "OE2600ButtonFire1")],
            ),
        ] {
            let definition = systems.iter().find(|s| s.id == system).unwrap();
            let resolved = catalog.resolve(skin).unwrap();
            let map = controls(definition, &resolved);
            for (part, control) in expect {
                assert_eq!(
                    map.buttons.get(part).map(String::as_str),
                    Some(control),
                    "{skin} {part}"
                );
            }
            let pad = map
                .pads
                .get("dpad")
                .or_else(|| map.pads.get("stick"))
                .unwrap();
            assert!(pad.iter().all(Option::is_some), "{skin} pad");
        }
        let n64 = systems
            .iter()
            .find(|s| s.id == "openemu.system.n64")
            .unwrap();
        let map = controls(n64, &catalog.resolve("n64").unwrap());
        assert_eq!(map.pads["stick"][0].as_deref(), Some("OEN64AnalogUp"));
        assert!(map.analog.contains("stick"));
        assert_eq!(map.pads["dpad"][0].as_deref(), Some("OEN64ButtonDPadUp"));
        let psx = systems
            .iter()
            .find(|s| s.id == "openemu.system.psx")
            .unwrap();
        let map = controls(psx, &catalog.resolve("ps").unwrap());
        assert_eq!(
            map.pads["stick2"][3].as_deref(),
            Some("OEPSXRightAnalogRight")
        );
        assert_eq!(
            map.pads["stick"][3].as_deref(),
            Some("OEPSXLeftAnalogRight")
        );
        // The 2600 has no analog axes: its stick is the joystick directions.
        let atari = systems
            .iter()
            .find(|s| s.id == "openemu.system.2600")
            .unwrap();
        let map = controls(atari, &catalog.resolve("atari").unwrap());
        assert_eq!(map.pads["stick"][0].as_deref(), Some("OE2600ButtonUp"));
        assert!(map.analog.is_empty(), "the 2600 joystick stays eight-way");
    }
}
