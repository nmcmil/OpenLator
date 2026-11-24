// SPDX-License-Identifier: BSD-3-Clause
use crate::{Result, invalid, paths::atomic_write};
use serde::{Deserialize, Serialize};
use std::{
    collections::BTreeMap,
    io::Read,
    path::{Path, PathBuf},
};

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(default, rename_all = "camelCase")]
pub struct Preferences {
    pub automatic_save_on_close: bool,
    pub pause_when_inactive: bool,
    pub hud_auto_hide: bool,
    /// Player window: any size (game centred) instead of the game's shape.
    pub free_window_shape: bool,
    /// 1 since quick saves: Pause When Inactive became on by default, so a file
    /// written before then reads it as on once; a later choice is kept.
    #[serde(default)]
    pub saves_revision: u32,
    /// Unknown controllers (SDL GUIDs) already offered "Set Up Buttons" once.
    #[serde(default)]
    pub controller_setup_offered: Vec<String>,
    #[serde(flatten)]
    pub additional: BTreeMap<String, serde_json::Value>,
}
impl Default for Preferences {
    fn default() -> Self {
        Self {
            automatic_save_on_close: true,
            pause_when_inactive: true,
            hud_auto_hide: true,
            free_window_shape: false,
            saves_revision: 1,
            controller_setup_offered: Vec::new(),
            additional: BTreeMap::new(),
        }
    }
}
pub struct Store {
    path: PathBuf,
    value: Preferences,
}
impl Store {
    pub fn load(path: &Path) -> Result<Self> {
        let value = match std::fs::File::open(path) {
            Ok(file) => {
                let mut bytes = Vec::new();
                file.take(64 * 1024 + 1).read_to_end(&mut bytes)?;
                if bytes.len() > 64 * 1024 {
                    return Err(invalid("Preferences file is too large."));
                }
                serde_json::from_slice(&bytes)?
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Preferences::default(),
            Err(e) => return Err(e.into()),
        };
        let mut value = value;
        if value.saves_revision < 1 {
            value.pause_when_inactive = true;
            value.saves_revision = 1;
        }
        Ok(Self {
            path: path.to_owned(),
            value,
        })
    }
    /// Remembers that an unknown controller was offered setup; bounded, oldest out.
    pub fn offered_controller(&mut self, guid: &str) -> Result<()> {
        if guid.is_empty() || guid.len() > 64 {
            return Err(invalid("Invalid controller identifier."));
        }
        if self
            .value
            .controller_setup_offered
            .iter()
            .any(|seen| seen == guid)
        {
            return Ok(());
        }
        self.update(|preferences| {
            let offered = &mut preferences.controller_setup_offered;
            offered.push(guid.into());
            let excess = offered.len().saturating_sub(64);
            offered.drain(..excess);
        })
    }
    pub fn snapshot(&self) -> &Preferences {
        &self.value
    }
    pub fn update(&mut self, change: impl FnOnce(&mut Preferences)) -> Result<()> {
        let mut next = self.value.clone();
        change(&mut next);
        atomic_write(&self.path, &serde_json::to_vec_pretty(&next)?)?;
        self.value = next;
        Ok(())
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn foundation_preferences_keep_values_and_unrecognized_future_keys() {
        let temp = crate::TestDirectory::new();
        let path = temp.0.join("preferences.json");
        std::fs::write(&path,br#"{"automaticSaveOnClose":false,"pauseWhenInactive":true,"hudAutoHide":false,"futureSetting":{"value":7}}"#).unwrap();
        let mut store = Store::load(&path).unwrap();
        assert!(!store.snapshot().automatic_save_on_close);
        assert!(store.snapshot().pause_when_inactive);
        assert!(!store.snapshot().free_window_shape);
        store
            .update(|prefs| {
                prefs.hud_auto_hide = true;
                prefs.free_window_shape = true;
            })
            .unwrap();
        let values: serde_json::Value =
            serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
        assert_eq!(values["futureSetting"]["value"], 7);
        assert_eq!(values["hudAutoHide"], true);
        assert_eq!(values["freeWindowShape"], true);
        assert!(Store::load(&path).unwrap().snapshot().free_window_shape);
    }
    #[test]
    fn pause_when_inactive_turns_on_once_for_earlier_files_and_then_sticks() {
        let temp = crate::TestDirectory::new();
        let path = temp.0.join("preferences.json");
        std::fs::write(&path, br#"{"pauseWhenInactive":false}"#).unwrap();
        let mut store = Store::load(&path).unwrap();
        assert!(store.snapshot().pause_when_inactive);
        store
            .update(|prefs| prefs.pause_when_inactive = false)
            .unwrap();
        assert!(!Store::load(&path).unwrap().snapshot().pause_when_inactive);
        std::fs::remove_file(&path).unwrap();
        assert!(Store::load(&path).unwrap().snapshot().pause_when_inactive);
    }
    #[test]
    fn failed_write_does_not_change_memory_or_replace_malformed_source() {
        let temp = crate::TestDirectory::new();
        let path = temp.0.join("preferences.json");
        std::fs::write(&path, b"{broken").unwrap();
        assert!(Store::load(&path).is_err());
        assert_eq!(std::fs::read(&path).unwrap(), b"{broken");
        std::fs::remove_file(&path).unwrap();
        let mut store = Store::load(&path).unwrap();
        std::fs::create_dir(&path).unwrap();
        assert!(store.update(|p| p.automatic_save_on_close = false).is_err());
        assert!(store.snapshot().automatic_save_on_close);
    }
    #[test]
    fn a_controller_is_offered_setup_once_and_the_list_stays_bounded() {
        let temp = crate::TestDirectory::new();
        let path = temp.0.join("preferences.json");
        let mut store = Store::load(&path).unwrap();
        store.offered_controller("03000000aaaa").unwrap();
        store.offered_controller("03000000aaaa").unwrap();
        assert_eq!(store.snapshot().controller_setup_offered, ["03000000aaaa"]);
        for index in 0..70 {
            store.offered_controller(&format!("pad-{index}")).unwrap();
        }
        let offered = &Store::load(&path)
            .unwrap()
            .snapshot()
            .controller_setup_offered
            .clone();
        assert_eq!(offered.len(), 64);
        assert_eq!(offered.last().unwrap(), "pad-69");
        assert!(store.offered_controller("").is_err());
    }
}
