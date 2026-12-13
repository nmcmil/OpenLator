// SPDX-License-Identifier: BSD-3-Clause
use crate::{
    Result, archive,
    domain::{Game, Rom, SystemDefinition},
    hashing, invalid, new_id, now,
    paths::Paths,
    repository::Library,
};
use std::{
    collections::BTreeSet,
    fs::{File, OpenOptions},
    io::{Read, Write},
    path::{Path, PathBuf},
};

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum StoragePolicy {
    Copy,
    Reference,
}
#[derive(Debug, Clone)]
pub enum Outcome {
    Imported(Game, Rom),
    Duplicate(Rom),
}

struct OwnedFile(PathBuf, bool);
impl Drop for OwnedFile {
    fn drop(&mut self) {
        if self.1 {
            let _ = std::fs::remove_file(&self.0);
        }
    }
}
struct OwnedDirectory(PathBuf);
impl Drop for OwnedDirectory {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

pub struct Importer<'a> {
    pub library: &'a mut Library,
    pub paths: &'a Paths,
    pub policy: StoragePolicy,
}

impl Importer<'_> {
    pub fn import(
        &mut self,
        source: &Path,
        preferred_system: Option<&str>,
        collection: Option<&str>,
    ) -> Result<Outcome> {
        self.import_cancellable(
            source,
            preferred_system,
            collection,
            &crate::cancellation::Cancellation::default(),
        )
    }
    pub fn import_cancellable(
        &mut self,
        source: &Path,
        preferred_system: Option<&str>,
        collection: Option<&str>,
        cancellation: &crate::cancellation::Cancellation,
    ) -> Result<Outcome> {
        cancellation.check()?;
        let source = std::fs::canonicalize(source)?;
        let metadata = std::fs::metadata(&source)?;
        if !metadata.is_file() || metadata.len() == 0 {
            return Err(invalid("Choose a non-empty regular game file."));
        }
        let systems = self.library.systems(true)?;
        let suffix = extension(&source);
        let mut extracted_directory = None;
        let mut inspected = source.clone();
        let mut imported_name = file_name(&source)?.to_string();
        if ["zip", "7z", "tar", "gz", "bz2", "xz"].contains(&suffix.as_str()) {
            let extensions: BTreeSet<_> = systems
                .iter()
                .flat_map(|s| s.supported_extensions.iter().cloned())
                .collect();
            let entries = archive::entries_cancellable(&source, &extensions, cancellation)?;
            // Many ROM sets zip one extensionless dump. Name its console from the ROM
            // header rather than calling the zip an arcade set: MAME sets hold several
            // chip dumps, and none carries a console header.
            let mut sniffed = false;
            if entries.is_empty() && preferred_system.is_none() {
                let all = archive::regular_entries_cancellable(&source, cancellation)?;
                if all.len() == 1 && (0..=MAX_SNIFFED_ROM).contains(&all[0].size) {
                    let directory = self.paths.cache.join("Imports").join(new_id());
                    std::fs::create_dir_all(&directory)?;
                    let owned = OwnedDirectory(directory.clone());
                    let extracted =
                        archive::extract_cancellable(&source, &all[0], &directory, cancellation)?;
                    if let Some(found) = sniff_extension(&extracted)? {
                        let stem = file_name(&extracted)?.to_string();
                        let named = directory.join(format!("{stem}.{found}"));
                        std::fs::rename(&extracted, &named)?;
                        imported_name = file_name(&named)?.to_string();
                        inspected = named;
                        extracted_directory = Some(owned);
                        sniffed = true;
                    }
                }
            }
            let direct: Vec<_> = systems
                .iter()
                .filter(|s| s.supports_extension(&suffix))
                .collect();
            let keep_archive = !sniffed
                && if let Some(preferred) = preferred_system {
                    direct.iter().any(|s| s.id == preferred)
                } else {
                    direct
                        .iter()
                        .find(|s| s.id == "openemu.system.arcade")
                        .is_some_and(|s| {
                            entries
                                .iter()
                                .all(|e| s.supports_extension(&extension(Path::new(&e.path))))
                        })
                };
            if !sniffed && !keep_archive {
                if entries.is_empty() {
                    return Err(invalid("The archive contains no supported game file."));
                }
                if entries.len() != 1 {
                    return Err(invalid("Choose an archive containing one game file."));
                }
                let directory = self.paths.cache.join("Imports").join(new_id());
                std::fs::create_dir_all(&directory)?;
                extracted_directory = Some(OwnedDirectory(directory.clone()));
                inspected =
                    archive::extract_cancellable(&source, &entries[0], &directory, cancellation)?;
                imported_name = file_name(&inspected)?.to_string();
            }
        }
        let candidates: Vec<_> = systems
            .iter()
            .filter(|s| s.supports_extension(&extension(&inspected)))
            .collect();
        let system = if let Some(preferred) = preferred_system {
            candidates
                .iter()
                .find(|s| s.id == preferred)
                .copied()
                .ok_or_else(|| invalid("The selected system does not support this file."))?
        } else if candidates.len() == 1 {
            candidates[0]
        } else if candidates.is_empty() {
            return Err(invalid(format!(
                "No enabled system supports .{} files.",
                extension(&inspected)
            )));
        } else {
            return Err(invalid(format!(
                "Choose a system for this file: {}.",
                candidates
                    .iter()
                    .map(|s| s.name.as_str())
                    .collect::<Vec<_>>()
                    .join(", ")
            )));
        };
        if system.id.contains('/') || system.id.contains('\\') || system.id == ".." {
            return Err(invalid("Invalid system identifier."));
        }
        let copy = self.policy == StoragePolicy::Copy || extracted_directory.is_some();
        let stage_directory = if copy {
            self.paths.roms().join(&system.id)
        } else {
            self.paths.cache.join("Imports/Staging")
        };
        std::fs::create_dir_all(&stage_directory)?;
        let staging = OwnedFile(
            stage_directory.join(format!(".{}.importing", new_id())),
            true,
        );
        {
            let mut options = OpenOptions::new();
            options.create_new(true).write(true);
            #[cfg(unix)]
            {
                use std::os::unix::fs::OpenOptionsExt;
                options.mode(0o600);
            }
            let mut target = options.open(&staging.0)?;
            let mut input = File::open(&inspected)?;
            // Stream optical-media sized inputs without retaining them in RAM.
            let maximum = 16u64 * 1024 * 1024 * 1024;
            let mut buffer = vec![0u8; 256 * 1024];
            let mut count = 0u64;
            loop {
                cancellation.check()?;
                let read = input.read(&mut buffer)?;
                if read == 0 {
                    break;
                }
                count += read as u64;
                if count > maximum {
                    break;
                }
                target.write_all(&buffer[..read])?;
            }
            if count == 0 || count > maximum {
                return Err(invalid(
                    "Game file is empty or exceeds the 16 GiB import limit.",
                ));
            }
            target.flush()?;
            target.sync_all()?;
        }
        let inspection = hashing::inspect(&staging.0, &system.id)?;
        let hash =
            hashing::fingerprint_cancellable(&staging.0, inspection.md5_offset, cancellation)?;
        if let Some(rom) = self.library.find_rom(&hash.md5, hash.file_size)? {
            if let Some(collection) = collection {
                self.library.add_to_collection(&rom.game_id, collection)?;
            }
            return Ok(Outcome::Duplicate(rom));
        }
        cancellation.check()?;
        let stored = if copy {
            publish(&staging.0, &imported_name, system, &hash.md5, self.paths)?
        } else {
            source.clone()
        };
        let mut published = if copy {
            Some(OwnedFile(stored.clone(), true))
        } else {
            None
        };
        let mut game = Game {
            id: new_id(),
            system_id: system.id.clone(),
            name: display_name(&imported_name),
            title: None,
            game_description: None,
            rating: 0,
            status: 0,
            import_date: now(),
            artwork_path: None,
        };
        let rom = Rom {
            id: new_id(),
            game_id: game.id.clone(),
            file_path: stored,
            source_path: copy.then_some(source),
            file_name: imported_name,
            file_size: hash.file_size,
            md5: hash.md5,
            crc32: hash.crc32,
            header: inspection.header,
            serial: inspection.serial,
            archive_file_index: None,
            favorite: false,
            last_played: None,
            play_count: 0,
            play_time: 0.0,
        };
        describe(self.paths, &mut game, &rom, cancellation);
        cancellation.check()?;
        self.library.insert_game(&game, &rom, collection)?;
        // Only a successfully committed record transfers ownership to the library.
        if let Some(mut file) = published.take() {
            file.1 = false;
        }
        Ok(Outcome::Imported(game, rom))
    }
}

/// Title and description from the local catalogue. Match the recovered
/// local-catalog behavior while keeping network transfers an explicit artwork
/// action. Malformed/missing catalogs cannot prevent a safe import; cancellation
/// still aborts publication.
pub(crate) fn describe(
    paths: &Paths,
    game: &mut Game,
    rom: &Rom,
    cancellation: &crate::cancellation::Cancellation,
) {
    let catalogue = paths.data.join("Metadata/openvgdb.sqlite");
    if let Ok(provider) = crate::metadata::Provider::open(&catalogue, cancellation) {
        if let Ok(Some(metadata)) = provider.lookup(&game.system_id, rom, cancellation) {
            game.title = metadata.title;
            game.game_description = metadata.description;
        }
    }
}

const MAX_SNIFFED_ROM: i64 = 128 * 1024 * 1024;
/// The console a headerless-named ROM dump belongs to, from signatures its own header
/// carries, as the file extension that system imports.
fn sniff_extension(path: &Path) -> Result<Option<&'static str>> {
    let length = std::fs::metadata(path)?.len();
    let mut head = Vec::new();
    File::open(path)?.take(0x10200).read_to_end(&mut head)?;
    Ok(sniff_bytes(&head, length))
}
fn sniff_bytes(head: &[u8], length: u64) -> Option<&'static str> {
    let at = |offset: usize, bytes: &[u8]| head.get(offset..offset + bytes.len()) == Some(bytes);
    const NINTENDO_LOGO: [u8; 8] = [0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B];
    const AGB_LOGO: [u8; 8] = [0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21];
    if at(0, b"NES\x1a") {
        return Some("nes");
    }
    if at(0, b"FDS\x1a") || at(1, b"*NINTENDO-HVC*") {
        return Some("fds");
    }
    if at(0, &[0x80, 0x37, 0x12, 0x40]) {
        return Some("z64");
    }
    if at(0, &[0x37, 0x80, 0x40, 0x12]) {
        return Some("v64");
    }
    if at(0, &[0x40, 0x12, 0x37, 0x80]) {
        return Some("n64");
    }
    if at(0xC0, &AGB_LOGO) && head.get(0x12).is_some_and(|unit| *unit <= 3) && length >= 0x8000 {
        return Some("nds");
    }
    if at(0x04, &AGB_LOGO) && head.get(0xB2) == Some(&0x96) {
        return Some("gba");
    }
    if at(0x104, &NINTENDO_LOGO) {
        return Some(if head.get(0x143).is_some_and(|flag| flag & 0x80 != 0) {
            "gbc"
        } else {
            "gb"
        });
    }
    if at(0, b"LYNX") {
        return Some("lnx");
    }
    if at(1, b"ATARI7800") {
        return Some("a78");
    }
    if at(0x100, b"SEGA 32X") {
        return Some("32x");
    }
    if at(0x100, b"SEGA") || at(0x101, b"SEGA") {
        return Some("md");
    }
    for base in [0x7FF0usize, 0x3FF0, 0x1FF0] {
        if at(base, b"TMR SEGA") {
            let region = head.get(base + 0x0F).map(|byte| byte >> 4).unwrap_or(4);
            return Some(if (5..=7).contains(&region) {
                "gg"
            } else {
                "sms"
            });
        }
    }
    if snes_header(head, length) {
        return Some("sfc");
    }
    None
}
/// A SNES internal header: its checksum and complement sum to 0xFFFF, or a printable
/// title with a valid map mode, at the LoROM or HiROM place (after any copier header).
fn snes_header(head: &[u8], length: u64) -> bool {
    let copier = if length % 1024 == 512 { 512 } else { 0 };
    if (length - copier as u64) % 1024 != 0 || length < 0x8000 + copier as u64 {
        return false;
    }
    [0x7FC0usize, 0xFFC0].into_iter().any(|base| {
        let base = base + copier;
        let Some(header) = head.get(base..base + 0x20) else {
            return false;
        };
        let complement = u16::from_le_bytes([header[0x1C], header[0x1D]]);
        let checksum = u16::from_le_bytes([header[0x1E], header[0x1F]]);
        let paired = complement ^ checksum == 0xFFFF && checksum != 0;
        let titled = header[..21].iter().all(|byte| (0x20..0x7F).contains(byte))
            && [0x20, 0x21, 0x23, 0x25, 0x30, 0x31, 0x32, 0x35, 0x3A].contains(&header[0x15]);
        paired || titled
    })
}
fn extension(path: &Path) -> String {
    path.extension()
        .and_then(|s| s.to_str())
        .unwrap_or("")
        .to_lowercase()
}
fn file_name(path: &Path) -> Result<&str> {
    path.file_name()
        .and_then(|s| s.to_str())
        .filter(|s| !s.is_empty())
        .ok_or_else(|| invalid("The game filename must be valid UTF-8."))
}
pub(crate) fn display_name(name: &str) -> String {
    let stem = Path::new(name)
        .file_stem()
        .and_then(|s| s.to_str())
        .unwrap_or(name);
    if let Some((open, _)) = stem
        .char_indices()
        .rev()
        .find(|(_, c)| *c == '[' || *c == '(')
    {
        if stem.ends_with(']') || stem.ends_with(')') {
            let clean = stem[..open].trim_end();
            if !clean.is_empty() {
                return clean.to_string();
            }
        }
    }
    stem.to_string()
}

fn publish(
    staged: &Path,
    name: &str,
    system: &SystemDefinition,
    md5: &str,
    paths: &Paths,
) -> Result<PathBuf> {
    let directory = paths.roms().join(&system.id);
    let path = Path::new(name);
    let stem = path.file_stem().and_then(|s| s.to_str()).unwrap_or(name);
    let suffix = path.extension().and_then(|s| s.to_str()).unwrap_or("");
    for attempt in 0..100_000 {
        let disambiguator = if attempt == 1 {
            md5[..8].to_string()
        } else {
            format!("{}-{attempt}", &md5[..8])
        };
        let candidate = if attempt == 0 {
            name.to_string()
        } else if suffix.is_empty() {
            format!("{stem}-{disambiguator}")
        } else {
            format!("{stem}-{disambiguator}.{suffix}")
        };
        let destination = directory.join(candidate);
        match std::fs::hard_link(staged, &destination) {
            Ok(()) => {
                let mut owned = OwnedFile(destination.clone(), true);
                std::fs::remove_file(staged)?;
                File::open(&directory)?.sync_all()?;
                owned.1 = false;
                return Ok(destination);
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(e.into()),
        }
    }
    Err(invalid("Too many library files share this name."))
}

#[cfg(test)]
mod tests {
    #[test]
    fn extensionless_dumps_are_named_from_their_headers() {
        let mut snes = vec![0u8; 0x8000];
        snes[0x7FC0..0x7FD5].copy_from_slice(b"CHRONO TRIGGER       ");
        snes[0x7FD5] = 0x31;
        snes[0x7FDC..0x7FE0].copy_from_slice(&[0x34, 0x12, 0xCB, 0xED]);
        assert_eq!(sniff_bytes(&snes, 0x8000 * 64), Some("sfc"));
        let mut copier = vec![0u8; 512];
        copier.extend_from_slice(&snes);
        assert_eq!(sniff_bytes(&copier, 0x8000 * 64 + 512), Some("sfc"));
        assert_eq!(sniff_bytes(b"NES\x1a\x02\x01", 40976), Some("nes"));
        let mut gba = vec![0u8; 0xC0];
        gba[4..12].copy_from_slice(&[0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21]);
        gba[0xB2] = 0x96;
        assert_eq!(sniff_bytes(&gba, 4 << 20), Some("gba"));
        let mut gb = vec![0u8; 0x150];
        gb[0x104..0x10C].copy_from_slice(&[0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B]);
        assert_eq!(sniff_bytes(&gb, 1 << 20), Some("gb"));
        gb[0x143] = 0x80;
        assert_eq!(sniff_bytes(&gb, 1 << 20), Some("gbc"));
        assert_eq!(sniff_bytes(&[0x80, 0x37, 0x12, 0x40], 8 << 20), Some("z64"));
        let mut genesis = vec![0u8; 0x200];
        genesis[0x100..0x110].copy_from_slice(b"SEGA MEGA DRIVE ");
        assert_eq!(sniff_bytes(&genesis, 1 << 20), Some("md"));
        // An arcade chip dump carries no console header: it stays an arcade set.
        assert_eq!(sniff_bytes(&vec![0x3Eu8; 0x4000], 0x4000), None);
    }

    use super::*;
    use std::collections::HashMap;
    fn fixture() -> (crate::TestDirectory, Paths, Library) {
        let temp = crate::TestDirectory::new();
        let env = HashMap::from([
            (
                "XDG_DATA_HOME".into(),
                temp.0.join("data").to_string_lossy().into_owned(),
            ),
            (
                "XDG_CONFIG_HOME".into(),
                temp.0.join("config").to_string_lossy().into_owned(),
            ),
            (
                "XDG_CACHE_HOME".into(),
                temp.0.join("cache").to_string_lossy().into_owned(),
            ),
        ]);
        let paths = Paths::from_environment(&env, &temp.0);
        paths.create().unwrap();
        let mut library = Library::open(&paths.database()).unwrap();
        library
            .synchronize_systems(&SystemDefinition::bundled().unwrap())
            .unwrap();
        (temp, paths, library)
    }
    #[test]
    fn import_reads_cached_metadata_without_fetching_artwork_and_tolerates_invalid_catalog() {
        let (directory, paths, mut library) = fixture();
        let source = directory.0.join("synthetic.gba");
        std::fs::write(
            &source,
            b"Synthetic import metadata fixture; not game code.",
        )
        .unwrap();
        let hash = hashing::fingerprint(&source, 0).unwrap();
        let catalog_path = paths.data.join("Metadata/openvgdb.sqlite");
        let database = crate::metadata::tests::catalog(&catalog_path);
        database.execute_batch("INSERT INTO systems VALUES(1,'openemu.system.gba',0,0,0); INSERT INTO ROMs VALUES(1,1,'synthetic',NULL,NULL,NULL); INSERT INTO RELEASES VALUES(1,1,'Cached title','https://example.invalid/must-not-fetch.png','Cached description',2);").unwrap();
        database
            .execute("UPDATE ROMs SET romHashMD5=?", [hash.md5])
            .unwrap();
        drop(database);
        let Outcome::Imported(game, _) = (Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Copy,
        })
        .import(&source, None, None)
        .unwrap() else {
            panic!("expected import");
        };
        assert_eq!(game.title.as_deref(), Some("Cached title"));
        assert_eq!(game.game_description.as_deref(), Some("Cached description"));
        assert!(game.artwork_path.is_none());
        assert_eq!(std::fs::read_dir(paths.artwork()).unwrap().count(), 0);
        std::fs::write(&catalog_path, b"broken catalog").unwrap();
        std::fs::write(&source, b"Another synthetic fixture; no code.").unwrap();
        let Outcome::Imported(game, _) = (Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Copy,
        })
        .import(&source, None, None)
        .unwrap() else {
            panic!("expected second import");
        };
        assert!(game.title.is_none());
        assert_eq!(std::fs::read(catalog_path).unwrap(), b"broken catalog");
    }

    #[test]
    fn cancel_during_staging_removes_partial_output_and_preserves_source() {
        let (temp, paths, mut library) = fixture();
        let source = temp.0.join("cancel.gba");
        File::create(&source)
            .unwrap()
            .set_len(64 * 1024 * 1024)
            .unwrap();
        let cancellation = crate::cancellation::Cancellation::default();
        let cancel = cancellation.clone();
        let directory = paths.roms().join("openemu.system.gba");
        let watched = directory.clone();
        let observer = std::thread::spawn(move || {
            let deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
            while std::time::Instant::now() < deadline {
                if std::fs::read_dir(&watched).is_ok_and(|mut files| files.next().is_some()) {
                    cancel.cancel();
                    return;
                }
                std::thread::yield_now();
            }
            panic!("Import never created its staging file.");
        });
        let result = Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Copy,
        }
        .import_cancellable(&source, None, None, &cancellation);
        observer.join().unwrap();
        assert!(result.is_err());
        assert_eq!(std::fs::metadata(&source).unwrap().len(), 64 * 1024 * 1024);
        assert_eq!(std::fs::read_dir(directory).unwrap().count(), 0);
        assert_eq!(library.counts().unwrap().0, 0);
    }
    #[test]
    fn copies_and_hashes_snapshot_deduplicates_and_keeps_source() {
        let (temp, paths, mut library) = fixture();
        let source = temp.0.join("Sample (USA).gba");
        let mut bytes = vec![0u8; 256];
        bytes[0xac..0xb0].copy_from_slice(b"TEST");
        std::fs::write(&source, &bytes).unwrap();
        let mut importer = Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Copy,
        };
        let Outcome::Imported(game, rom) = importer.import(&source, None, None).unwrap() else {
            panic!("expected import");
        };
        assert_eq!(game.name, "Sample");
        assert_eq!(rom.serial.as_deref(), Some("TEST"));
        assert_ne!(rom.file_path, source);
        assert_eq!(std::fs::read(&rom.file_path).unwrap(), bytes);
        assert_eq!(
            hashing::fingerprint(&rom.file_path, 0).unwrap().md5,
            rom.md5
        );
        let collection = importer.library.create_collection("Favorites").unwrap();
        let Outcome::Duplicate(existing) =
            importer.import(&source, None, Some(&collection)).unwrap()
        else {
            panic!("expected duplicate");
        };
        assert_eq!(existing.id, rom.id);
        assert_eq!(importer.library.counts().unwrap().0, 1);
        assert_eq!(
            importer.library.collection_counts().unwrap()[&collection],
            1
        );
        std::fs::write(&source, b"changed after import").unwrap();
        assert_eq!(std::fs::read(&rom.file_path).unwrap(), bytes);
        assert!(
            std::fs::read_dir(rom.file_path.parent().unwrap())
                .unwrap()
                .all(|e| !e
                    .unwrap()
                    .file_name()
                    .to_string_lossy()
                    .ends_with(".importing"))
        );
    }
    #[test]
    fn database_failure_removes_only_the_newly_published_copy() {
        let (temp, paths, mut library) = fixture();
        let source = temp.0.join("same.gba");
        std::fs::write(&source, b"synthetic new file").unwrap();
        let system_dir = paths.roms().join("openemu.system.gba");
        std::fs::create_dir_all(&system_dir).unwrap();
        let protected = system_dir.join("same.gba");
        std::fs::write(&protected, b"preexisting protected file").unwrap();
        let mut importer = Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Copy,
        };
        assert!(importer.import(&source, None, Some(&new_id())).is_err());
        assert_eq!(
            std::fs::read(&protected).unwrap(),
            b"preexisting protected file"
        );
        assert_eq!(std::fs::read_dir(&system_dir).unwrap().count(), 1);
        assert!(source.exists());
        assert_eq!(importer.library.counts().unwrap().0, 0);
        importer.policy = StoragePolicy::Reference;
        assert!(importer.import(&source, None, Some(&new_id())).is_err());
        assert_eq!(std::fs::read(&source).unwrap(), b"synthetic new file");
    }
    #[test]
    fn archive_import_extracts_one_file_and_deduplicates_against_raw_imports() {
        let (temp, paths, mut library) = fixture();
        let source = temp.0.join("source.zip");
        std::fs::write(
            &source,
            include_bytes!("../Tests/Fixtures/regular-entries.zip"),
        )
        .unwrap();
        let raw = temp.0.join("raw.gba");
        std::fs::write(&raw, b"OPENLATOR-LEGAL-TEST-ROM").unwrap();
        let mut importer = Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Copy,
        };
        let Outcome::Imported(_, rom) = importer.import(&source, None, None).unwrap() else {
            panic!("expected import");
        };
        assert_eq!(rom.file_name, "legal-homebrew.gba");
        assert_eq!(
            std::fs::read(&rom.file_path).unwrap(),
            b"OPENLATOR-LEGAL-TEST-ROM"
        );
        assert!(matches!(
            importer.import(&raw, None, None).unwrap(),
            Outcome::Duplicate(_)
        ));
        assert!(source.exists());
    }
    #[test]
    fn arcade_chip_sets_stay_opaque_and_multiple_games_are_rejected() {
        let (temp, paths, mut library) = fixture();
        let arcade = temp.0.join("arcade.zip");
        let multiple = temp.0.join("multiple.zip");
        let original = include_bytes!("../Tests/Fixtures/arcade-set.zip");
        std::fs::write(&arcade, original).unwrap();
        std::fs::write(
            &multiple,
            include_bytes!("../Tests/Fixtures/multiple-games.zip"),
        )
        .unwrap();
        let mut importer = Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Copy,
        };
        let Outcome::Imported(game, rom) = importer
            .import(&arcade, Some("openemu.system.arcade"), None)
            .unwrap()
        else {
            panic!("expected import");
        };
        assert_eq!(game.system_id, "openemu.system.arcade");
        assert_eq!(std::fs::read(rom.file_path).unwrap(), original);
        assert!(
            importer
                .import(&multiple, Some("openemu.system.gba"), None)
                .is_err()
        );
        assert_eq!(importer.library.counts().unwrap().0, 1);
    }
    #[test]
    fn reference_mode_keeps_source_path_and_unsupported_files_do_not_create_records() {
        let (temp, paths, mut library) = fixture();
        let source = temp.0.join("source.gba");
        std::fs::write(&source, b"synthetic data").unwrap();
        let unknown = temp.0.join("unknown.xyz");
        std::fs::write(&unknown, b"data").unwrap();
        let mut importer = Importer {
            library: &mut library,
            paths: &paths,
            policy: StoragePolicy::Reference,
        };
        let Outcome::Imported(_, rom) = importer.import(&source, None, None).unwrap() else {
            panic!("expected import");
        };
        assert_eq!(rom.file_path, std::fs::canonicalize(&source).unwrap());
        assert!(rom.source_path.is_none());
        assert!(importer.import(&unknown, None, None).is_err());
        assert_eq!(importer.library.counts().unwrap().0, 1);
    }
}
