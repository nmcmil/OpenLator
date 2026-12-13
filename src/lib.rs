// SPDX-License-Identifier: BSD-3-Clause
pub mod archive;
pub mod assets;
pub mod cancellation;
pub mod core;
pub mod core_registry;
pub mod domain;
pub mod export;
pub mod hardware_save;
pub mod hashing;
pub mod import_queue;
pub mod importer;
pub mod input;
pub mod launch;
pub mod library_worker;
pub mod metadata;
pub mod paths;
pub mod repair;
pub mod repository;
#[cfg(feature = "native-ui")]
pub mod skins;
pub mod state;
mod storage;

pub type Error = Box<dyn std::error::Error + Send + Sync>;
pub type Result<T> = std::result::Result<T, Error>;

pub fn invalid(message: impl Into<String>) -> Error {
    std::io::Error::new(std::io::ErrorKind::InvalidData, message.into()).into()
}

pub fn new_id() -> String {
    // Foundation's UUID.uuidString, and thus existing SQLite keys, use uppercase.
    uuid::Uuid::new_v4().to_string().to_uppercase()
}

pub fn now() -> f64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs_f64()
}

#[cfg(test)]
pub(crate) struct TestDirectory(pub std::path::PathBuf);

#[cfg(test)]
impl TestDirectory {
    pub fn new() -> Self {
        let path = std::env::temp_dir().join(format!("openemu-test-{}", new_id()));
        std::fs::create_dir_all(&path).unwrap();
        Self(path)
    }
}

#[cfg(test)]
impl Drop for TestDirectory {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

#[cfg(feature = "native-ui")]
#[rustfmt::skip]
pub(crate) mod native_raw;

pub mod session;

#[cfg(feature = "native-ui")]
pub mod native;

#[cfg(feature = "native-ui")]
pub mod native_skin;

pub mod video;

#[cfg(feature = "native-ui")]
pub mod media;

pub mod preferences;

pub mod default_bindings;

/// Controller slots and hot-plug decisions; pure, so tested without SDL.
pub mod controllers;

#[cfg(feature = "native-ui")]
pub mod gamepads;

#[cfg(feature = "native-ui")]
pub mod http;

#[cfg(feature = "native-ui")]
pub mod application;

#[cfg(feature = "native-ui")]
mod profile_lock;

#[cfg(feature = "native-ui")]
pub mod navigation;
