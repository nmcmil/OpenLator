// SPDX-License-Identifier: BSD-3-Clause
//! The skin editor's model. It only ever writes the user's override patch for
//! one skin and the house-style theme patch; built-in files are never touched.
//! Every edit is one undo step.
use crate::catalog::{Catalog, Resolved, Result, merge_patch};
use crate::model::{Orientation, Part};
use serde_json::{Map, Value, json};

pub const GRID: f64 = 2.0;
pub const SNAP: f64 = 3.0;

/// The numeric fields the inspector shows, in order, with their labels.
pub const FIELDS: &[(&str, &str)] = &[
    ("x", "X"),
    ("y", "Y"),
    ("s", "Size"),
    ("w", "Width"),
    ("h", "Height"),
    ("R", "Radius"),
    ("r", "Angle"),
    ("dome", "Dome (− is a dish)"),
    ("z", "Height"),
    ("rad", "Corner"),
    ("arrows", "Arrow depth"),
    ("top", "Barrel height"),
];

/// House-style sliders: (profile, field, label, min, max, step).
pub const HOUSE: &[(&str, &str, &str, f64, f64, f64)] = &[
    ("button", "socketGap", "Button gap", 0.8, 5.0, 0.1),
    ("button", "rest", "Button height", 1.0, 5.0, 0.1),
    ("button", "shoulderBevel", "Button edge", 0.6, 4.0, 0.1),
    ("button", "pressed", "Press depth", 0.0, 2.5, 0.1),
    ("dpad", "rest", "D-pad height", 1.0, 5.0, 0.1),
    ("dpad", "socketGap", "D-pad gap", 0.8, 5.0, 0.1),
    ("key", "slot", "Pill slot", 0.8, 5.0, 0.1),
    ("key", "rest", "Pill height", 0.5, 3.0, 0.1),
];

#[derive(Clone, Debug, PartialEq)]
struct Snapshot {
    patch: Value,
    theme: Value,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Guide {
    /// true: a vertical line at `at` (x); false: a horizontal line (y).
    pub vertical: bool,
    pub at: f64,
}

pub struct Editor {
    pub id: String,
    patch: Value,
    theme: Value,
    undo: Vec<Snapshot>,
    redo: Vec<Snapshot>,
}

fn read(path: Option<std::path::PathBuf>) -> Value {
    path.and_then(|p| std::fs::read_to_string(p).ok())
        .and_then(|text| serde_json::from_str::<Value>(&text).ok())
        .filter(Value::is_object)
        .unwrap_or_else(|| json!({}))
}
fn write(path: Option<std::path::PathBuf>, value: &Value) -> std::io::Result<()> {
    let Some(path) = path else { return Ok(()) };
    if value.as_object().is_none_or(Map::is_empty) {
        return match std::fs::remove_file(&path) {
            Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(e),
            _ => Ok(()),
        };
    }
    if let Some(folder) = path.parent() {
        std::fs::create_dir_all(folder)?;
    }
    let temporary = path.with_extension("json.tmp");
    std::fs::write(
        &temporary,
        serde_json::to_string_pretty(value).expect("json") + "\n",
    )?;
    std::fs::rename(temporary, path)
}
/// Removes empty objects left behind by resets, so a fully reset patch is `{}`.
fn prune(value: &mut Value) {
    if let Value::Object(map) = value {
        for child in map.values_mut() {
            prune(child);
        }
        map.retain(|_, child| !child.as_object().is_some_and(Map::is_empty));
    }
}
fn snap(v: f64) -> f64 {
    (v / GRID).round() * GRID
}

/// A part's centre in design points (rects and hinges are placed by corner).
pub fn centre(part: &Part) -> (f64, f64) {
    match part {
        Part::Panel {
            shape, x, y, w, h, ..
        } if shape != "circle" => (x + w / 2.0, y + h / 2.0),
        Part::Hinge { x, y, w, h, .. } => (x + w / 2.0, y + h / 2.0),
        Part::Panel { x, y, .. }
        | Part::Dpad { x, y, .. }
        | Part::Stick { x, y, .. }
        | Part::Disc { x, y, .. }
        | Part::Btn { x, y, .. }
        | Part::Key { x, y, .. }
        | Part::Speaker { x, y, .. }
        | Part::Brand { x, y, .. } => (*x, *y),
    }
}

impl Editor {
    pub fn open(catalog: &Catalog, id: &str) -> Editor {
        Editor {
            id: id.to_owned(),
            patch: read(catalog.override_path(id)),
            theme: read(catalog.user_root().map(|r| r.join("theme-overrides.json"))),
            undo: Vec::new(),
            redo: Vec::new(),
        }
    }
    pub fn patch(&self) -> &Value {
        &self.patch
    }
    pub fn theme_patch(&self) -> &Value {
        &self.theme
    }
    pub fn can_undo(&self) -> bool {
        !self.undo.is_empty()
    }
    pub fn can_redo(&self) -> bool {
        !self.redo.is_empty()
    }
    fn state(&self) -> Snapshot {
        Snapshot {
            patch: self.patch.clone(),
            theme: self.theme.clone(),
        }
    }
    fn change(&mut self, edit: impl FnOnce(&mut Value, &mut Value)) -> bool {
        let before = self.state();
        edit(&mut self.patch, &mut self.theme);
        prune(&mut self.patch);
        prune(&mut self.theme);
        if self.state() == before {
            return false;
        }
        self.undo.push(before);
        self.redo.clear();
        true
    }
    fn part_patch(&mut self, orientation: Orientation, id: &str, fields: Value) -> bool {
        let patch = json!({ "layouts": { orientation.name(): { "parts": { id: fields } } } });
        self.change(|p, _| merge_patch(p, &patch))
    }
    /// Moves a part so its anchor lands on (x, y), on the 2 pt grid.
    pub fn move_part(&mut self, orientation: Orientation, id: &str, x: f64, y: f64) -> bool {
        self.part_patch(orientation, id, json!({ "x": snap(x), "y": snap(y) }))
    }
    pub fn set_field(
        &mut self,
        orientation: Orientation,
        id: &str,
        field: &str,
        value: f64,
    ) -> bool {
        if !FIELDS.iter().any(|(f, _)| *f == field) || !value.is_finite() {
            return false;
        }
        self.part_patch(orientation, id, json!({ field: value }))
    }
    pub fn set_part_material(
        &mut self,
        orientation: Orientation,
        id: &str,
        material: &str,
    ) -> bool {
        self.part_patch(orientation, id, json!({ "mat": material }))
    }
    pub fn set_material(&mut self, name: &str, color: Option<&str>, finish: Option<&str>) -> bool {
        let mut fields = Map::new();
        if let Some(color) = color.filter(|c| crate::model::parse_color(c).is_some()) {
            fields.insert("color".into(), Value::String(color.to_ascii_lowercase()));
        }
        if let Some(finish) = finish {
            fields.insert("finish".into(), Value::String(finish.into()));
        }
        let patch = json!({ "materials": { name: fields } });
        self.change(|p, _| merge_patch(p, &patch))
    }
    pub fn set_print(&mut self, color: &str) -> bool {
        if crate::model::parse_color(color).is_none() {
            return false;
        }
        let patch = json!({ "print": color.to_ascii_lowercase() });
        self.change(|p, _| merge_patch(p, &patch))
    }
    /// House style: a theme profile number for every skin.
    pub fn set_profile(&mut self, kind: &str, field: &str, value: f64) -> bool {
        if !value.is_finite() {
            return false;
        }
        let patch = json!({ "profiles": { kind: { field: value } } });
        self.change(|_, t| merge_patch(t, &patch))
    }
    /// Applies an arbitrary patch (CSS import) as one step.
    pub fn apply(&mut self, skin: &Value, theme: &Value) -> bool {
        self.change(|p, t| {
            merge_patch(p, skin);
            merge_patch(t, theme);
        })
    }
    pub fn reset_part(&mut self, orientation: Orientation, id: &str) -> bool {
        let name = orientation.name().to_owned();
        let id = id.to_owned();
        self.change(move |p, _| {
            if let Some(parts) = p
                .pointer_mut(&format!("/layouts/{name}/parts"))
                .and_then(Value::as_object_mut)
            {
                parts.remove(&id);
            }
        })
    }
    pub fn reset_skin(&mut self) -> bool {
        self.change(|p, _| *p = json!({}))
    }
    pub fn reset_house_style(&mut self) -> bool {
        self.change(|_, t| *t = json!({}))
    }
    pub fn undo(&mut self) -> bool {
        let Some(previous) = self.undo.pop() else {
            return false;
        };
        self.redo.push(self.state());
        self.patch = previous.patch;
        self.theme = previous.theme;
        true
    }
    pub fn redo(&mut self) -> bool {
        let Some(next) = self.redo.pop() else {
            return false;
        };
        self.undo.push(self.state());
        self.patch = next.patch;
        self.theme = next.theme;
        true
    }
    /// Writes both patches (an empty patch removes its file).
    pub fn save(&self, catalog: &Catalog) -> std::io::Result<()> {
        write(catalog.override_path(&self.id), &self.patch)?;
        write(
            catalog.user_root().map(|r| r.join("theme-overrides.json")),
            &self.theme,
        )
    }
    /// Resolves the skin as the editor currently has it.
    pub fn resolve(&self, catalog: &Catalog) -> Result<Resolved> {
        catalog.resolve_with(&self.id, Some(&self.patch), Some(&self.theme))
    }
}

/// Snaps a dragged part's centre to another part's centre or the frame centre
/// when within 3 pt; returns the adjusted anchor and the guides to draw.
pub fn align(
    resolved: &Resolved,
    orientation: Orientation,
    id: &str,
    x: f64,
    y: f64,
) -> (f64, f64, Vec<Guide>) {
    let layout = resolved.skin.layout(orientation);
    let Some(part) = layout.parts.get(id) else {
        return (x, y, Vec::new());
    };
    let (cx0, cy0) = centre(part);
    let (ax, ay) = match part {
        Part::Panel { x, y, .. } | Part::Hinge { x, y, .. } => (*x, *y),
        _ => (cx0, cy0),
    };
    // The dragged centre, from the proposed anchor.
    let (cx, cy) = (x + (cx0 - ax), y + (cy0 - ay));
    let mut xs = vec![layout.frame[0] / 2.0];
    let mut ys = vec![layout.frame[1] / 2.0];
    for (other, p) in &layout.parts {
        if other != id && !matches!(p, Part::Panel { .. }) {
            let (ox, oy) = centre(p);
            xs.push(ox);
            ys.push(oy);
        }
    }
    let best = |value: f64, list: &[f64]| {
        list.iter()
            .copied()
            .filter(|t| (t - value).abs() <= SNAP)
            .min_by(|a, b| (a - value).abs().total_cmp(&(b - value).abs()))
    };
    let mut guides = Vec::new();
    let (mut nx, mut ny) = (snap(x), snap(y));
    if let Some(t) = best(cx, &xs) {
        nx = t - (cx0 - ax);
        guides.push(Guide {
            vertical: true,
            at: t,
        });
    }
    if let Some(t) = best(cy, &ys) {
        ny = t - (cy0 - ay);
        guides.push(Guide {
            vertical: false,
            at: t,
        });
    }
    (nx, ny, guides)
}

/// The inspector rows for a part: only the numeric fields it has.
pub fn fields(part: &Part) -> Vec<(&'static str, &'static str, f64)> {
    let value = serde_json::to_value(part).expect("part");
    FIELDS
        .iter()
        .filter_map(|(key, label)| {
            value
                .get(*key)
                .and_then(Value::as_f64)
                .map(|v| (*key, *label, v))
        })
        .collect()
}
