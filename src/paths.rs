// SPDX-License-Identifier: BSD-3-Clause
use crate::Result;
use std::collections::HashMap;
use std::path::{Path, PathBuf};

/// The profile folder name under each XDG base directory.
pub const PROFILE: &str = "openlator";

#[derive(Debug, Clone, PartialEq)]
pub struct Paths {
    pub data: PathBuf,
    pub config: PathBuf,
    pub cache: PathBuf,
    pub system_data: Vec<PathBuf>,
}

impl Paths {
    pub fn current() -> Result<Self> {
        let environment = std::env::vars_os().collect();
        let home = std::env::var_os("HOME").ok_or_else(|| crate::invalid("HOME is not set"))?;
        if !Path::new(&home).is_absolute() {
            return Err(crate::invalid("HOME must be an absolute path"));
        }
        Ok(Self::from_os_environment(&environment, Path::new(&home)))
    }

    pub fn from_environment(environment: &HashMap<String, String>, home: &Path) -> Self {
        Self::from_os_environment(
            &environment
                .iter()
                .map(|(key, value)| (key.into(), value.into()))
                .collect(),
            home,
        )
    }

    fn from_os_environment(
        environment: &HashMap<std::ffi::OsString, std::ffi::OsString>,
        home: &Path,
    ) -> Self {
        let directory = |key: &str, fallback: &str| {
            environment
                .get(std::ffi::OsStr::new(key))
                .map(PathBuf::from)
                .filter(|p| p.is_absolute())
                .unwrap_or_else(|| home.join(fallback))
                .join(PROFILE)
        };
        let configured = environment
            .get(std::ffi::OsStr::new("XDG_DATA_DIRS"))
            .filter(|s| !s.is_empty())
            .map(std::ffi::OsString::as_os_str)
            .unwrap_or_else(|| std::ffi::OsStr::new("/usr/local/share:/usr/share"));
        Self {
            data: directory("XDG_DATA_HOME", ".local/share"),
            config: directory("XDG_CONFIG_HOME", ".config"),
            cache: directory("XDG_CACHE_HOME", ".cache"),
            system_data: std::env::split_paths(configured)
                .filter(|p| p.is_absolute())
                .collect(),
        }
    }

    pub fn database(&self) -> PathBuf {
        self.data.join("Library.sqlite3")
    }
    pub fn roms(&self) -> PathBuf {
        self.data.join("ROMs")
    }
    pub fn artwork(&self) -> PathBuf {
        self.data.join("Artwork")
    }
    pub fn saves(&self) -> PathBuf {
        self.data.join("Save States")
    }
    pub fn battery_saves(&self) -> PathBuf {
        self.data.join("Battery Saves")
    }
    pub fn screenshots(&self) -> PathBuf {
        self.data.join("Screenshots")
    }
    /// Copies of the library, each made before a repair changed it.
    pub fn library_copies(&self) -> PathBuf {
        self.data.join("Library Copies")
    }
    pub fn bios(&self) -> PathBuf {
        self.data.join("BIOS")
    }

    pub fn core_directories(&self) -> Vec<PathBuf> {
        std::iter::once(self.data.join("Cores"))
            .chain(
                self.system_data
                    .iter()
                    .map(|p| p.join(PROFILE).join("Cores")),
            )
            .collect()
    }

    pub fn create(&self) -> Result<()> {
        for path in [&self.data, &self.config, &self.cache] {
            std::fs::create_dir_all(path)?;
        }
        for name in [
            "ROMs",
            "Artwork",
            "Screenshots",
            "Save States",
            "Battery Saves",
            "BIOS",
            "Cores",
            "Metadata",
        ] {
            std::fs::create_dir_all(self.data.join(name))?;
        }
        Ok(())
    }
}

/// Where a stored path is on this device. The library keeps full paths, so one
/// from a device with another home folder names files that are here, in the same
/// place below the profile.
pub(crate) fn local(root: &Path, stored: PathBuf) -> PathBuf {
    if stored.starts_with(root) || stored.exists() {
        return stored;
    }
    let parts: Vec<_> = stored.components().collect();
    let folders = ["ROMs", "Save States", "Screenshots"];
    let below = parts.windows(2).rposition(|pair| {
        pair[0].as_os_str() == PROFILE && folders.iter().any(|f| pair[1].as_os_str() == *f)
    });
    let Some(below) = below.map(|at| &parts[at + 1..]) else {
        return stored;
    };
    let plain = |part: &std::path::Component| matches!(part, std::path::Component::Normal(_));
    let here = root.join(below.iter().collect::<PathBuf>());
    if below.iter().all(plain) && here.exists() {
        here
    } else {
        stored
    }
}

/// Durable same-directory replacement. The caller owns the destination; this
/// never follows an existing temporary file or writes through another profile.
pub fn atomic_write(path: &Path, bytes: &[u8]) -> Result<()> {
    use std::io::Write;
    let mut output = crate::storage::AtomicFile::new(path)?;
    output.writer().write_all(bytes)?;
    output.publish()
}

/// The recovered database uses SQLite TEXT paths. Refuse an unrepresentable
/// filename before a transaction writes anything, rather than changing its bytes.
pub(crate) fn database_path(path: &Path) -> Result<&str> {
    path.to_str().ok_or_else(||crate::invalid("This filename cannot be represented in the library database. Rename it to valid UTF-8 and try again."))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preserves_non_utf8_xdg_directories_without_environment_panics() {
        use std::{ffi::OsString, os::unix::ffi::OsStringExt};
        let raw = OsString::from_vec(b"/private/invalid-\xff".to_vec());
        let environment = HashMap::from([(OsString::from("XDG_CONFIG_HOME"), raw.clone())]);
        let paths = Paths::from_os_environment(&environment, Path::new("/var/test-home"));
        assert_eq!(paths.config, PathBuf::from(raw).join("openlator"));
    }
    #[test]
    fn honors_absolute_xdg_paths_and_core_precedence() {
        let env = HashMap::from([
            ("XDG_DATA_HOME".into(), "/data".into()),
            ("XDG_CONFIG_HOME".into(), "/config".into()),
            ("XDG_CACHE_HOME".into(), "/cache".into()),
            ("XDG_DATA_DIRS".into(), "/first:relative:/second".into()),
        ]);
        let paths = Paths::from_environment(&env, Path::new("/var/test-home"));
        assert_eq!(
            paths.database(),
            Path::new("/data/openlator/Library.sqlite3")
        );
        assert_eq!(paths.config, Path::new("/config/openlator"));
        assert_eq!(paths.cache, Path::new("/cache/openlator"));
        assert_eq!(
            paths.core_directories(),
            vec![
                PathBuf::from("/data/openlator/Cores"),
                PathBuf::from("/first/openlator/Cores"),
                PathBuf::from("/second/openlator/Cores"),
            ]
        );
    }
    #[test]
    fn rejects_relative_xdg_overrides() {
        let paths = Paths::from_environment(
            &HashMap::from([("XDG_DATA_HOME".into(), "relative".into())]),
            Path::new("/var/test-home"),
        );
        assert_eq!(
            paths.data,
            Path::new("/var/test-home/.local/share/openlator")
        );
    }
    #[test]
    fn atomic_replace_preserves_complete_contents() {
        let temp = crate::TestDirectory::new();
        let path = temp.0.join("config/settings.json");
        atomic_write(&path, b"before").unwrap();
        atomic_write(&path, b"after").unwrap();
        assert_eq!(std::fs::read(path).unwrap(), b"after");
        assert_eq!(std::fs::read_dir(temp.0.join("config")).unwrap().count(), 1);
    }
}
