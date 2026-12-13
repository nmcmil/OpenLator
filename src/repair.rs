// SPDX-License-Identifier: BSD-3-Clause
//! Puts back what is in the profile's folders but not in the library. That
//! happens when the library file is replaced by an older one or by another
//! device's: game files, battery saves and save states stay, their records go.
//!
//! Nothing is deleted or overwritten, and the library is copied before its first
//! change. A game the person removed stays removed: its file is meant to be left.
use crate::{
    Result,
    cancellation::Cancellation,
    domain::{Game, Rom, SaveState, SystemDefinition},
    hardware_save::{self, HardwareSave},
    hashing, invalid, launch, now,
    paths::{Paths, database_path},
    repository::Library,
    state::Manifest,
};
use rusqlite::{Connection, OpenFlags, params};
use serde::{Deserialize, Serialize};
use std::{
    collections::{BTreeMap, BTreeSet, HashSet},
    fs::Metadata,
    path::{Path, PathBuf},
    time::{SystemTime, UNIX_EPOCH},
};

/// Library copies that are asked which game an unknown id was.
const COPIES: usize = 10;

#[derive(Debug, Default, Clone, PartialEq)]
pub struct Found {
    /// Titles of the games put back.
    pub games: Vec<String>,
    /// Games whose file was found in another place.
    pub located: usize,
    pub states: usize,
    pub saves: usize,
    /// Battery saves that stay where they are: of a game that has another save,
    /// or of no game that can be named.
    pub left: usize,
}

impl Found {
    pub fn add(&mut self, more: Found) {
        self.games.extend(more.games);
        self.located += more.located;
        self.states += more.states;
        self.saves += more.saves;
        self.left = more.left;
    }
    /// What the person is told, if anything.
    pub fn message(&self) -> Option<String> {
        match self.games.as_slice() {
            [] => (self.states + self.saves > 0)
                .then(|| "Saves that were missing from the library are back".into()),
            [title] => Some(format!("{title} was missing from the library and is back")),
            all => Some(format!(
                "{} games were missing from the library and are back",
                all.len()
            )),
        }
    }
}

/// Which game an id of some library belonged to.
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord)]
struct Owner {
    md5: String,
    game: Option<String>,
}
type Owners = BTreeMap<String, Owner>;

/// A file in the games folder that no record names.
struct Loose {
    path: PathBuf,
    system: SystemDefinition,
    relative: String,
    metadata: Metadata,
}

/// Checksums of loose files already looked at. Lives in the cache: losing it
/// only means reading the files again.
#[derive(Debug, Clone, Serialize, Deserialize)]
struct Seen {
    size: u64,
    modified: f64,
    md5: String,
    /// The size the library knows it by.
    file_size: u64,
}
type Notes = BTreeMap<String, Seen>;

fn seconds(time: std::io::Result<SystemTime>) -> f64 {
    time.ok()
        .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
        .map_or(0.0, |t| t.as_secs_f64())
}
fn notes_path(paths: &Paths) -> PathBuf {
    paths.cache.join("loose-games.json")
}
fn notes(paths: &Paths) -> Notes {
    std::fs::read(notes_path(paths))
        .ok()
        .and_then(|bytes| serde_json::from_slice(&bytes).ok())
        .unwrap_or_default()
}
fn listed_before<'a>(notes: &'a Notes, file: &Loose) -> Option<&'a Seen> {
    notes.get(&file.relative).filter(|seen| {
        seen.size == file.metadata.len() && seen.modified == seconds(file.metadata.modified())
    })
}
fn lower_stem(name: &str) -> String {
    Path::new(name)
        .file_stem()
        .map(|s| s.to_string_lossy().to_lowercase())
        .unwrap_or_default()
}
/// The name without the "-1A2B3C4D" or "-1A2B3C4D-2" that the importer adds when
/// another file has it already. `md5` is checked where it is known.
fn plain_name(name: &str, md5: Option<&str>) -> String {
    let (stem, suffix) = match name.rsplit_once('.') {
        Some((stem, suffix)) if !stem.is_empty() => (stem, format!(".{suffix}")),
        _ => (name, String::new()),
    };
    let tagged = |text: &str| -> Option<String> {
        let (before, tag) = text.rsplit_once('-')?;
        let right = tag.len() == 8
            && tag.bytes().all(|b| b.is_ascii_hexdigit())
            && md5.is_none_or(|md5| md5.get(..8).is_some_and(|m| m.eq_ignore_ascii_case(tag)));
        (right && !before.is_empty()).then(|| before.to_owned())
    };
    let numbered = || {
        let (before, count) = stem.rsplit_once('-')?;
        count.parse::<u32>().ok()?;
        tagged(before)
    };
    let plain = tagged(stem).or_else(numbered);
    plain.unwrap_or_else(|| stem.to_owned()) + &suffix
}

/// Files in the games folder without a record, as the importer would have put
/// them there. Tracks belong to their sheet and are none.
fn loose(library: &Library, paths: &Paths) -> Result<Vec<Loose>> {
    let listed: HashSet<PathBuf> = library.roms()?.into_iter().map(|r| r.file_path).collect();
    let mut out = Vec::new();
    for system in library.systems(false)? {
        let folder = paths.roms().join(&system.id);
        let Ok(entries) = std::fs::read_dir(&folder) else {
            continue;
        };
        let mut files: Vec<(PathBuf, Metadata)> = entries
            .flatten()
            .filter(|e| e.file_type().is_ok_and(|kind| kind.is_file()))
            .filter(|e| !e.file_name().to_string_lossy().starts_with('.'))
            .filter_map(|e| Some((e.path(), e.metadata().ok()?)))
            .filter(|(path, metadata)| metadata.len() > 0 && database_path(path).is_ok())
            .collect();
        files.sort_by(|a, b| a.0.cmp(&b.0));
        if files.iter().all(|(path, _)| listed.contains(path)) {
            continue;
        }
        let tracks: HashSet<PathBuf> = files
            .iter()
            .filter_map(|(path, _)| launch::tracks(path).ok())
            .flatten()
            .map(|name| folder.join(name))
            .collect();
        for (path, metadata) in files {
            let extension = path
                .extension()
                .map(|e| e.to_string_lossy().to_lowercase())
                .unwrap_or_default();
            if listed.contains(&path)
                || tracks.contains(&path)
                || !system.supports_extension(&extension)
            {
                continue;
            }
            let Some(relative) = path
                .strip_prefix(paths.roms())
                .ok()
                .and_then(|p| p.to_str())
                .map(str::to_owned)
            else {
                continue;
            };
            out.push(Loose {
                path,
                system: system.clone(),
                relative,
                metadata,
            });
        }
    }
    Ok(out)
}

/// The loose files that may be a lost game.
fn candidates(library: &Library, paths: &Paths) -> Result<Vec<Loose>> {
    let mut loose = loose(library, paths)?;
    if loose.is_empty() {
        return Ok(loose);
    }
    // Before removals were noted: this very library once added a game of that
    // name and has none now, so the person took it out.
    let known: HashSet<String> = library
        .roms()?
        .iter()
        .map(|rom| lower_stem(&rom.file_name))
        .collect();
    let gone: HashSet<String> = library
        .added_names()?
        .iter()
        .map(|name| lower_stem(name))
        .filter(|stem| !known.contains(stem))
        .collect();
    let notes = notes(paths);
    let mut failed = None;
    loose.retain(|file| {
        let name = file
            .path
            .file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_default();
        if gone.contains(&lower_stem(&name)) || gone.contains(&lower_stem(&plain_name(&name, None)))
        {
            return false;
        }
        let Some(seen) = listed_before(&notes, file) else {
            return true;
        };
        wanted(library, &seen.md5, seen.file_size).unwrap_or_else(|error| {
            failed.get_or_insert(error);
            false
        })
    });
    failed.map_or(Ok(loose), Err)
}
/// Whether a loose file with this checksum brings something back.
fn wanted(library: &Library, md5: &str, size: u64) -> Result<bool> {
    Ok(match library.find_rom(md5, size)? {
        Some(rom) => !rom.file_path.is_file(),
        None => !library.was_removed(md5, size)?,
    })
}
/// Whether `games` has anything to read. Looks at names only.
pub fn needed(library: &Library, paths: &Paths) -> Result<bool> {
    Ok(!candidates(library, paths)?.is_empty())
}

/// Copies the library before the first change of a run.
struct Safe<'a> {
    paths: &'a Paths,
    done: bool,
}
impl Safe<'_> {
    fn keep(&mut self, library: &Library) -> Result<()> {
        if self.done {
            return Ok(());
        }
        let folder = self.paths.library_copies();
        std::fs::create_dir_all(&folder)?;
        let stamp = chrono::Utc::now().format("%Y%m%d-%H%M%S");
        let target = (0..1000)
            .map(|n| match n {
                0 => folder.join(format!("Library-{stamp}.sqlite3")),
                n => folder.join(format!("Library-{stamp}-{n}.sqlite3")),
            })
            .find(|path| !path.exists())
            .ok_or_else(|| invalid("The library could not be copied."))?;
        library
            .connection
            .execute("VACUUM INTO ?", [database_path(&target)?])?;
        std::fs::File::open(&target)?.sync_all()?;
        self.done = true;
        Ok(())
    }
}

/// Every save state folder: the bundle and what its own file says.
fn bundles(paths: &Paths) -> Vec<(PathBuf, Manifest)> {
    let folders = |path: &Path| -> Vec<PathBuf> {
        let mut all: Vec<PathBuf> = std::fs::read_dir(path)
            .into_iter()
            .flatten()
            .flatten()
            .filter(|e| e.file_type().is_ok_and(|kind| kind.is_dir()))
            .map(|e| e.path())
            .collect();
        all.sort();
        all
    };
    folders(&paths.saves())
        .iter()
        .flat_map(|game| folders(game))
        .filter(|path| path.extension().is_some_and(|e| e == "oesavestate"))
        .filter_map(|path| {
            let manifest = crate::state::manifest(&path).ok()?;
            let named = path.file_stem()?.to_str()? == manifest.id;
            (named && manifest.format_version == 1 && !manifest.rom_md5.is_empty())
                .then_some((path, manifest))
        })
        .collect()
}

/// Who the ids were that this library does not know.
fn owners(paths: &Paths, bundles: &[(PathBuf, Manifest)]) -> Owners {
    let mut out = Owners::new();
    let mut copies: Vec<PathBuf> = std::fs::read_dir(paths.library_copies())
        .into_iter()
        .flatten()
        .flatten()
        .map(|e| e.path())
        .filter(|path| path.extension().is_some_and(|e| e == "sqlite3"))
        .collect();
    copies.sort();
    for copy in copies.iter().rev().take(COPIES) {
        let _ = (|| -> Result<()> {
            let connection = Connection::open_with_flags(copy, OpenFlags::SQLITE_OPEN_READ_ONLY)?;
            let mut query = connection.prepare("SELECT id,game_id,md5 FROM roms")?;
            let rows = query.query_map([], |r| {
                Ok((
                    r.get::<_, String>(0)?,
                    Owner {
                        game: r.get(1)?,
                        md5: r.get::<_, String>(2)?.to_uppercase(),
                    },
                ))
            })?;
            for row in rows {
                let (rom, owner) = row?;
                out.entry(rom).or_insert(owner);
            }
            Ok(())
        })();
    }
    for (path, manifest) in bundles {
        let game = path
            .parent()
            .and_then(|p| p.file_name())
            .map(|n| n.to_string_lossy().into_owned())
            .filter(|id| uuid::Uuid::parse_str(id).is_ok());
        let owner = Owner {
            md5: manifest.rom_md5.to_uppercase(),
            game,
        };
        out.insert(manifest.rom_id.clone(), owner);
    }
    for (rom, label) in hardware_save::labels(&paths.battery_saves()) {
        let owner = Owner {
            md5: label.rom_md5.to_uppercase(),
            game: label.game_id,
        };
        out.insert(rom, owner);
    }
    out
}

/// Battery saves and save states of games the library has. Small files only, so
/// it runs before the library is shown.
pub fn saves(library: &mut Library, paths: &Paths) -> Result<Found> {
    let mut safe = Safe { paths, done: false };
    saves_with(library, paths, &mut safe, None)
}
/// `only`: the games (checksums) that may change. Beside the window another one
/// may be playing, and its save is on disk a moment before it is recorded.
fn saves_with(
    library: &mut Library,
    paths: &Paths,
    safe: &mut Safe<'_>,
    only: Option<&BTreeSet<String>>,
) -> Result<Found> {
    let free = |md5: &str| only.is_none_or(|only| only.contains(md5));
    let mut found = Found::default();
    let roms = library.roms()?;
    let by_md5: BTreeMap<String, &Rom> = roms.iter().map(|r| (r.md5.to_uppercase(), r)).collect();
    let bundles = bundles(paths);
    let known = library.save_ids()?;
    let states: Vec<SaveState> = bundles
        .iter()
        .filter(|(_, manifest)| !known.contains(&manifest.id))
        .filter_map(|(path, manifest)| {
            let md5 = manifest.rom_md5.to_uppercase();
            let rom = by_md5.get(&md5).filter(|_| free(&md5))?;
            record(path, manifest, rom)
        })
        .collect();
    if !states.is_empty() {
        safe.keep(library)?;
        let transaction = library.connection.transaction()?;
        for state in &states {
            crate::repository::insert_save(&transaction, state)?;
        }
        transaction.commit()?;
        found.states = states.len();
    }

    let here: BTreeMap<&str, &Rom> = roms.iter().map(|r| (r.id.as_str(), r)).collect();
    let owners = owners(paths, &bundles);
    let mut orphans: BTreeMap<String, Vec<(SystemTime, PathBuf)>> = BTreeMap::new();
    for (id, path, time) in hardware_save::all(&paths.battery_saves()) {
        match (here.get(id.as_str()), owners.get(&id)) {
            (Some(rom), _) => HardwareSave::for_rom(paths, rom).label(),
            (None, Some(owner)) if by_md5.contains_key(&owner.md5) => {
                orphans
                    .entry(owner.md5.clone())
                    .or_default()
                    .push((time, path));
            }
            _ => found.left += 1,
        }
    }
    for (md5, mut saves) in orphans {
        saves.sort();
        let slot = HardwareSave::for_rom(paths, by_md5[&md5]);
        let mut newest = saves.pop();
        if free(&md5) && slot.modified().is_none() {
            if let Some((_, path)) = newest.take() {
                if slot.adopt(&path)? {
                    found.saves += 1;
                } else {
                    newest = Some((UNIX_EPOCH, path));
                }
            }
        }
        // A copy of the save in use is nothing the person misses.
        let current = std::fs::read(slot.path()).unwrap_or_default();
        found.left += saves
            .iter()
            .chain(&newest)
            .filter(|(_, path)| std::fs::read(path).is_ok_and(|bytes| bytes != current))
            .count();
    }
    Ok(found)
}
fn record(path: &Path, manifest: &Manifest, rom: &Rom) -> Option<SaveState> {
    let state = std::fs::metadata(path.join("State")).ok()?;
    database_path(path).ok()?;
    let preview = path.join("ScreenShot.png");
    (state.is_file() && state.len() > 0).then(|| SaveState {
        id: manifest.id.clone(),
        rom_id: rom.id.clone(),
        core_identifier: manifest.core_identifier.clone(),
        core_version: manifest.core_version.clone(),
        file_path: path.to_owned(),
        name: manifest.name.clone(),
        timestamp: chrono::DateTime::parse_from_rfc3339(&manifest.timestamp)
            .map_or_else(|_| seconds(state.modified()), |t| t.timestamp() as f64),
        user_description: manifest.user_description.clone(),
        preview_path: preview.is_file().then_some(preview),
    })
}

/// Game files without a record. Reads every one it has not seen, so it runs
/// beside the window.
pub fn games(library: &mut Library, paths: &Paths, cancel: &Cancellation) -> Result<Found> {
    let mut found = Found::default();
    let candidates = candidates(library, paths)?;
    if candidates.is_empty() {
        return Ok(found);
    }
    let mut safe = Safe { paths, done: false };
    let mut notes = notes(paths);
    let owners = owners(paths, &bundles(paths));
    let mut back = BTreeSet::new();
    for file in candidates {
        cancel.check()?;
        // One that cannot be read, or that vanished, is looked at next time.
        let result = put_back(library, &file, &mut notes, &owners, &mut safe, cancel);
        cancel.check()?;
        match result {
            Ok(Back::Game { title, md5 }) => {
                found.games.push(title);
                back.insert(md5.to_uppercase());
            }
            Ok(Back::Located) => found.located += 1,
            Ok(Back::Nothing) => {}
            Err(error) => eprintln!("openlator: {} was not added: {error}", file.relative),
        }
        crate::paths::atomic_write(&notes_path(paths), &serde_json::to_vec(&notes)?)?;
    }
    if !found.games.is_empty() {
        found.add(saves_with(library, paths, &mut safe, Some(&back))?);
    }
    Ok(found)
}
enum Back {
    Game { title: String, md5: String },
    Located,
    Nothing,
}
fn put_back(
    library: &mut Library,
    file: &Loose,
    notes: &mut Notes,
    owners: &Owners,
    safe: &mut Safe<'_>,
    cancel: &Cancellation,
) -> Result<Back> {
    let paths = safe.paths;
    let inspection = hashing::inspect(&file.path, &file.system.id)?;
    let hash = hashing::fingerprint_cancellable(&file.path, inspection.md5_offset, cancel)?;
    let modified = seconds(file.metadata.modified());
    notes.insert(
        file.relative.clone(),
        Seen {
            size: file.metadata.len(),
            modified,
            md5: hash.md5.clone(),
            file_size: hash.file_size,
        },
    );
    if !wanted(library, &hash.md5, hash.file_size)? {
        return Ok(Back::Nothing);
    }
    safe.keep(library)?;
    if let Some(rom) = library.find_rom(&hash.md5, hash.file_size)? {
        library.relocate_rom(&rom.id, &file.path)?;
        return Ok(Back::Located);
    }
    let name = file
        .path
        .file_name()
        .and_then(|n| n.to_str())
        .ok_or_else(|| invalid("This filename cannot be used."))?;
    let name = plain_name(name, Some(&hash.md5));
    let (rom, game) = ids(library, paths, &hash.md5, owners)?;
    let mut game = Game {
        id: game,
        system_id: file.system.id.clone(),
        name: crate::importer::display_name(&name),
        title: None,
        game_description: None,
        rating: 0,
        status: 0,
        import_date: if modified > 0.0 {
            modified.min(now())
        } else {
            now()
        },
        artwork_path: None,
    };
    let rom = Rom {
        id: rom,
        game_id: game.id.clone(),
        file_path: file.path.clone(),
        source_path: None,
        file_name: name,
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
    crate::importer::describe(paths, &mut game, &rom, cancel);
    cancel.check()?;
    library.insert_game(&game, &rom, None)?;
    Ok(Back::Game {
        title: game.display_title().to_owned(),
        md5: rom.md5,
    })
}

/// The ids the game had, so that its saves are found under them; of several, the
/// one with the newest battery save. A game nobody remembers gets ids made from
/// its checksum: two devices that put it back then agree.
fn ids(library: &Library, paths: &Paths, md5: &str, owners: &Owners) -> Result<(String, String)> {
    let saved: BTreeMap<String, SystemTime> = hardware_save::all(&paths.battery_saves())
        .into_iter()
        .map(|(id, _, time)| (id, time))
        .collect();
    let mut before: Vec<_> = owners
        .iter()
        .filter(|(id, owner)| {
            owner.md5.eq_ignore_ascii_case(md5) && uuid::Uuid::parse_str(id).is_ok()
        })
        .map(|(id, owner)| (saved.get(id), id, owner))
        .collect();
    before.sort();
    let (rom, game) = match before.pop() {
        Some((_, id, owner)) => (id.clone(), owner.game.clone()),
        None => (made("rom", md5), None),
    };
    let game = game.unwrap_or_else(|| made("game", md5));
    let taken = |table: &str, id: &str| -> Result<bool> {
        let query = format!("SELECT count(*) FROM {table} WHERE id=?");
        let count: u32 = library.connection.query_row(&query, [id], |r| r.get(0))?;
        Ok(count > 0)
    };
    Ok((
        if taken("roms", &rom)? {
            crate::new_id()
        } else {
            rom
        },
        if taken("games", &game)? {
            crate::new_id()
        } else {
            game
        },
    ))
}
fn made(kind: &str, md5: &str) -> String {
    use md5::{Digest, Md5};
    let digest = Md5::digest(format!("openlator {kind} {}", md5.to_uppercase()));
    uuid::Builder::from_md5_bytes(digest.into())
        .into_uuid()
        .to_string()
        .to_uppercase()
}

impl Library {
    /// Every game file in the library.
    pub(crate) fn roms(&self) -> Result<Vec<Rom>> {
        let mut query = self.connection.prepare("SELECT * FROM roms ORDER BY id")?;
        let rows = query.query_map([], crate::repository::read_rom)?;
        rows.map(|row| Ok(self.rom_here(row?))).collect()
    }
    fn save_ids(&self) -> Result<BTreeSet<String>> {
        let mut query = self.connection.prepare("SELECT id FROM save_states")?;
        let ids = query.query_map([], |r| r.get(0))?;
        Ok(ids.collect::<rusqlite::Result<_>>()?)
    }
    /// File names of every import that went well.
    fn added_names(&self) -> Result<Vec<String>> {
        let mut query = self
            .connection
            .prepare("SELECT source_path FROM import_queue WHERE state='completed'")?;
        let names = query.query_map([], |r| r.get::<_, String>(0))?;
        names
            .map(|path| {
                let path = PathBuf::from(path?);
                Ok(path
                    .file_name()
                    .map(|n| n.to_string_lossy().into_owned())
                    .unwrap_or_default())
            })
            .collect()
    }
    fn was_removed(&self, md5: &str, size: u64) -> Result<bool> {
        let count: u32 = self.connection.query_row(
            "SELECT count(*) FROM removed_games WHERE md5=? AND file_size=?",
            params![md5, size],
            |r| r.get(0),
        )?;
        Ok(count > 0)
    }
}

#[cfg(test)]
#[path = "repair_tests.rs"]
mod tests;
