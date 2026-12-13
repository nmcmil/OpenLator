// SPDX-License-Identifier: BSD-3-Clause
//! Resolution: theme, then skin (with `extends`), then the user's override
//! patch, then per-skin `theme` and per-part `profile` merges. Patches are
//! JSON Merge Patch (RFC 7386); screens and parts are keyed by stable id.
use crate::model::*;
use serde_json::{Map, Value};
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, HashSet};
use std::path::{Path, PathBuf};
use std::sync::Mutex;

macro_rules! builtin {
    ($($id:literal),*) => {
        &[$(($id, include_str!(concat!("../../../Resources/Skins/", $id, ".olskin.json")))),*]
    };
}
/// The shipped skins, compiled in so a damaged install still has them.
pub const BUILTIN_SKINS: &[(&str, &str)] = builtin!(
    "nes", "pocket", "gbc", "snes", "genesis", "gbasp", "ds", "n64", "ps", "dc", "gg", "atari"
);
pub const BUILTIN_THEME: &str = include_str!("../../../Resources/Skins/theme.json");

#[derive(Debug, Clone, PartialEq)]
pub struct Error(pub String);
impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for Error {}
pub type Result<T> = std::result::Result<T, Error>;
fn fail<T>(message: impl Into<String>) -> Result<T> {
    Err(Error(message.into()))
}

/// RFC 7386: objects merge recursively, `null` deletes, anything else replaces.
pub fn merge_patch(target: &mut Value, patch: &Value) {
    let Value::Object(patch) = patch else {
        *target = patch.clone();
        return;
    };
    if !target.is_object() {
        *target = Value::Object(Map::new());
    }
    let target = target.as_object_mut().expect("object");
    for (key, value) in patch {
        if value.is_null() {
            target.remove(key);
        } else {
            merge_patch(target.entry(key.clone()).or_insert(Value::Null), value);
        }
    }
}

/// The smallest merge patch that turns `base` into `target`.
pub fn diff_patch(base: &Value, target: &Value) -> Value {
    match (base, target) {
        (Value::Object(base), Value::Object(target)) => {
            let mut patch = Map::new();
            for (key, value) in target {
                match base.get(key) {
                    Some(old) if old == value => {}
                    Some(old) if old.is_object() && value.is_object() => {
                        patch.insert(key.clone(), diff_patch(old, value));
                    }
                    _ => {
                        patch.insert(key.clone(), value.clone());
                    }
                }
            }
            for key in base.keys() {
                if !target.contains_key(key) {
                    patch.insert(key.clone(), Value::Null);
                }
            }
            Value::Object(patch)
        }
        _ => target.clone(),
    }
}

/// Screens are an array in files but keyed by id while merging, so a patch
/// moves one screen without restating the others.
fn screens_to_map(document: &mut Value) {
    let Some(layouts) = document.get_mut("layouts").and_then(Value::as_object_mut) else {
        return;
    };
    for layout in layouts.values_mut() {
        if let Some(screens) = layout.get_mut("screens") {
            if let Value::Array(list) = screens {
                let mut map = Map::new();
                for (index, screen) in list.iter().enumerate() {
                    let id = screen
                        .get("id")
                        .and_then(Value::as_str)
                        .map_or_else(|| format!("screen-{index}"), str::to_owned);
                    map.insert(id, screen.clone());
                }
                *screens = Value::Object(map);
            }
        }
    }
}
fn screens_to_array(document: &mut Value) {
    let Some(layouts) = document.get_mut("layouts").and_then(Value::as_object_mut) else {
        return;
    };
    for layout in layouts.values_mut() {
        if let Some(screens) = layout.get_mut("screens") {
            if let Value::Object(map) = screens {
                let mut list = Vec::new();
                for (id, screen) in map.iter() {
                    let mut screen = screen.clone();
                    if let Value::Object(fields) = &mut screen {
                        fields.insert("id".into(), Value::String(id.clone()));
                    }
                    list.push(screen);
                }
                list.sort_by_key(|screen| {
                    screen.get("screen").and_then(Value::as_u64).unwrap_or(0)
                });
                *screens = Value::Array(list);
            }
        }
    }
}
fn merge_document(target: &mut Value, patch: &Value) {
    let mut patch = patch.clone();
    screens_to_map(&mut patch);
    merge_patch(target, &patch);
}

pub fn parse_theme(value: &Value) -> Result<Theme> {
    let theme: Theme =
        serde_json::from_value(value.clone()).map_err(|e| Error(format!("theme: {e}")))?;
    if theme.format != THEME_FORMAT || theme.version != FORMAT_VERSION {
        return fail(format!(
            "theme: unknown format {} v{}",
            theme.format, theme.version
        ));
    }
    Ok(theme)
}

/// Checks everything the renderer and the touch layer rely on.
pub fn validate(skin: &Skin, theme: &Theme) -> Result<()> {
    if skin.format != SKIN_FORMAT || skin.version != FORMAT_VERSION {
        return fail(format!(
            "{}: unknown format {} v{}",
            skin.id, skin.format, skin.version
        ));
    }
    if !skin.materials.contains_key("shell") {
        return fail(format!("{}: no shell material", skin.id));
    }
    if parse_color(&skin.print).is_none() {
        return fail(format!("{}: print colour {}", skin.id, skin.print));
    }
    for (name, material) in &skin.materials {
        if parse_color(&material.color).is_none() || !theme.finishes.contains_key(&material.finish)
        {
            return fail(format!("{}: material {name}", skin.id));
        }
    }
    if skin.screen.width == 0 || skin.screen.height == 0 {
        return fail(format!("{}: screen size", skin.id));
    }
    for orientation in [Orientation::Portrait, Orientation::Landscape] {
        let layout = skin.layout(orientation);
        let scale = skin.lcd_scale(orientation);
        if !(layout.frame[0] > 0.0 && layout.frame[1] > 0.0 && scale > 0.0 && scale.is_finite()) {
            return fail(format!("{}: {} frame", skin.id, orientation.name()));
        }
        if layout.screens.is_empty() || !skin.materials.contains_key("bezel") {
            return fail(format!(
                "{}: {} has no screen bezel",
                skin.id,
                orientation.name()
            ));
        }
        for (id, part) in &layout.parts {
            // A material the skin lacks renders as the shell, as in the prototype.
            for ink in part_inks(part) {
                if parse_color(ink).is_none() {
                    return fail(format!("{}: part {id} ink {ink}", skin.id));
                }
            }
            let finite = serde_json::to_value(part)
                .ok()
                .is_some_and(|value| all_finite(&value));
            if !finite {
                return fail(format!("{}: part {id} has a non-finite number", skin.id));
            }
        }
    }
    Ok(())
}
/// Materials parts name that their skin does not define, as "orientation/part: material".
/// They still render (as the shell); the skin tests fail on any, so a skin never ships one.
pub fn missing_materials(skin: &Skin) -> Vec<String> {
    let mut missing = Vec::new();
    for orientation in [Orientation::Portrait, Orientation::Landscape] {
        for (id, part) in &skin.layout(orientation).parts {
            for material in part.materials() {
                if !skin.materials.contains_key(material) {
                    missing.push(format!("{}/{id}: {material}", orientation.name()));
                }
            }
        }
    }
    missing
}
fn all_finite(value: &Value) -> bool {
    match value {
        Value::Number(n) => n.as_f64().is_some_and(f64::is_finite),
        Value::Array(list) => list.iter().all(all_finite),
        Value::Object(map) => map.values().all(all_finite),
        _ => true,
    }
}
fn part_inks(part: &Part) -> Vec<&str> {
    match part {
        Part::Btn { key_ink, ink, .. } | Part::Key { key_ink, ink, .. } => key_ink
            .iter()
            .chain(ink.iter())
            .map(String::as_str)
            .collect(),
        Part::Brand { ink, .. } => ink.iter().map(String::as_str).collect(),
        _ => Vec::new(),
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Origin {
    Builtin,
    Override,
    Custom,
}

/// A fully resolved skin: what the renderer and the touch layer read.
#[derive(Clone, Debug)]
pub struct Resolved {
    pub skin: Skin,
    pub theme: Theme,
    /// Resolved skin document (no `extends`, screens as arrays): what Export writes.
    pub document: Value,
    /// SHA-256 of the resolved theme and skin: the render cache key.
    pub key: String,
    pub origin: Origin,
}
impl Resolved {
    /// The theme profile for a part, with the part's own `profile` merged over it.
    pub fn profile<T: serde::de::DeserializeOwned + serde::Serialize>(
        &self,
        base: &T,
        part: &Part,
    ) -> Result<T> {
        let Some(patch) = part.profile() else {
            return serde_json::from_value(serde_json::to_value(base).expect("profile"))
                .map_err(|e| Error(e.to_string()));
        };
        let mut value = serde_json::to_value(base).expect("profile");
        merge_patch(&mut value, patch);
        serde_json::from_value(value).map_err(|e| Error(format!("{}: profile {e}", self.skin.id)))
    }
}

/// Built-in skins plus the user's folder ($XDG_DATA_HOME/openlator/skins).
pub struct Catalog {
    theme: Value,
    builtin: BTreeMap<String, Value>,
    custom: BTreeMap<String, Value>,
    user: Option<PathBuf>,
    logged: Mutex<HashSet<String>>,
}

fn read_json(path: &Path) -> Option<std::result::Result<Value, String>> {
    let text = std::fs::read_to_string(path).ok()?;
    Some(serde_json::from_str(&text).map_err(|e| format!("{}: {e}", path.display())))
}

impl Catalog {
    pub fn new(user: Option<&Path>) -> Catalog {
        let skins = BUILTIN_SKINS
            .iter()
            .map(|(id, text)| {
                (
                    (*id).to_owned(),
                    serde_json::from_str(text).expect("built-in skin"),
                )
            })
            .collect();
        Catalog::with_sources(
            serde_json::from_str(BUILTIN_THEME).expect("built-in theme"),
            skins,
            user,
        )
    }
    /// A catalogue over other built-ins (a regenerated set, in tests).
    pub fn with_sources(
        theme: Value,
        skins: BTreeMap<String, Value>,
        user: Option<&Path>,
    ) -> Catalog {
        let mut catalog = Catalog {
            theme,
            builtin: skins,
            custom: BTreeMap::new(),
            user: user.map(Path::to_owned),
            logged: Mutex::new(HashSet::new()),
        };
        catalog.reload();
        catalog
    }
    pub fn user_root(&self) -> Option<&Path> {
        self.user.as_deref()
    }
    pub fn override_path(&self, id: &str) -> Option<PathBuf> {
        self.user
            .as_ref()
            .map(|root| root.join("overrides").join(format!("{id}.json")))
    }
    pub fn custom_path(&self, id: &str) -> Option<PathBuf> {
        self.user
            .as_ref()
            .map(|root| root.join("custom").join(format!("{id}.olskin.json")))
    }
    /// Logs a problem once per process and message; never fails.
    pub fn log_once(&self, message: &str) {
        let mut logged = self.logged.lock().unwrap_or_else(|e| e.into_inner());
        if logged.insert(message.to_owned()) {
            eprintln!("OpenLator skins: {message}");
        }
    }
    /// Rescans custom skins. Unreadable files are logged and skipped.
    pub fn reload(&mut self) {
        self.custom.clear();
        let Some(folder) = self.user.as_ref().map(|root| root.join("custom")) else {
            return;
        };
        let Ok(entries) = std::fs::read_dir(&folder) else {
            return;
        };
        let mut paths: Vec<PathBuf> = entries.filter_map(|e| e.ok().map(|e| e.path())).collect();
        paths.sort();
        for path in paths {
            if !path.to_string_lossy().ends_with(".olskin.json") {
                continue;
            }
            match read_json(&path) {
                Some(Ok(value)) => match value.get("id").and_then(Value::as_str) {
                    Some(id) if !id.is_empty() => {
                        self.custom.insert(id.to_owned(), value);
                    }
                    _ => self.log_once(&format!("{}: no id; ignored", path.display())),
                },
                Some(Err(error)) => self.log_once(&format!("{error}; ignored")),
                None => {}
            }
        }
    }
    pub fn builtin_ids(&self) -> impl Iterator<Item = &str> {
        self.builtin.keys().map(String::as_str)
    }
    pub fn is_builtin(&self, id: &str) -> bool {
        self.builtin.contains_key(id)
    }
    /// The skin for a game: a custom skin naming one of its system keys takes
    /// over; otherwise the built-in one.
    pub fn skin_for(&self, keys: &[&str]) -> Option<String> {
        let claims = |value: &Value| {
            value
                .get("systems")
                .and_then(Value::as_array)
                .is_some_and(|systems| {
                    systems
                        .iter()
                        .any(|s| s.as_str().is_some_and(|s| keys.contains(&s)))
                })
        };
        for key in keys {
            for (id, value) in &self.custom {
                if value
                    .get("systems")
                    .and_then(Value::as_array)
                    .is_some_and(|systems| systems.iter().any(|s| s.as_str() == Some(key)))
                    && self.resolve(id).is_ok()
                {
                    return Some(id.clone());
                }
            }
            for (id, value) in &self.builtin {
                if claims(value)
                    && value
                        .get("systems")
                        .and_then(Value::as_array)
                        .is_some_and(|systems| systems.iter().any(|s| s.as_str() == Some(key)))
                {
                    return Some(id.clone());
                }
            }
        }
        None
    }

    fn theme_patch_file(&self) -> Option<Value> {
        let path = self.user.as_ref()?.join("theme-overrides.json");
        match read_json(&path)? {
            Ok(patch) => Some(patch),
            Err(error) => {
                self.log_once(&format!("{error}; using the built-in theme"));
                None
            }
        }
    }
    /// The built-in theme with a house-style patch, if that patch is valid.
    fn theme_value(&self, patch: Option<&Value>) -> Value {
        let mut theme = self.theme.clone();
        if let Some(patch) = patch {
            let mut patched = theme.clone();
            merge_patch(&mut patched, patch);
            match parse_theme(&patched) {
                Ok(_) => theme = patched,
                Err(error) => self.log_once(&format!(
                    "theme-overrides.json: {error}; using the built-in theme"
                )),
            }
        }
        theme
    }
    pub fn theme(&self) -> Result<Theme> {
        parse_theme(&self.theme_value(self.theme_patch_file().as_ref()))
    }

    /// The skin document before any user override: built-in or custom, with
    /// `extends` applied (cycles and missing bases are errors).
    fn base_document(&self, id: &str, depth: usize) -> Result<(Value, Origin)> {
        if depth > 8 {
            return fail(format!("{id}: extends chain too deep"));
        }
        let (raw, origin) = match (self.custom.get(id), self.builtin.get(id)) {
            (Some(value), _) => (value.clone(), Origin::Custom),
            (None, Some(value)) => (value.clone(), Origin::Builtin),
            _ => return fail(format!("{id}: no such skin")),
        };
        let base = raw
            .get("extends")
            .and_then(Value::as_str)
            .map(str::to_owned);
        let mut document = match base {
            Some(base)
                if base == id && origin == Origin::Custom && self.builtin.contains_key(id) =>
            {
                let mut value = self.builtin[id].clone();
                screens_to_map(&mut value);
                value
            }
            Some(base) => self.base_document(&base, depth + 1)?.0,
            None => Value::Object(Map::new()),
        };
        merge_document(&mut document, &raw);
        if let Value::Object(fields) = &mut document {
            fields.remove("extends");
        }
        Ok((document, origin))
    }

    fn finish(
        &self,
        mut document: Value,
        origin: Origin,
        theme_patch: Option<&Value>,
    ) -> Result<Resolved> {
        screens_to_array(&mut document);
        let mut theme_value = self.theme_value(theme_patch);
        if let Some(patch) = document.get("theme") {
            merge_patch(&mut theme_value, patch);
        }
        let theme = parse_theme(&theme_value)?;
        let skin: Skin = serde_json::from_value(document.clone()).map_err(|e| {
            Error(format!(
                "{}: {e}",
                document.get("id").and_then(Value::as_str).unwrap_or("skin")
            ))
        })?;
        validate(&skin, &theme)?;
        // Every part profile must resolve, or the renderer would have to guess.
        for layout in [&skin.layouts.portrait, &skin.layouts.landscape] {
            for part in layout.parts.values() {
                check_profile(&theme, part).map_err(|e| Error(format!("{}: {e}", skin.id)))?;
            }
        }
        let canonical =
            serde_json::to_vec(&serde_json::json!({"skin": document, "theme": theme_value}))
                .expect("json");
        let key = Sha256::digest(&canonical)
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect::<String>();
        Ok(Resolved {
            skin,
            theme,
            document,
            key,
            origin,
        })
    }

    /// Resolves without fallback: errors name what is wrong.
    pub fn resolve_strict(&self, id: &str) -> Result<Resolved> {
        let patch = match self.override_path(id).and_then(|path| read_json(&path)) {
            Some(Ok(patch)) => Some(patch),
            Some(Err(error)) => return fail(error),
            None => None,
        };
        self.resolve_with(id, patch.as_ref(), self.theme_patch_file().as_ref())
    }
    /// Resolves with an explicit override patch and house-style patch (the editor's).
    pub fn resolve_with(
        &self,
        id: &str,
        patch: Option<&Value>,
        theme_patch: Option<&Value>,
    ) -> Result<Resolved> {
        let (mut document, mut origin) = self.base_document(id, 0)?;
        if let Some(patch) = patch.filter(|p| p.as_object().is_some_and(|m| !m.is_empty())) {
            merge_document(&mut document, patch);
            if origin == Origin::Builtin {
                origin = Origin::Override;
            }
        }
        self.finish(document, origin, theme_patch)
    }
    /// Resolves with fallback: a bad override or custom skin falls back to the
    /// built-in skin (logged once). Only an unknown id is an error.
    pub fn resolve(&self, id: &str) -> Result<Resolved> {
        match self.resolve_strict(id) {
            Ok(resolved) => Ok(resolved),
            Err(error) => {
                self.log_once(&format!("{error}; using the built-in skin"));
                let value = self.builtin.get(id).cloned().ok_or(error)?;
                let mut document = value;
                screens_to_map(&mut document);
                self.finish(document, Origin::Builtin, self.theme_patch_file().as_ref())
            }
        }
    }
    /// Validates a document as it would resolve if stored as a custom skin.
    pub fn check_document(&self, document: &Value) -> Result<Resolved> {
        let mut resolved = Value::Object(Map::new());
        if let Some(base) = document.get("extends").and_then(Value::as_str) {
            resolved = self.base_document(base, 1)?.0;
        }
        merge_document(&mut resolved, document);
        if let Value::Object(fields) = &mut resolved {
            fields.remove("extends");
        }
        self.finish(resolved, Origin::Custom, self.theme_patch_file().as_ref())
    }
    /// The built-in document (screens as arrays), for computing override patches.
    pub fn builtin_document(&self, id: &str) -> Option<Value> {
        self.builtin.get(id).cloned()
    }
}

fn check_profile(theme: &Theme, part: &Part) -> Result<()> {
    fn merged<T: serde::de::DeserializeOwned + serde::Serialize>(
        base: &T,
        patch: Option<&Value>,
    ) -> Result<()> {
        if let Some(patch) = patch {
            let mut value = serde_json::to_value(base).expect("profile");
            merge_patch(&mut value, patch);
            serde_json::from_value::<T>(value).map_err(|e| Error(format!("profile {e}")))?;
        }
        Ok(())
    }
    let p = &theme.profiles;
    let patch = part.profile();
    match part {
        Part::Panel { .. } => merged(&p.panel, patch),
        Part::Dpad { .. } => merged(&p.dpad, patch),
        Part::Stick { .. } => merged(&p.stick, patch),
        Part::Disc { .. } => merged(&p.disc, patch),
        Part::Btn { .. } => merged(&p.button, patch),
        Part::Key { .. } => merged(&p.key, patch),
        Part::Hinge { .. } => merged(&p.hinge, patch),
        Part::Speaker { .. } => merged(&p.speaker, patch),
        Part::Brand { .. } => Ok(()),
    }
}
