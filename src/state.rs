// SPDX-License-Identifier: BSD-3-Clause
use crate::{
    Result,
    domain::{BiosRequirement, Rom, SaveState},
    hashing, invalid, new_id, now,
    paths::{Paths, atomic_write},
    repository::Library,
};
use serde::{Deserialize, Serialize};
use std::{
    fs::{File, OpenOptions},
    io::Read,
    path::{Path, PathBuf},
};

#[derive(Debug, Clone, PartialEq)]
pub enum BiosStatus {
    Missing,
    Installed,
    Invalid(String),
}

fn bios_destination(paths: &Paths, requirement: &BiosRequirement) -> Result<PathBuf> {
    if requirement.system_id.contains('/')
        || requirement.system_id.contains('\\')
        || requirement.system_id == ".."
        || Path::new(&requirement.file_name)
            .file_name()
            .and_then(|s| s.to_str())
            != Some(requirement.file_name.as_str())
    {
        return Err(invalid("Invalid system-file destination."));
    }
    Ok(paths
        .bios()
        .join(&requirement.system_id)
        .join(&requirement.file_name))
}

pub fn bios_status(paths: &Paths, requirement: &BiosRequirement) -> Result<BiosStatus> {
    bios_status_cancellable(
        paths,
        requirement,
        &crate::cancellation::Cancellation::default(),
    )
}
pub fn bios_status_cancellable(
    paths: &Paths,
    requirement: &BiosRequirement,
    cancellation: &crate::cancellation::Cancellation,
) -> Result<BiosStatus> {
    cancellation.check()?;
    let mut path = bios_destination(paths, requirement)?;
    if !path.try_exists()? {
        // A file dropped straight into the BIOS folder counts, under its own name.
        path = paths.bios().join(&requirement.file_name);
        if !std::fs::symlink_metadata(&path).is_ok_and(|m| m.is_file()) {
            return Ok(BiosStatus::Missing);
        }
    }
    let metadata = std::fs::metadata(&path)?;
    if !metadata.is_file() || metadata.len() > 64 * 1024 * 1024 {
        return Ok(BiosStatus::Invalid("Not a supported system file.".into()));
    }
    if requirement
        .file_size
        .is_some_and(|expected| metadata.len() != expected)
    {
        return Ok(BiosStatus::Invalid("Incorrect file size.".into()));
    }
    let hash = hashing::fingerprint_cancellable(&path, 0, cancellation)?;
    Ok(
        if hash.md5.eq_ignore_ascii_case(&requirement.md5)
            && requirement.file_size.is_none_or(|n| n == hash.file_size)
        {
            BiosStatus::Installed
        } else {
            BiosStatus::Invalid(hash.md5)
        },
    )
}

/// Install `source` as whichever of `candidates` it is, by size and checksum. The
/// error names what was chosen and what was expected, in plain words.
pub fn install_matching_bios(
    paths: &Paths,
    candidates: &[BiosRequirement],
    source: &Path,
) -> Result<BiosRequirement> {
    let metadata = std::fs::metadata(source)?;
    if !metadata.is_file() || metadata.len() > 64 * 1024 * 1024 {
        return Err(invalid("Choose a BIOS file, not a folder or a large file."));
    }
    let hash = hashing::fingerprint(source, 0)?;
    let chosen = source
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default();
    let Some(requirement) = candidates.iter().find(|r| {
        hash.md5.eq_ignore_ascii_case(&r.md5) && r.file_size.is_none_or(|n| n == hash.file_size)
    }) else {
        return Err(invalid(match candidates {
            [only] => format!(
                "{chosen} is not the {} ({}): it is {} bytes with MD5 {}, and the right file is {} with MD5 {}.",
                only.description,
                only.file_name,
                hash.file_size,
                hash.md5.to_ascii_uppercase(),
                only.file_size
                    .map_or_else(|| "any size".into(), |n| format!("{n} bytes")),
                only.md5
            ),
            _ => format!(
                "{chosen} is not one of the files listed: its checksum (MD5 {}) matches none of them.",
                hash.md5.to_ascii_uppercase()
            ),
        }));
    };
    install_bios(paths, requirement, source)?;
    Ok(requirement.clone())
}

pub fn install_bios(
    paths: &Paths,
    requirement: &BiosRequirement,
    source: &Path,
) -> Result<PathBuf> {
    let destination = bios_destination(paths, requirement)?;
    let parent = destination
        .parent()
        .ok_or_else(|| invalid("System-file destination has no parent."))?;
    std::fs::create_dir_all(parent)?;
    let staging = parent.join(format!(".{}.tmp", new_id()));
    let result = (|| -> Result<PathBuf> {
        let input = File::open(source)?;
        if !input.metadata()?.is_file() {
            return Err(invalid("Choose a regular system file."));
        }
        let mut output = OpenOptions::new()
            .create_new(true)
            .write(true)
            .open(&staging)?;
        let maximum = 64 * 1024 * 1024u64;
        let copied = std::io::copy(&mut input.take(maximum + 1), &mut output)?;
        if copied > maximum {
            return Err(invalid("System file exceeds the 64 MiB limit."));
        }
        output.sync_all()?;
        let hash = hashing::fingerprint(&staging, 0)?;
        if requirement.file_size.is_some_and(|n| n != hash.file_size) {
            return Err(invalid("The system file has the wrong size."));
        }
        if !hash.md5.eq_ignore_ascii_case(&requirement.md5) {
            return Err(invalid("The system file checksum does not match."));
        }
        std::fs::rename(&staging, &destination)?;
        File::open(parent)?.sync_all()?;
        Ok(destination.clone())
    })();
    if result.is_err() {
        let _ = std::fs::remove_file(&staging);
    }
    result
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Manifest {
    pub format_version: u32,
    pub id: String,
    #[serde(rename = "romID")]
    pub rom_id: String,
    #[serde(rename = "romMD5")]
    pub rom_md5: String,
    pub core_identifier: String,
    pub core_version: Option<String>,
    pub name: Option<String>,
    pub user_description: Option<String>,
    pub timestamp: String,
}

pub struct SaveContent<'a> {
    pub core: &'a str,
    pub version: Option<&'a str>,
    pub bytes: &'a [u8],
    pub name: Option<&'a str>,
    pub preview: Option<&'a [u8]>,
}

pub fn create_save(
    paths: &Paths,
    library: &Library,
    rom: &Rom,
    content: SaveContent<'_>,
) -> Result<SaveState> {
    let preview = content.preview;
    create_save_with_preview(paths, library, rom, content, |path| {
        if let Some(bytes) = preview {
            atomic_write(path, bytes)?;
            Ok(true)
        } else {
            Ok(false)
        }
    })
}
/// The preview encoder runs before the database insert. Any encoder/write error
/// removes the new bundle, leaving neither a partial state nor a database row.
pub fn create_save_with_preview(
    paths: &Paths,
    library: &Library,
    rom: &Rom,
    content: SaveContent<'_>,
    write_preview: impl FnOnce(&Path) -> Result<bool>,
) -> Result<SaveState> {
    let SaveContent {
        core,
        version,
        bytes,
        name,
        preview: _,
    } = content;
    if bytes.is_empty() || bytes.len() > 256 * 1024 * 1024 {
        return Err(invalid("Invalid save-state size."));
    }
    uuid::Uuid::parse_str(&rom.game_id)?;
    let id = new_id();
    let timestamp = now();
    let parent = paths.saves().join(&rom.game_id);
    std::fs::create_dir_all(&parent)?;
    let directory = parent.join(format!("{id}.oesavestate"));
    std::fs::create_dir(&directory)?;
    let result = (|| -> Result<SaveState> {
        let manifest = Manifest {
            format_version: 1,
            id: id.clone(),
            rom_id: rom.id.clone(),
            rom_md5: rom.md5.clone(),
            core_identifier: core.into(),
            core_version: version.map(str::to_string),
            name: name.map(str::to_string),
            user_description: None,
            timestamp: chrono::Utc::now().to_rfc3339_opts(chrono::SecondsFormat::Secs, true),
        };
        atomic_write(&directory.join("State"), bytes)?;
        let preview = directory.join("ScreenShot.png");
        let preview_path = write_preview(&preview)?.then_some(preview);
        atomic_write(
            &directory.join("Info.json"),
            &serde_json::to_vec_pretty(&manifest)?,
        )?;
        File::open(&parent)?.sync_all()?;
        let state = SaveState {
            id,
            rom_id: rom.id.clone(),
            core_identifier: core.into(),
            core_version: version.map(str::to_string),
            file_path: directory.clone(),
            name: name.map(str::to_string),
            timestamp,
            user_description: None,
            preview_path,
        };
        library.insert_save(&state)?;
        Ok(state)
    })();
    if result.is_err() {
        let _ = std::fs::remove_dir_all(&directory);
    }
    result
}

/// What a save state's own file says about it.
pub(crate) fn manifest(bundle: &Path) -> Result<Manifest> {
    let mut encoded = Vec::new();
    File::open(bundle.join("Info.json"))?
        .take(64 * 1024 + 1)
        .read_to_end(&mut encoded)?;
    if encoded.len() > 64 * 1024 {
        return Err(invalid("Save-state manifest is too large."));
    }
    Ok(serde_json::from_slice(&encoded)?)
}

/// `md5` is the game's: a state that was put back carries the id the game had in
/// another library.
pub fn load_save(state: &SaveState, md5: &str, core: &str) -> Result<Vec<u8>> {
    let manifest = manifest(&state.file_path)?;
    let same = manifest.rom_id == state.rom_id
        || !md5.is_empty() && manifest.rom_md5.eq_ignore_ascii_case(md5);
    if manifest.format_version != 1 || manifest.id != state.id || !same {
        return Err(invalid("Save-state bundle is incomplete or incompatible."));
    }
    if manifest.core_identifier != core {
        return Err(invalid(format!(
            "This state requires {}, not {core}.",
            manifest.core_identifier
        )));
    }
    let mut bytes = Vec::new();
    File::open(state.file_path.join("State"))?
        .take(256 * 1024 * 1024 + 1)
        .read_to_end(&mut bytes)?;
    if bytes.is_empty() || bytes.len() > 256 * 1024 * 1024 {
        return Err(invalid("Invalid save-state size."));
    }
    Ok(bytes)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashMap;
    fn paths(root: &Path) -> Paths {
        Paths::from_environment(
            &HashMap::from([
                (
                    "XDG_DATA_HOME".into(),
                    root.join("data").to_string_lossy().into_owned(),
                ),
                (
                    "XDG_CONFIG_HOME".into(),
                    root.join("config").to_string_lossy().into_owned(),
                ),
                (
                    "XDG_CACHE_HOME".into(),
                    root.join("cache").to_string_lossy().into_owned(),
                ),
            ]),
            root,
        )
    }
    #[test]
    fn failed_preview_encoding_removes_bundle_before_database_insert() {
        let (temp, mut library, game, rom) = crate::repository::tests::fixture();
        library.insert_game(&game, &rom, None).unwrap();
        let paths = paths(&temp.0);
        let result = create_save_with_preview(
            &paths,
            &library,
            &rom,
            SaveContent {
                core: "diagnostic",
                version: None,
                bytes: &[1, 2, 3],
                name: None,
                preview: None,
            },
            |path| {
                std::fs::write(path, b"partial PNG")?;
                Err(crate::invalid("synthetic encoder failure"))
            },
        );
        assert!(result.is_err());
        assert!(library.saves(Some(&rom.id)).unwrap().is_empty());
        assert_eq!(
            std::fs::read_dir(paths.saves().join(&game.id))
                .unwrap()
                .count(),
            0
        );
    }
    #[test]
    fn bios_install_validates_snapshot_preserves_source_and_rejects_bad_replacements() {
        let temp = crate::TestDirectory::new();
        let paths = paths(&temp.0);
        let source = temp.0.join("bios.bin");
        std::fs::write(&source, b"abc").unwrap();
        let requirement = BiosRequirement {
            core_identifier: "test.core".into(),
            system_id: "test.system".into(),
            description: "Synthetic definition".into(),
            file_name: "expected.bin".into(),
            md5: "900150983CD24FB0D6963F7D28E17F72".into(),
            file_size: Some(3),
        };
        assert_eq!(
            bios_status(&paths, &requirement).unwrap(),
            BiosStatus::Missing
        );
        let destination = install_bios(&paths, &requirement, &source).unwrap();
        assert_eq!(
            bios_status(&paths, &requirement).unwrap(),
            BiosStatus::Installed
        );
        assert_eq!(std::fs::read(&source).unwrap(), b"abc");
        std::fs::write(&source, b"bad").unwrap();
        assert!(install_bios(&paths, &requirement, &source).is_err());
        assert_eq!(std::fs::read(destination).unwrap(), b"abc");
    }
    #[test]
    fn bios_install_finds_the_requirement_by_checksum_and_names_a_wrong_file() {
        let temp = crate::TestDirectory::new();
        let paths = paths(&temp.0);
        let requirement = |file: &str, md5: &str| BiosRequirement {
            core_identifier: "test.core".into(),
            system_id: "test.system".into(),
            description: format!("Synthetic {file}"),
            file_name: file.into(),
            md5: md5.into(),
            file_size: Some(3),
        };
        let us = requirement("us.bin", "900150983CD24FB0D6963F7D28E17F72"); // "abc"
        let jp = requirement("jp.bin", "D41D8CD98F00B204E9800998ECF8427E");
        let source = temp.0.join("Some Name.ROM");
        std::fs::write(&source, b"abc").unwrap();
        let installed = install_matching_bios(&paths, &[jp.clone(), us.clone()], &source).unwrap();
        assert_eq!(installed.file_name, "us.bin");
        assert_eq!(bios_status(&paths, &us).unwrap(), BiosStatus::Installed);
        std::fs::write(&source, b"xyz").unwrap();
        let error = install_matching_bios(&paths, std::slice::from_ref(&jp), &source)
            .unwrap_err()
            .to_string();
        assert!(
            error.contains("Some Name.ROM is not the Synthetic jp.bin (jp.bin)"),
            "{error}"
        );
        assert!(
            error.contains("D41D8CD98F00B204E9800998ECF8427E"),
            "{error}"
        );
        // A correct file dropped into the BIOS folder by hand counts as installed.
        std::fs::create_dir_all(paths.bios()).unwrap();
        std::fs::write(paths.bios().join("jp.bin"), b"").unwrap();
        let empty = BiosRequirement {
            file_size: Some(0),
            ..jp
        };
        assert_eq!(bios_status(&paths, &empty).unwrap(), BiosStatus::Installed);
    }
    #[test]
    fn save_bundle_round_trip_keeps_existing_names_and_checks_core_compatibility() {
        let (temp, mut library, game, rom) = crate::repository::tests::fixture();
        library.insert_game(&game, &rom, None).unwrap();
        let paths = paths(&temp.0);
        let state = create_save(
            &paths,
            &library,
            &rom,
            SaveContent {
                core: "org.openemu.test-pattern",
                version: Some("1.0"),
                bytes: &[1, 2, 3, 4],
                name: Some("Before boss"),
                preview: None,
            },
        )
        .unwrap();
        assert_eq!(
            load_save(&state, "", "org.openemu.test-pattern").unwrap(),
            vec![1, 2, 3, 4]
        );
        assert!(load_save(&state, "", "org.openemu.mGBA").is_err());
        assert!(state.file_path.join("Info.json").is_file());
        assert!(state.file_path.join("State").is_file());
        assert_eq!(
            library.saves(Some(&rom.id)).unwrap()[0].name.as_deref(),
            Some("Before boss")
        );
        let manifest: Manifest =
            serde_json::from_slice(&std::fs::read(state.file_path.join("Info.json")).unwrap())
                .unwrap();
        assert!(chrono::DateTime::parse_from_rfc3339(&manifest.timestamp).is_ok());
    }
}
