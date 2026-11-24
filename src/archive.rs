// SPDX-License-Identifier: BSD-3-Clause
use crate::{Result, invalid};
#[cfg(unix)]
use std::os::unix::ffi::OsStrExt;
use std::{
    collections::BTreeSet,
    ffi::{CStr, CString, c_char, c_int, c_uint, c_void},
    fs::OpenOptions,
    io::Write,
    path::{Path, PathBuf},
};

const MAX_ENTRY_SIZE: u64 = 16 * 1024 * 1024 * 1024;
const MAX_HEADERS: usize = 100_000;

#[link(name = "archive")]
unsafe extern "C" {
    fn archive_read_new() -> *mut c_void;
    fn archive_read_support_filter_all(archive: *mut c_void) -> c_int;
    fn archive_read_support_format_all(archive: *mut c_void) -> c_int;
    fn archive_read_open_filename(archive: *mut c_void, path: *const c_char, block: usize)
    -> c_int;
    fn archive_read_next_header(archive: *mut c_void, entry: *mut *mut c_void) -> c_int;
    fn archive_entry_pathname(entry: *mut c_void) -> *const c_char;
    fn archive_entry_size(entry: *mut c_void) -> i64;
    fn archive_entry_filetype(entry: *mut c_void) -> c_uint;
    fn archive_entry_symlink(entry: *mut c_void) -> *const c_char;
    fn archive_entry_hardlink(entry: *mut c_void) -> *const c_char;
    fn archive_read_data(archive: *mut c_void, buffer: *mut c_void, size: usize) -> isize;
    fn archive_read_data_skip(archive: *mut c_void) -> c_int;
    fn archive_error_string(archive: *mut c_void) -> *const c_char;
    fn archive_read_free(archive: *mut c_void) -> c_int;
}

#[derive(Debug, Clone, PartialEq)]
pub struct Entry {
    pub index: usize,
    pub path: String,
    pub size: i64,
}
struct Archive(*mut c_void);

impl Archive {
    fn open(path: &Path) -> Result<Self> {
        let path = CString::new(path.as_os_str().as_bytes())?;
        // SAFETY: libarchive creates the opaque handle; RAII frees it on every path.
        let pointer = unsafe { archive_read_new() };
        if pointer.is_null() {
            return Err(invalid("Could not allocate archive reader."));
        }
        let archive = Self(pointer);
        // SAFETY: handle is live and path is a terminated CString for this call.
        unsafe {
            archive_read_support_filter_all(pointer);
            archive_read_support_format_all(pointer);
            if archive_read_open_filename(pointer, path.as_ptr(), 128 * 1024) != 0 {
                return Err(archive.error());
            }
        }
        Ok(archive)
    }
    fn error(&self) -> crate::Error {
        // SAFETY: error string belongs to this live reader and is copied before another call.
        let pointer = unsafe { archive_error_string(self.0) };
        let message = if pointer.is_null() {
            "Unknown archive error".into()
        } else {
            // SAFETY: libarchive returns a terminated diagnostic or NULL (checked above).
            unsafe { CStr::from_ptr(pointer) }
                .to_string_lossy()
                .into_owned()
        };
        invalid(message)
    }
    fn next(&mut self) -> Result<Option<(*mut c_void, String)>> {
        let mut entry = std::ptr::null_mut();
        // SAFETY: reader and output pointer are valid; returned entry is borrowed until next().
        let status = unsafe { archive_read_next_header(self.0, &mut entry) };
        if status == 1 {
            return Ok(None);
        }
        if status != 0 || entry.is_null() {
            return Err(self.error());
        }
        // SAFETY: the entry was returned by the successful header call above.
        let pointer = unsafe { archive_entry_pathname(entry) };
        if pointer.is_null() {
            return Err(invalid("Archive entry has no path."));
        }
        // SAFETY: libarchive owns this terminated path until the next reader call.
        let path = unsafe { CStr::from_ptr(pointer) }.to_str()?.to_string();
        if path.len() > 4096 {
            return Err(invalid("Archive path is too long."));
        }
        Ok(Some((entry, path)))
    }
}

impl Drop for Archive {
    fn drop(&mut self) {
        // SAFETY: this RAII owner is the only owner of the live reader.
        unsafe {
            archive_read_free(self.0);
        }
    }
}

fn regular(entry: *mut c_void) -> bool {
    // SAFETY: only called with the current entry from Archive::next(), before advancing it.
    unsafe {
        archive_entry_filetype(entry) == 0o100000
            && archive_entry_symlink(entry).is_null()
            && archive_entry_hardlink(entry).is_null()
    }
}

pub fn entries(path: &Path, supported: &BTreeSet<String>) -> Result<Vec<Entry>> {
    entries_cancellable(
        path,
        supported,
        &crate::cancellation::Cancellation::default(),
    )
}
pub fn entries_cancellable(
    path: &Path,
    supported: &BTreeSet<String>,
    cancellation: &crate::cancellation::Cancellation,
) -> Result<Vec<Entry>> {
    listed(path, Some(supported), cancellation)
}
/// Every regular file in the archive, whatever its name.
pub fn regular_entries_cancellable(
    path: &Path,
    cancellation: &crate::cancellation::Cancellation,
) -> Result<Vec<Entry>> {
    listed(path, None, cancellation)
}
fn listed(
    path: &Path,
    supported: Option<&BTreeSet<String>>,
    cancellation: &crate::cancellation::Cancellation,
) -> Result<Vec<Entry>> {
    cancellation.check()?;
    let mut archive = Archive::open(path)?;
    let mut found = Vec::new();
    for index in 0..MAX_HEADERS {
        cancellation.check()?;
        let Some((entry, path)) = archive.next()? else {
            return Ok(found);
        };
        let extension = Path::new(&path)
            .extension()
            .and_then(|v| v.to_str())
            .unwrap_or("")
            .to_lowercase();
        if regular(entry) && supported.is_none_or(|set| set.contains(&extension)) {
            if found.len() >= 4096 {
                return Err(invalid("Archive contains too many candidate files."));
            }
            // SAFETY: current entry remains borrowed until the following reader call.
            found.push(Entry {
                index,
                path,
                // SAFETY: entry is borrowed from this live reader until its next call.
                size: unsafe { archive_entry_size(entry) },
            });
        }
        // SAFETY: current reader is live; skipping never writes a file.
        if unsafe { archive_read_data_skip(archive.0) } < 0 {
            return Err(archive.error());
        }
    }
    Err(invalid("Archive contains too many entries."))
}

pub fn extract(source: &Path, selected: &Entry, directory: &Path) -> Result<PathBuf> {
    extract_cancellable(
        source,
        selected,
        directory,
        &crate::cancellation::Cancellation::default(),
    )
}
pub fn extract_cancellable(
    source: &Path,
    selected: &Entry,
    directory: &Path,
    cancellation: &crate::cancellation::Cancellation,
) -> Result<PathBuf> {
    extract_bounded(source, selected, directory, cancellation, MAX_ENTRY_SIZE)
}
/// The catalog caller uses a smaller extraction ceiling than optical media.
pub fn extract_bounded(
    source: &Path,
    selected: &Entry,
    directory: &Path,
    cancellation: &crate::cancellation::Cancellation,
    maximum: u64,
) -> Result<PathBuf> {
    if maximum == 0 || maximum > MAX_ENTRY_SIZE {
        return Err(invalid("Invalid archive extraction limit."));
    }
    cancellation.check()?;
    let name = Path::new(&selected.path)
        .file_name()
        .filter(|s| !s.is_empty())
        .ok_or_else(|| invalid("Archive entry has an unsafe path."))?;
    if name == "." || name == ".." || selected.size > maximum as i64 {
        return Err(invalid("Archive entry is unsafe or too large."));
    }
    let mut archive = Archive::open(source)?;
    for index in 0..MAX_HEADERS {
        cancellation.check()?;
        let Some((entry, path)) = archive.next()? else {
            break;
        };
        if index != selected.index {
            // SAFETY: current reader is live; no entry paths are written.
            if unsafe { archive_read_data_skip(archive.0) } < 0 {
                return Err(archive.error());
            }
            continue;
        }
        if path != selected.path || !regular(entry) {
            return Err(invalid("Selected archive entry changed."));
        }
        std::fs::create_dir_all(directory)?;
        let destination = directory.join(name);
        let mut options = OpenOptions::new();
        options.write(true).create_new(true);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.mode(0o600);
        }
        // create_new rejects existing paths and symlink destinations.
        let mut output = options.open(&destination)?;
        let result = (|| -> Result<()> {
            let mut buffer = vec![0u8; 128 * 1024];
            let mut total = 0u64;
            loop {
                cancellation.check()?;
                // SAFETY: reader is live; Rust owns a writable buffer of the supplied size.
                let count = unsafe {
                    archive_read_data(archive.0, buffer.as_mut_ptr().cast(), buffer.len())
                };
                if count == 0 {
                    break;
                }
                if count < 0 || count as usize > buffer.len() {
                    return Err(archive.error());
                }
                total = total
                    .checked_add(count as u64)
                    .ok_or_else(|| invalid("Archive entry is too large."))?;
                if total > maximum {
                    return Err(invalid("Archive entry is too large."));
                }
                output.write_all(&buffer[..count as usize])?;
            }
            output.sync_all()?;
            Ok(())
        })();
        if let Err(error) = result {
            drop(output);
            let _ = std::fs::remove_file(&destination);
            return Err(error);
        }
        return Ok(destination);
    }
    Err(invalid("The archive no longer contains the selected file."))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn lists_and_extracts_only_regular_supported_entries() {
        let temp = crate::TestDirectory::new();
        let source = temp.0.join("fixture.zip");
        std::fs::write(
            &source,
            include_bytes!("../Tests/Fixtures/regular-entries.zip"),
        )
        .unwrap();
        let found = entries(&source, &BTreeSet::from(["gba".into()])).unwrap();
        assert_eq!(
            found,
            vec![Entry {
                index: 1,
                path: "roms/legal-homebrew.gba".into(),
                size: 24
            }]
        );
        let output = extract(&source, &found[0], &temp.0.join("output")).unwrap();
        assert_eq!(output.file_name().unwrap(), "legal-homebrew.gba");
        assert_eq!(std::fs::read(&output).unwrap(), b"OPENLATOR-LEGAL-TEST-ROM");
        assert!(extract(&source, &found[0], &temp.0.join("output")).is_err());
    }
    #[test]
    fn ignores_links_and_flattens_paths_without_escaping_the_destination() {
        let temp = crate::TestDirectory::new();
        let source = temp.0.join("unsafe.zip");
        std::fs::write(
            &source,
            include_bytes!("../Tests/Fixtures/unsafe-entries.zip"),
        )
        .unwrap();
        let found = entries(&source, &BTreeSet::from(["gba".into()])).unwrap();
        assert_eq!(found.len(), 1);
        let output = extract(&source, &found[0], &temp.0.join("output")).unwrap();
        assert_eq!(output, temp.0.join("output/safe.gba"));
        assert!(!temp.0.join("safe.gba").exists());
        assert!(
            extract(
                &source,
                &Entry {
                    index: 0,
                    path: "link.gba".into(),
                    size: 11
                },
                &temp.0.join("links")
            )
            .is_err()
        );
    }
}
