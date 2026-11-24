// SPDX-License-Identifier: BSD-3-Clause
//! The profile lock precedes database recovery and spans every worker lifetime.
//! D-Bus identity alone cannot protect one profile across separate login buses.
use crate::{Result, native_raw as raw, paths::Paths};
use std::{
    ffi::CString,
    os::{
        fd::{FromRawFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
};
pub struct ProfileLock {
    _descriptor: OwnedFd,
}
impl ProfileLock {
    pub fn acquire(paths: &Paths) -> Result<Option<Self>> {
        std::fs::create_dir_all(&paths.data)?;
        let path = CString::new(paths.data.join(".instance.lock").as_os_str().as_bytes())?;
        // SAFETY: C borrows the terminated path and transfers a new descriptor
        // only on success. It closes every descriptor on busy/error paths.
        match unsafe { raw::oe_linux_platform_lock_profile(path.as_ptr()) } {
            -1 => Ok(None),
            -2 => Err(std::io::Error::last_os_error().into()),
            descriptor => {
                // SAFETY: successful native call transfers one open descriptor;
                // this unique owner closes it, releasing flock on every exit.
                let descriptor = unsafe { OwnedFd::from_raw_fd(descriptor) };
                Ok(Some(Self {
                    _descriptor: descriptor,
                }))
            }
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn profile_excludes_another_owner_and_unlocks_without_removing_file() {
        let directory = crate::TestDirectory::new();
        let paths = Paths {
            data: directory.0.join("data"),
            config: directory.0.join("config"),
            cache: directory.0.join("cache"),
            system_data: Vec::new(),
        };
        let first = ProfileLock::acquire(&paths).unwrap().unwrap();
        assert!(ProfileLock::acquire(&paths).unwrap().is_none());
        assert!(!paths.database().exists());
        drop(first);
        assert!(paths.data.join(".instance.lock").is_file());
        assert!(ProfileLock::acquire(&paths).unwrap().is_some());
    }
    #[test]
    fn lock_does_not_follow_symlinks_or_accept_a_directory() {
        let directory = crate::TestDirectory::new();
        let paths = Paths {
            data: directory.0.join("data"),
            config: directory.0.join("config"),
            cache: directory.0.join("cache"),
            system_data: Vec::new(),
        };
        std::fs::create_dir(&paths.data).unwrap();
        let target = directory.0.join("untouched");
        std::fs::write(&target, b"existing").unwrap();
        let lock = paths.data.join(".instance.lock");
        std::os::unix::fs::symlink(&target, &lock).unwrap();
        assert!(ProfileLock::acquire(&paths).is_err());
        assert_eq!(std::fs::read(target).unwrap(), b"existing");
        std::fs::remove_file(&lock).unwrap();
        std::fs::create_dir(&lock).unwrap();
        assert!(ProfileLock::acquire(&paths).is_err());
    }
}
