// SPDX-License-Identifier: BSD-3-Clause
use crate::Result;
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct LogicalControl {
    pub name: String,
    pub label: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct ControlPoint {
    pub x: f64,
    pub y: f64,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct ControllerPresentation {
    pub image_name: Option<String>,
    pub mask_image_name: Option<String>,
    #[serde(default)]
    pub control_positions: BTreeMap<String, ControlPoint>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct SystemDefinition {
    pub id: String,
    pub name: String,
    pub short_name: String,
    pub kind: String,
    pub supported_extensions: Vec<String>,
    pub player_count: u32,
    pub controls: Vec<LogicalControl>,
    pub icon_name: Option<String>,
    #[serde(default)]
    pub regional_names: BTreeMap<String, String>,
    pub controller: Option<ControllerPresentation>,
}

impl SystemDefinition {
    pub fn bundled() -> Result<Vec<Self>> {
        Ok(serde_json::from_str(include_str!(
            "../Resources/systems.json"
        ))?)
    }

    pub fn supports_extension(&self, extension: &str) -> bool {
        self.supported_extensions
            .iter()
            .any(|ext| ext.eq_ignore_ascii_case(extension.trim_start_matches('.')))
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct BiosRequirement {
    pub core_identifier: String,
    #[serde(rename = "systemID")]
    pub system_id: String,
    pub description: String,
    pub file_name: String,
    pub md5: String,
    pub file_size: Option<u64>,
}

impl BiosRequirement {
    pub fn bundled() -> Result<Vec<Self>> {
        Ok(serde_json::from_str(include_str!(
            "../Resources/bios.json"
        ))?)
    }

    pub fn id(&self) -> String {
        format!(
            "{}:{}:{}",
            self.core_identifier, self.system_id, self.file_name
        )
    }

    /// Regions this file serves, read from its description ("US", "NA/EU", "Japan");
    /// empty when it names none.
    fn regions(&self) -> Vec<Region> {
        self.description
            .split(|c: char| !c.is_ascii_alphanumeric())
            .filter_map(Region::from_word)
            .collect()
    }

    /// The files `system` still needs before a game named `rom_name` can start under
    /// `rule`, given which are `installed`. Empty when nothing blocks the launch. For
    /// [`SystemFileRule::Any`], files for the region in the game's name come first:
    /// "(USA)" asks for the US BIOS, and any one installed match is enough.
    pub fn needed<'a>(
        all: &'a [Self],
        system: &str,
        rule: SystemFileRule,
        rom_name: &str,
        installed: impl Fn(&Self) -> bool,
    ) -> Vec<&'a Self> {
        let candidates: Vec<&Self> = all.iter().filter(|r| r.system_id == system).collect();
        match rule {
            SystemFileRule::Optional => Vec::new(),
            SystemFileRule::All => candidates.into_iter().filter(|r| !installed(r)).collect(),
            SystemFileRule::Any => {
                let wanted = Region::of_game(rom_name);
                let regional: Vec<&Self> = candidates
                    .iter()
                    .copied()
                    .filter(|r| {
                        let regions = r.regions();
                        regions.is_empty() || regions.iter().any(|x| wanted.contains(x))
                    })
                    .collect();
                let narrowed = if wanted.is_empty() || regional.is_empty() {
                    candidates
                } else {
                    regional
                };
                if narrowed.iter().any(|r| installed(r)) {
                    Vec::new()
                } else {
                    narrowed
                }
            }
        }
    }
}

/// What a core needs of a system's files in bios.json (core.json "systemFiles").
#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub enum SystemFileRule {
    /// The core starts without them (built-in replacement, or only some games use them).
    #[default]
    Optional,
    /// Every listed file.
    All,
    /// One of them, for the game's region when its name says.
    Any,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Region {
    America,
    Europe,
    Japan,
}

impl Region {
    fn from_word(word: &str) -> Option<Self> {
        match word.to_ascii_lowercase().as_str() {
            "us" | "usa" | "u" | "na" | "america" => Some(Self::America),
            "eu" | "e" | "europe" | "pal" => Some(Self::Europe),
            "jp" | "j" | "japan" => Some(Self::Japan),
            _ => None,
        }
    }

    /// Regions in a game file's No-Intro/Redump tags, "(USA, Europe)" or "(J)".
    fn of_game(name: &str) -> Vec<Self> {
        name.split('(')
            .skip(1)
            .filter_map(|tag| tag.split(')').next())
            .flat_map(|tag| tag.split(',').map(str::trim))
            .filter_map(Self::from_word)
            .collect()
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Game {
    pub id: String,
    #[serde(rename = "systemID")]
    pub system_id: String,
    pub name: String,
    pub title: Option<String>,
    pub game_description: Option<String>,
    pub rating: u32,
    pub status: i32,
    pub import_date: f64,
    pub artwork_path: Option<String>,
}

impl Game {
    pub fn display_title(&self) -> &str {
        self.title
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .unwrap_or(&self.name)
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct Rom {
    pub id: String,
    pub game_id: String,
    pub file_path: std::path::PathBuf,
    pub source_path: Option<std::path::PathBuf>,
    pub file_name: String,
    pub file_size: u64,
    pub md5: String,
    pub crc32: String,
    pub header: Option<String>,
    pub serial: Option<String>,
    pub archive_file_index: Option<u32>,
    pub favorite: bool,
    pub last_played: Option<f64>,
    pub play_count: u64,
    pub play_time: f64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Collection {
    pub id: String,
    pub name: String,
    pub kind: String,
    pub folder_id: Option<String>,
    pub smart_query: Option<String>,
}

#[derive(Debug, Clone)]
pub struct SaveState {
    pub id: String,
    pub rom_id: String,
    pub core_identifier: String,
    pub core_version: Option<String>,
    pub file_path: std::path::PathBuf,
    pub name: Option<String>,
    pub timestamp: f64,
    pub user_description: Option<String>,
    pub preview_path: Option<std::path::PathBuf>,
}

#[derive(Debug, Clone)]
pub struct Screenshot {
    pub id: String,
    pub rom_id: Option<String>,
    pub file_path: std::path::PathBuf,
    pub name: Option<String>,
    pub timestamp: f64,
    pub user_description: Option<String>,
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bundled_registry_retains_upstream_systems_and_controls() {
        let systems = SystemDefinition::bundled().unwrap();
        assert!(systems.len() >= 30);
        let gba = systems
            .iter()
            .find(|s| s.id == "openemu.system.gba")
            .unwrap();
        assert!(gba.supports_extension(".GBA"));
        assert!(gba.controls.iter().any(|c| c.name == "OEGBAButtonA"));
        assert!(
            gba.controller
                .as_ref()
                .unwrap()
                .control_positions
                .contains_key("OEGBAButtonA")
        );
    }

    #[test]
    fn extension_lookup_preserves_ambiguous_system_choices() {
        let systems = SystemDefinition::bundled().unwrap();
        assert!(
            systems
                .iter()
                .filter(|s| s.supports_extension("bin"))
                .count()
                > 1
        );
        assert!(
            !systems
                .iter()
                .any(|s| s.supports_extension("unknown-extension"))
        );
    }

    #[test]
    fn system_file_needs_follow_the_core_rule_and_the_game_region() {
        let bios = BiosRequirement::bundled().unwrap();
        let none = |_: &BiosRequirement| false;
        let fds = BiosRequirement::needed(
            &bios,
            "openemu.system.fds",
            SystemFileRule::All,
            "Super Mario Brothers 2 (Japan).fds",
            none,
        );
        assert_eq!(fds.len(), 1);
        assert_eq!(fds[0].file_name, "disksys.rom");
        assert_eq!(fds[0].md5, "CA30B50F880EB660A320674ED365EF7A");
        assert!(
            BiosRequirement::needed(
                &bios,
                "openemu.system.fds",
                SystemFileRule::All,
                "x.fds",
                |r| { r.file_name == "disksys.rom" }
            )
            .is_empty()
        );
        // A core with a built-in replacement never blocks.
        assert!(
            BiosRequirement::needed(
                &bios,
                "openemu.system.psx",
                SystemFileRule::Optional,
                "a.cue",
                none
            )
            .is_empty()
        );
        let names = |files: Vec<&BiosRequirement>| {
            files
                .iter()
                .map(|r| r.file_name.clone())
                .collect::<Vec<_>>()
        };
        let scd = |rom: &str| {
            names(BiosRequirement::needed(
                &bios,
                "openemu.system.scd",
                SystemFileRule::Any,
                rom,
                none,
            ))
        };
        assert_eq!(scd("Sonic CD (USA).cue"), ["BIOS_CD_U.bin"]);
        assert_eq!(scd("Sonic CD (Europe).cue"), ["BIOS_CD_E.bin"]);
        assert_eq!(scd("Sonic CD (Japan).cue"), ["BIOS_CD_J.bin"]);
        assert_eq!(scd("Sonic CD.cue").len(), 3);
        let psx = |rom: &str| {
            names(BiosRequirement::needed(
                &bios,
                "openemu.system.psx",
                SystemFileRule::Any,
                rom,
                none,
            ))
        };
        assert_eq!(
            psx("Game (USA, Europe).cue"),
            ["scph5501.bin", "scph5502.bin"]
        );
        let saturn = |rom: &str| {
            names(BiosRequirement::needed(
                &bios,
                "openemu.system.saturn",
                SystemFileRule::Any,
                rom,
                none,
            ))
        };
        assert_eq!(saturn("Game (Europe).cue"), ["mpr-17933.bin"]);
        assert_eq!(saturn("Game (Japan).cue"), ["sega_101.bin"]);
        // One installed file for the region is enough.
        assert!(
            BiosRequirement::needed(
                &bios,
                "openemu.system.scd",
                SystemFileRule::Any,
                "A (USA).cue",
                |r| { r.file_name == "BIOS_CD_U.bin" }
            )
            .is_empty()
        );
        // Every system in bios.json resolves under each rule.
        for requirement in &bios {
            let all = BiosRequirement::needed(
                &bios,
                &requirement.system_id,
                SystemFileRule::All,
                "g",
                none,
            );
            assert!(all.iter().any(|r| r.file_name == requirement.file_name));
            assert!(
                !BiosRequirement::needed(
                    &bios,
                    &requirement.system_id,
                    SystemFileRule::Any,
                    "g",
                    none
                )
                .is_empty()
            );
        }
    }

    #[test]
    fn bios_definitions_are_metadata_not_firmware() {
        let bios = BiosRequirement::bundled().unwrap();
        let psx = bios.iter().find(|b| b.file_name == "scph5501.bin").unwrap();
        assert_eq!(psx.md5, "490F666E1AFB15B7362B406ED1CEA246");
        assert_eq!(psx.system_id, "openemu.system.psx");
    }
}
