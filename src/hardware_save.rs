// SPDX-License-Identifier: BSD-3-Clause
//! The game's own save: cartridge SRAM, EEPROM or flash, or the system's memory
//! card, one slot per game file. The core holds the bytes while it runs; this
//! file owns them on disk. Every write is staged and published atomically, and
//! the copy it replaces is kept beside it as `.bak`.
use crate::{Result, domain::Rom, invalid, paths::Paths, storage::AtomicFile};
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
}

impl HardwareSave {
    pub fn for_rom(paths: &Paths, rom: &Rom) -> Self {
        Self::new(
            paths.battery_saves().join(format!("{}.sav", rom.id)),
            &rom.file_path,
        )
    }
    pub fn new(path: PathBuf, game: &Path) -> Self {
        let legacy = ["srm", "sav"]
            .into_iter()
            .map(|extension| game.with_extension(extension))
            .filter(|candidate| candidate != game)
            .collect();
        Self { path, legacy }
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
    pub fn modified(&self) -> Option<SystemTime> {
        std::iter::once(&self.path)
            .chain(if self.path.exists() {
                [].iter()
            } else {
                self.legacy.iter()
            })
            .find_map(|path| {
                let metadata = std::fs::metadata(path).ok()?;
                (metadata.is_file() && metadata.len() > 0)
                    .then(|| metadata.modified().ok())
                    .flatten()
            })
    }

    /// The saved bytes, empty when the game has none yet. A save left by an
    /// earlier version beside the game file is copied into the slot first,
    /// keeping its time; the original stays where it was.
    pub fn load(&self) -> Result<Vec<u8>> {
        if !self.path.exists() {
            if let Some((legacy, bytes)) = self
                .legacy
                .iter()
                .find_map(|path| read(path).ok().filter(|b| !b.is_empty()).map(|b| (path, b)))
            {
                let time = std::fs::metadata(legacy)?.modified()?;
                self.publish(&bytes, Some(time))?;
                return Ok(bytes);
            }
        }
        match read(&self.path) {
            Ok(bytes) if !bytes.is_empty() => Ok(bytes),
            // Interrupted between keeping the backup and publishing: the backup
            // is the last complete save.
            Ok(_) => Ok(read(&self.backup()).unwrap_or_default()),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
                match read(&self.backup()) {
                    Ok(bytes) => Ok(bytes),
                    Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(Vec::new()),
                    Err(error) => Err(error.into()),
                }
            }
            Err(error) => Err(error.into()),
        }
    }

    /// Replace the save. The previous copy becomes `.bak`; a failure at any
    /// point leaves either the old save or the new one complete on disk.
    pub fn persist(&self, bytes: &[u8]) -> Result<()> {
        if bytes.is_empty() || bytes.len() as u64 > LIMIT {
            return Err(invalid("Invalid hardware save size."));
        }
        self.publish(bytes, None)
    }

    fn publish(&self, bytes: &[u8], time: Option<SystemTime>) -> Result<()> {
        let mut staged = AtomicFile::new(&self.path)?;
        staged.writer().write_all(bytes)?;
        if let Some(time) = time {
            staged.writer().set_modified(time)?;
        }
        if self.path.exists() {
            std::fs::rename(&self.path, self.backup())?;
        }
        staged.publish()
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
