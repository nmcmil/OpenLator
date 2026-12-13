// SPDX-License-Identifier: BSD-3-Clause
//! The game's own save: cartridge SRAM, EEPROM or flash, or the system's memory
//! card, one slot per game file. The core holds the bytes while it runs; this
//! file owns them on disk. Every write is staged and published atomically, and
//! the copy it replaces is kept beside it as `.bak`.
use crate::{Result, domain::Rom, invalid, paths::Paths, storage::AtomicFile};
use serde::{Deserialize, Serialize};
use std::{
    io::{Read, Write},
    path::{Path, PathBuf},
    time::SystemTime,
};

const LIMIT: u64 = crate::core::MAX_HARDWARE_SAVE_BYTES as u64;

#[derive(Clone, Debug)]
pub struct HardwareSave {
    path: PathBuf,
    /// Where earlier versions kept this game's save: beside the game file,
    /// `.srm` (libretro and bsnes bridges) or `.sav` (mGBA).
    legacy: Vec<PathBuf>,
    label: Option<Label>,
}

/// `<ROM id>.json` beside a save: whose it is. The id alone says nothing once the
/// library that gave it is gone.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub(crate) struct Label {
    #[serde(rename = "romMD5")]
    pub rom_md5: String,
    #[serde(rename = "gameID")]
    pub game_id: Option<String>,
}

/// The id of a ROM, as a name in the folder has it.
fn rom_id(name: &str) -> Option<String> {
    uuid::Uuid::parse_str(name).ok()?;
    Some(name.to_owned())
}
fn names(folder: &Path) -> Vec<String> {
    let entries = std::fs::read_dir(folder).into_iter().flatten().flatten();
    let mut names: Vec<String> = entries
        .filter_map(|e| e.file_name().into_string().ok())
        .collect();
    names.sort();
    names
}
/// Every battery save in the folder: ROM id, the file that holds it, its time.
pub(crate) fn all(folder: &Path) -> Vec<(String, PathBuf, SystemTime)> {
    let mut out: Vec<(String, PathBuf, SystemTime)> = Vec::new();
    // In order, so a save comes before its ".bak", which counts only without it.
    for name in names(folder) {
        let stem = name.strip_suffix(".bak").unwrap_or(&name);
        let Some(id) = stem.strip_suffix(".sav").and_then(rom_id) else {
            continue;
        };
        let path = folder.join(&name);
        if out.last().is_none_or(|last| last.0 != id) {
            if let Some(time) = written(&path) {
                out.push((id, path, time));
            }
        }
    }
    out
}
pub(crate) fn labels(folder: &Path) -> Vec<(String, Label)> {
    names(folder)
        .iter()
        .filter_map(|name| {
            let id = rom_id(name.strip_suffix(".json")?)?;
            let label = serde_json::from_slice(&read(&folder.join(name)).ok()?).ok()?;
            Some((id, label))
        })
        .collect()
}
/// When a save was written; `None` for no file or an empty one.
fn written(path: &Path) -> Option<SystemTime> {
    let metadata = std::fs::metadata(path).ok()?;
    (metadata.is_file() && metadata.len() > 0)
        .then(|| metadata.modified().ok())
        .flatten()
}

impl HardwareSave {
    pub fn for_rom(paths: &Paths, rom: &Rom) -> Self {
        let slot = paths.battery_saves().join(format!("{}.sav", rom.id));
        let mut this = Self::new(slot, &rom.file_path);
        this.label = Some(Label {
            rom_md5: rom.md5.to_ascii_uppercase(),
            game_id: Some(rom.game_id.clone()),
        });
        this
    }
    pub fn new(path: PathBuf, game: &Path) -> Self {
        let legacy = ["srm", "sav"]
            .into_iter()
            .map(|extension| game.with_extension(extension))
            .filter(|candidate| candidate != game)
            .collect();
        Self {
            path,
            legacy,
            label: None,
        }
    }
    /// Notes whose save this is, where that is not noted yet. Missing it costs
    /// nothing now, so a failure is none of the save's.
    pub(crate) fn label(&self) {
        let Some(label) = self.label.as_ref().filter(|l| !l.rom_md5.is_empty()) else {
            return;
        };
        let path = self.path.with_extension("json");
        let noted = std::fs::read(&path).ok();
        if noted.is_none_or(|bytes| serde_json::from_slice::<Label>(&bytes).is_err()) {
            if let Ok(bytes) = serde_json::to_vec(label) {
                let _ = std::fs::write(&path, bytes);
            }
        }
    }
    /// Takes a copy of a save of the same game, with its time, when there is
    /// nothing here yet. Says whether it did.
    pub(crate) fn adopt(&self, other: &Path) -> Result<bool> {
        let mut places = self.legacy.iter().chain([&self.path]);
        if places.any(|path| written(path).is_some()) || written(&self.backup()).is_some() {
            return Ok(false);
        }
        let bytes = read(other)?;
        if bytes.is_empty() {
            return Ok(false);
        }
        self.publish(&bytes, Some(std::fs::metadata(other)?.modified()?))?;
        Ok(true)
    }
    pub fn path(&self) -> &Path {
        &self.path
    }
    fn backup(&self) -> PathBuf {
        let mut name = self.path.as_os_str().to_owned();
        name.push(".bak");
        PathBuf::from(name)
    }

    /// When the game last wrote its save, or `None` when it has never saved.
    /// Looks in the same order as `load`.
    pub fn modified(&self) -> Option<SystemTime> {
        written(&self.path)
            .or_else(|| self.beside().find_map(|path| written(path)))
            .or_else(|| written(&self.backup()))
    }

    /// The files beside the game that go before `.bak`, for a slot that is gone.
    /// Next to a `.bak` only one that is strictly newer: an interrupted write
    /// leaves the last complete save there, and an import is as old as its file.
    fn beside(&self) -> impl Iterator<Item = &PathBuf> {
        let copy = written(&self.backup());
        let gone = !self.path.exists();
        self.legacy.iter().filter(move |path| {
            gone && copy.is_none_or(|copy| written(path).is_some_and(|time| time > copy))
        })
    }

    /// The saved bytes, empty when the game has none yet. Without a slot file a
    /// save beside the game, left by an earlier version or put there since, is
    /// copied into the slot, keeping its time; the original stays where it was.
    /// When `.bak` is as new it is the save instead.
    pub fn load(&self) -> Result<Vec<u8>> {
        let some = |path: &Path| match read(path) {
            Ok(bytes) => Ok(Some(bytes)),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(None),
            Err(error) => Err(error),
        };
        let current = some(&self.path)?;
        if let Some(bytes) = current.as_ref().filter(|b| !b.is_empty()) {
            return Ok(bytes.clone());
        }
        // One that is there but cannot be read is an error, not "no save".
        let copy = some(&self.backup())?.unwrap_or_default();
        if current.is_none() {
            if let Some((beside, bytes)) = self
                .beside()
                .find_map(|path| read(path).ok().filter(|b| !b.is_empty()).map(|b| (path, b)))
                .filter(|(_, bytes)| *bytes != copy)
            {
                let time = std::fs::metadata(beside)?.modified()?;
                self.publish(&bytes, Some(time))?;
                return Ok(bytes);
            }
        }
        Ok(copy)
    }

    /// Replace the save. The previous copy becomes `.bak`; a failure at any
    /// point leaves either the old save or the new one complete on disk.
    pub fn persist(&self, bytes: &[u8]) -> Result<()> {
        if bytes.is_empty() || bytes.len() as u64 > LIMIT {
            return Err(invalid("Invalid hardware save size."));
        }
        self.publish(bytes, None)
    }

    /// Gives `.bak` a name no write takes, so the save not imported stays.
    fn set_aside(&self) -> Result<()> {
        let copy = self.backup();
        if written(&copy).is_some() {
            let name = |n: u32| {
                let mut name = copy.as_os_str().to_owned();
                name.push(format!(".{n}"));
                PathBuf::from(name)
            };
            let free = (1..).map(name).find(|p| p.symlink_metadata().is_err());
            std::fs::rename(&copy, free.ok_or_else(|| invalid("No name is free."))?)?;
        }
        Ok(())
    }

    /// `time` is that of an imported file.
    fn publish(&self, bytes: &[u8], time: Option<SystemTime>) -> Result<()> {
        let mut staged = AtomicFile::new(&self.path)?;
        staged.writer().write_all(bytes)?;
        if let Some(time) = time {
            staged.writer().set_modified(time)?;
        }
        // On disk before the old one moves, so a full disk fails here.
        staged.writer().sync_all()?;
        if time.is_some() {
            self.set_aside()?;
        }
        // An emptied file never takes the place of the last complete copy.
        if std::fs::metadata(&self.path).is_ok_and(|m| m.len() > 0) {
            std::fs::rename(&self.path, self.backup())?;
        }
        staged.publish()?;
        self.label();
        Ok(())
    }
}

fn read(path: &Path) -> std::io::Result<Vec<u8>> {
    let file = std::fs::File::open(path)?;
    if !file.metadata()?.is_file() {
        return Err(std::io::Error::other("not a regular file"));
    }
    let mut bytes = Vec::new();
    file.take(LIMIT + 1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 > LIMIT {
        return Err(std::io::Error::other("hardware save is too large"));
    }
    Ok(bytes)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    fn slot(root: &Path) -> HardwareSave {
        HardwareSave::new(
            root.join("Battery Saves/rom.sav"),
            &root.join("ROMs/Game.gba"),
        )
    }

    #[test]
    fn empty_slot_has_no_save_and_no_time() {
        let root = crate::TestDirectory::new();
        let save = slot(&root.0);
        assert!(save.load().unwrap().is_empty());
        assert!(save.modified().is_none());
    }

    #[test]
    fn persist_is_atomic_and_keeps_the_previous_copy() {
        let root = crate::TestDirectory::new();
        let save = slot(&root.0);
        save.persist(b"first").unwrap();
        assert!(!save.backup().exists());
        save.persist(b"second").unwrap();
        assert_eq!(std::fs::read(save.path()).unwrap(), b"second");
        assert_eq!(std::fs::read(save.backup()).unwrap(), b"first");
        assert_eq!(save.load().unwrap(), b"second");
        // No staging file is left behind.
        let names: Vec<_> = std::fs::read_dir(save.path().parent().unwrap())
            .unwrap()
            .map(|e| e.unwrap().file_name().into_string().unwrap())
            .collect();
        assert_eq!(names.len(), 2, "{names:?}");
        assert!(save.persist(b"").is_err());
    }

    #[test]
    fn interrupted_publish_falls_back_to_the_backup() {
        let root = crate::TestDirectory::new();
        let save = slot(&root.0);
        save.persist(b"first").unwrap();
        save.persist(b"second").unwrap();
        // A crash after the rename to .bak and before the new file landed.
        std::fs::remove_file(save.path()).unwrap();
        assert_eq!(save.load().unwrap(), b"first");
        // A truncated main copy also yields the backup.
        std::fs::write(save.path(), b"").unwrap();
        assert_eq!(save.load().unwrap(), b"first");
    }

    /// A slot that is gone, its `.bak`, and a file beside the game `ahead` of it.
    fn slot_gone(root: &Path, ahead: i64) -> (HardwareSave, PathBuf) {
        let save = slot(root);
        save.persist(b"copy").unwrap();
        std::fs::rename(save.path(), save.backup()).unwrap();
        let beside = root.join("ROMs/Game.sav");
        std::fs::create_dir_all(beside.parent().unwrap()).unwrap();
        std::fs::write(&beside, b"put there").unwrap();
        let time = std::time::UNIX_EPOCH + Duration::from_secs(1_700_000_000);
        for (path, at) in [(save.backup(), 0), (beside.clone(), ahead)] {
            let at = time + Duration::from_secs(3600) - Duration::from_secs((3600 - at) as u64);
            let file = std::fs::File::options().write(true).open(path).unwrap();
            file.set_modified(at).unwrap();
        }
        (save, beside)
    }
    fn files(folder: &Path) -> Vec<Vec<u8>> {
        let all = std::fs::read_dir(folder).unwrap();
        all.map(|e| std::fs::read(e.unwrap().path()).unwrap())
            .collect()
    }

    #[test]
    fn a_newer_save_beside_the_game_comes_before_the_copy_and_destroys_nothing() {
        for rounds in 1..3 {
            let root = crate::TestDirectory::new();
            let mut aside: Vec<&[u8]> = Vec::new();
            for round in 0..rounds {
                let (save, beside) = slot_gone(&root.0, 2);
                let time = std::fs::metadata(&beside).unwrap().modified().unwrap();
                assert_eq!(save.modified(), Some(time));
                assert_eq!(save.load().unwrap(), b"put there");
                assert_eq!(save.modified(), Some(time), "round {round}");
                assert_eq!(std::fs::read(&beside).unwrap(), b"put there");
                for bytes in [b"one", b"two", b"six"] {
                    save.persist(bytes).unwrap();
                }
                aside.push(b"copy");
                let left = files(save.path().parent().unwrap());
                let kept = left.iter().filter(|b| *b == b"copy").count();
                assert_eq!(kept, aside.len(), "the copy not taken is still there");
                std::fs::remove_file(save.path()).unwrap();
            }
        }
    }

    #[test]
    fn a_save_beside_the_game_that_is_not_newer_stays_there() {
        // As old as the copy is no proof: times are whole seconds on some disks.
        for ahead in [0, -3600] {
            let root = crate::TestDirectory::new();
            let (save, beside) = slot_gone(&root.0, ahead);
            assert_eq!(save.load().unwrap(), b"copy");
            let time = std::fs::metadata(save.backup()).unwrap().modified();
            assert_eq!(save.modified(), time.ok());
            for bytes in [b"one", b"two", b"six"] {
                save.persist(bytes).unwrap();
            }
            assert_eq!(std::fs::read(&beside).unwrap(), b"put there");
        }
    }

    #[test]
    fn legacy_save_beside_the_game_is_imported_with_its_time() {
        let root = crate::TestDirectory::new();
        std::fs::create_dir_all(root.0.join("ROMs")).unwrap();
        let legacy = root.0.join("ROMs/Game.sav");
        std::fs::write(&legacy, b"pokemon").unwrap();
        let then = SystemTime::now() - Duration::from_secs(86_400);
        std::fs::File::options()
            .write(true)
            .open(&legacy)
            .unwrap()
            .set_modified(then)
            .unwrap();
        let save = slot(&root.0);
        assert_eq!(save.modified().unwrap(), then);
        assert_eq!(save.load().unwrap(), b"pokemon");
        assert_eq!(std::fs::read(save.path()).unwrap(), b"pokemon");
        assert_eq!(save.modified().unwrap(), then);
        assert!(legacy.exists(), "the original stays in place");
        // Once the slot exists the legacy file is never read again.
        std::fs::write(&legacy, b"stale").unwrap();
        assert_eq!(save.load().unwrap(), b"pokemon");
    }
}
