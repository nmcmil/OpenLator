// SPDX-License-Identifier: BSD-3-Clause
//! OpenLator touch skins (format `openlator-skin` v1, docs/skin-format.md):
//! layered documents, resolution, CSS tokens, the editor model and the lit
//! height-field renderer with its render cache.
pub mod cache;
pub mod catalog;
pub mod css;
pub mod editor;
pub mod model;
pub mod overlay;
pub mod png;
pub mod render;

pub use cache::{Renderer, Rendering, fit};
pub use catalog::{Catalog, Error, Origin, Resolved, diff_patch, merge_patch};
pub use model::{Orientation, Part, Skin, Theme};

/// The skin keys a game answers to: its system's short id (after
/// `openemu.system.`), the full id and the usual aliases. Game Boy games with
/// a `.gbc` file use the Color skin.
pub fn system_keys(system: &str, file_name: Option<&str>) -> Vec<String> {
    let short = system.strip_prefix("openemu.system.").unwrap_or(system);
    let colour = file_name.is_some_and(|name| name.to_ascii_lowercase().ends_with(".gbc"));
    let mut keys: Vec<String> = match short {
        "gb" if colour => vec!["gbc".into(), "gb".into()],
        "sg" => vec!["genesis".into(), "megadrive".into(), "sg".into()],
        "nes" => vec!["nes".into(), "famicom".into()],
        "snes" => vec!["snes".into(), "sfc".into()],
        "dc" => vec!["dreamcast".into(), "dc".into()],
        "gg" => vec!["gamegear".into(), "gg".into()],
        "2600" => vec!["atari2600".into(), "2600".into()],
        other => vec![other.into()],
    };
    keys.push(system.into());
    keys
}

#[cfg(test)]
mod tests;
