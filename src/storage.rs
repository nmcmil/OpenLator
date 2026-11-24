// SPDX-License-Identifier: BSD-3-Clause
//! A same-directory, privately staged file. Publication follows successful
//! serialization/encoding and fsync; failures never replace the previous file.
use crate::{Result, invalid, new_id};
use std::{
    fs::{File, OpenOptions},
    path::{Path, PathBuf},
};
pub(crate) struct AtomicFile {
    file: File,
    temporary: PathBuf,
    destination: PathBuf,
}
impl AtomicFile {
    pub(crate) fn new(destination: &Path) -> Result<Self> {
        let parent = destination
            .parent()
            .filter(|p| !p.as_os_str().is_empty())
            .ok_or_else(|| invalid("Destination needs a parent directory."))?;
        std::fs::create_dir_all(parent)?;
        let temporary = parent.join(format!(".openemu-{}.tmp", new_id()));
        let mut options = OpenOptions::new();
        options.write(true).create_new(true);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.mode(0o600);
        }
        let file = options.open(&temporary)?;
        Ok(Self {
            file,
            temporary,
            destination: destination.to_owned(),
        })
    }
    pub(crate) fn writer(&mut self) -> &mut File {
        &mut self.file
    }
    pub(crate) fn publish(self) -> Result<()> {
        self.file.sync_all()?;
        std::fs::rename(&self.temporary, &self.destination)?;
        File::open(self.destination.parent().unwrap())?.sync_all()?;
        Ok(())
    }
}
impl Drop for AtomicFile {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.temporary);
    }
}
