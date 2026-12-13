// SPDX-License-Identifier: BSD-3-Clause
//! What would stop a game from starting, found before its core runs, so the person
//! gets a specific prompt with the fix instead of a core's refusal.
use crate::{
    Result,
    domain::{BiosRequirement, SystemFileRule},
    state::BiosStatus,
};
use std::{
    collections::BTreeSet,
    io::Read,
    path::{Path, PathBuf},
};

pub const ARCADE: &str = "openemu.system.arcade";

#[derive(Debug, Clone, PartialEq)]
pub enum Problem {
    /// The library's game file is no longer where it was imported.
    MissingRom { path: PathBuf },
    /// A disc sheet (.cue, .gdi, .m3u) names files that are not beside it.
    MissingTracks {
        sheet: PathBuf,
        missing: Vec<String>,
    },
    /// An archive that holds no game, several, or another system's game.
    Archive(ArchiveProblem),
    /// No installed core plays this system.
    NoCore(Unavailable),
    /// The file is not a game image for this system (damaged, still packed, other kind).
    NotAGame { reason: String },
    /// System files (BIOS) the core needs are missing or wrong.
    SystemFiles {
        files: Vec<(BiosRequirement, BiosStatus)>,
        any: bool,
    },
}

/// Why no installed core plays a system.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Unavailable {
    /// Its emulators' licences forbid redistribution (3DO, 32X).
    Licence,
    /// No core OpenLator ships plays it on this CPU (or on any yet).
    ThisDevice,
    /// A core is built for this CPU, but this copy of OpenLator lacks it.
    Missing,
}

#[derive(Debug, Clone, PartialEq)]
pub enum ArchiveProblem {
    Empty,
    Several(usize),
    /// Holds a game for this other system.
    OtherSystem(&'static str),
}

/// Files a disc sheet lists that are not in its folder (names as the sheet writes them).
pub fn missing_tracks(sheet: &Path) -> Result<Vec<String>> {
    let folder = sheet.parent().unwrap_or(Path::new("."));
    let mut missing = tracks(sheet)?;
    missing.retain(|name| !folder.join(name).is_file());
    Ok(missing)
}
/// Files a disc sheet lists, each once; none for any other file.
pub(crate) fn tracks(sheet: &Path) -> Result<Vec<String>> {
    let extension = extension(sheet);
    if !matches!(extension.as_str(), "cue" | "gdi" | "m3u") {
        return Ok(Vec::new());
    }
    let mut bytes = Vec::new();
    std::fs::File::open(sheet)?
        .take(1024 * 1024)
        .read_to_end(&mut bytes)?;
    let text = String::from_utf8_lossy(&bytes);
    let mut tracks = Vec::new();
    for line in text.lines().map(str::trim) {
        let name = match extension.as_str() {
            "cue" if line.len() > 5 && line[..5].eq_ignore_ascii_case("FILE ") => {
                quoted_or_word(&line[5..])
            }
            // gdi: "<track> <lba> <type> <sector size> <file> <offset>"; the first line counts tracks.
            "gdi" => line
                .split_whitespace()
                .nth(4)
                .and_then(|_| line.splitn(5, char::is_whitespace).nth(4))
                .and_then(quoted_or_word),
            "m3u" if !line.is_empty() && !line.starts_with('#') => Some(line.to_string()),
            _ => None,
        };
        if let Some(name) = name.filter(|n| !n.is_empty()) {
            if !tracks.contains(&name) {
                tracks.push(name);
            }
        }
    }
    Ok(tracks)
}

fn quoted_or_word(text: &str) -> Option<String> {
    let text = text.trim_start();
    if let Some(rest) = text.strip_prefix('"') {
        return rest.split('"').next().map(str::to_string);
    }
    text.split_whitespace().next().map(str::to_string)
}

fn extension(path: &Path) -> String {
    path.extension()
        .and_then(|e| e.to_str())
        .unwrap_or("")
        .to_ascii_lowercase()
}

/// Why a cartridge image cannot be a game for `system`, from its first bytes; `None`
/// when it looks right or the system has no fixed header to check.
pub fn dump_problem(system: &str, file_name: &str, header: &[u8]) -> Option<String> {
    let at = |offset: usize, bytes: &[u8]| header.get(offset..offset + bytes.len()) == Some(bytes);
    let reason = match system {
        "openemu.system.n64" => {
            let magic = [
                [0x80, 0x37, 0x12, 0x40], // .z64, big-endian
                [0x37, 0x80, 0x40, 0x12], // .v64, byte-swapped
                [0x40, 0x12, 0x37, 0x80], // .n64, little-endian
            ];
            (!magic.iter().any(|m| at(0, m)))
                .then_some("it does not start with a Nintendo 64 cartridge header")
        }
        "openemu.system.fds" => (!at(0, b"FDS\x1a") && !at(0, b"\x01*NINTENDO-HVC*"))
            .then_some("it is not a Disk System disk image"),
        "openemu.system.gb" | "openemu.system.gbc" => {
            (!at(0x104, &[0xCE, 0xED, 0x66, 0x66])).then_some("it has no Game Boy cartridge header")
        }
        "openemu.system.gba" => (header.get(0xB2) != Some(&0x96))
            .then_some("it has no Game Boy Advance cartridge header"),
        _ => None,
    }?;
    let packed = [
        b"PK\x03\x04".as_slice(),
        b"7z\xbc\xaf",
        b"Rar!",
        b"\x1f\x8b",
    ]
    .iter()
    .any(|m| at(0, m));
    Some(if packed {
        format!("{file_name} is still compressed: {reason}")
    } else {
        format!("{reason}; the file may be damaged or a different kind of file")
    })
}

/// The console a bare cartridge image belongs to, from its header.
pub fn sniff_system(bytes: &[u8]) -> Option<&'static str> {
    let at = |offset: usize, magic: &[u8]| bytes.get(offset..offset + magic.len()) == Some(magic);
    if at(0, &[0x80, 0x37, 0x12, 0x40]) || at(0, &[0x37, 0x80, 0x40, 0x12]) {
        return Some("openemu.system.n64");
    }
    if at(0, b"NES\x1a") {
        return Some("openemu.system.nes");
    }
    if at(0, b"FDS\x1a") {
        return Some("openemu.system.fds");
    }
    if at(0x104, &[0xCE, 0xED, 0x66, 0x66]) {
        return Some("openemu.system.gb");
    }
    if bytes.get(0xB2) == Some(&0x96) && at(4, &[0x24, 0xFF, 0xAE, 0x51]) {
        return Some("openemu.system.gba");
    }
    if at(0x100, b"SEGA") {
        return Some("openemu.system.sg");
    }
    // SNES: an internal header whose checksum and complement add to $FFFF, at LoROM or
    // HiROM, with or without a 512-byte copier header.
    for base in [0x7FC0usize, 0xFFC0, 0x81C0, 0x101C0] {
        if let Some(h) = bytes.get(base..base + 0x20) {
            let complement = u16::from_le_bytes([h[0x1C], h[0x1D]]);
            let checksum = u16::from_le_bytes([h[0x1E], h[0x1F]]);
            if complement ^ checksum == 0xFFFF && checksum != 0 && checksum != 0xFFFF {
                return Some("openemu.system.snes");
            }
        }
    }
    None
}

/// For a game kept in an archive: whether it holds no game, several, or (for an
/// arcade entry) a home console's cartridge. `read` gives an entry's first bytes.
pub fn archive_problem(
    system: &str,
    entries: &[(String, i64)],
    supported: &BTreeSet<String>,
    read: impl Fn(&str) -> Option<Vec<u8>>,
) -> Option<ArchiveProblem> {
    let files: Vec<&(String, i64)> = entries.iter().filter(|(p, _)| !p.ends_with('/')).collect();
    if files.is_empty() {
        return Some(ArchiveProblem::Empty);
    }
    if system == ARCADE {
        // A real arcade set holds several chip dumps; a single file is worth a look.
        if let [(path, _)] = files.as_slice() {
            if let Some(other) = read(path).as_deref().and_then(sniff_system) {
                return Some(ArchiveProblem::OtherSystem(other));
            }
        }
        return None;
    }
    let games = files
        .iter()
        .filter(|(p, _)| supported.contains(&extension(Path::new(p))))
        .count();
    match games {
        0 => Some(ArchiveProblem::Empty),
        1 => None,
        n => Some(ArchiveProblem::Several(n)),
    }
}

/// Systems left out only because every emulator for them forbids redistribution
/// (Opera and FreeDO for 3DO, PicoDrive for 32X: noncommercial terms).
pub fn licence_blocked(system_id: &str) -> bool {
    matches!(system_id, "openemu.system.3do" | "openemu.system.32x")
}

/// Why no installed core plays `system_id` on this CPU, from the core catalog.
pub fn unavailable(system_id: &str) -> Unavailable {
    let catalog = serde_json::from_str(include_str!("../Packaging/libretro-cores.json"))
        .unwrap_or(serde_json::Value::Null);
    unavailable_in(&catalog, system_id, std::env::consts::ARCH)
}

/// A catalog core ships on `arch` when it is bundled and its `arches` (absent: all) name it.
fn unavailable_in(catalog: &serde_json::Value, system_id: &str, arch: &str) -> Unavailable {
    if licence_blocked(system_id) {
        return Unavailable::Licence;
    }
    let ships = catalog["cores"]
        .as_array()
        .into_iter()
        .flatten()
        .any(|core| {
            core["bundle"].as_bool().unwrap_or(true)
                && core["systems"]
                    .as_array()
                    .is_some_and(|s| s.iter().any(|x| x.as_str() == Some(system_id)))
                && core["arches"]
                    .as_array()
                    .is_none_or(|a| a.iter().any(|x| x.as_str() == Some(arch)))
        });
    if ships {
        Unavailable::Missing
    } else {
        Unavailable::ThisDevice
    }
}

/// The system files a launch still needs, with what is wrong with each.
pub fn system_file_problem(
    all: &[BiosRequirement],
    system: &str,
    rule: SystemFileRule,
    rom_name: &str,
    status: impl Fn(&BiosRequirement) -> BiosStatus,
    shipped: impl Fn(&BiosRequirement) -> bool,
) -> Option<Problem> {
    let installed = |r: &BiosRequirement| status(r) == BiosStatus::Installed || shipped(r);
    let needed = BiosRequirement::needed(all, system, rule, rom_name, installed);
    if needed.is_empty() {
        return None;
    }
    Some(Problem::SystemFiles {
        files: needed.into_iter().map(|r| (r.clone(), status(r))).collect(),
        any: rule == SystemFileRule::Any,
    })
}

/// What the launch prompt's button does.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PromptAction {
    /// OK only.
    None = 0,
    /// A file chooser; the file comes back with `identifier` (Event::InstallBios).
    Browse = 1,
    /// Play: Event::Play(identifier).
    Play = 2,
    /// Settings → Controls with input device `identifier` selected.
    Controls = 3,
}

/// The words and the fix of one launch prompt.
#[derive(Debug, Clone, PartialEq)]
pub struct Prompt {
    pub title: String,
    pub message: String,
    pub problem: Option<String>,
    pub action_label: String,
    pub action: PromptAction,
    pub identifier: String,
}

/// The game a prompt is about.
pub struct Subject<'a> {
    pub game_id: &'a str,
    pub rom_id: Option<&'a str>,
    pub title: &'a str,
    pub file_name: &'a str,
    pub folder: &'a str,
    pub system_name: &'a str,
}

/// Identifier prefixes the prompt's file chooser answers with (Event::InstallBios).
pub const FIX_PREFIX: &str = "launch\n";
/// Identifier prefix for "play with this core" (Event::Play).
pub const CORE_PREFIX: &str = "core\n";

pub fn system_file_fix(files: &[&BiosRequirement]) -> String {
    let ids: Vec<String> = files.iter().map(|r| r.id()).collect();
    format!("{FIX_PREFIX}bios\n{}", ids.join("\n"))
}

fn size_text(bytes: u64) -> String {
    match bytes {
        n if n >= 1024 * 1024 && n % (1024 * 1024) == 0 => format!("{} MB", n / (1024 * 1024)),
        n if n >= 1024 => format!("{} KB", n.div_ceil(1024)),
        n => format!("{n} bytes"),
    }
}

/// The names an engine accepts for a file (Genesis Plus GX opens bios_CD_U.bin).
fn file_names(file: &str) -> String {
    match file.strip_prefix("BIOS_CD_") {
        Some(rest) => format!("{file} or bios_CD_{rest}"),
        None => file.to_string(),
    }
}

fn file_phrase(r: &BiosRequirement) -> String {
    match r.file_size {
        Some(size) => format!(
            "{} ({}, {})",
            r.description,
            file_names(&r.file_name),
            size_text(size)
        ),
        None => format!("{} ({})", r.description, file_names(&r.file_name)),
    }
}

fn list(items: &[String], last: &str) -> String {
    match items {
        [] => String::new(),
        [one] => one.clone(),
        [rest @ .., end] => format!("{} {last} {end}", rest.join(", ")),
    }
}

pub fn prompt(
    problem: &Problem,
    subject: &Subject,
    system_name_of: impl Fn(&str) -> String,
) -> Prompt {
    let ok = |title: String, message: String| Prompt {
        title,
        message,
        problem: None,
        action_label: String::new(),
        action: PromptAction::None,
        identifier: String::new(),
    };
    let system = subject.system_name;
    let file = subject.file_name;
    match problem {
        Problem::MissingRom { .. } => Prompt {
            title: "Game file not found".into(),
            message: format!(
                "OpenLator can't find {file}. It was in {}. If you moved or renamed it, locate it and OpenLator checks that it is the same game.",
                subject.folder
            ),
            problem: None,
            action_label: "Locate…".into(),
            action: PromptAction::Browse,
            identifier: format!("{FIX_PREFIX}locate\n{}", subject.rom_id.unwrap_or_default()),
        },
        Problem::MissingTracks { missing, .. } => {
            let first = missing.first().cloned().unwrap_or_default();
            let more = match missing.len() {
                0 | 1 => String::new(),
                2 => " One more file is missing too.".into(),
                n => format!(" {} more files are missing too.", n - 1),
            };
            Prompt {
                title: "Disc file missing".into(),
                message: format!(
                    "{file} needs {first} in the same folder ({}), but it isn't there.{more} Locate it and OpenLator copies it next to the game.",
                    subject.folder
                ),
                problem: None,
                action_label: "Locate…".into(),
                action: PromptAction::Browse,
                identifier: format!(
                    "{FIX_PREFIX}track\n{}\n{first}",
                    subject.rom_id.unwrap_or_default()
                ),
            }
        }
        Problem::Archive(ArchiveProblem::Empty) => ok(
            "No game in this archive".into(),
            format!("{file} doesn't hold a {system} game. Import the game file itself."),
        ),
        Problem::Archive(ArchiveProblem::Several(n)) => ok(
            "Several games in one archive".into(),
            format!(
                "{file} holds {n} games. Import it again and OpenLator adds each game on its own."
            ),
        ),
        Problem::Archive(ArchiveProblem::OtherSystem(other)) => {
            let other = system_name_of(other);
            ok(
                format!("This is a {other} game"),
                format!(
                    "{file} holds a {other} game, filed under {system}. Import it again as a {other} game to play it."
                ),
            )
        }
        Problem::NoCore(Unavailable::Licence) => ok(
            format!("No {system} emulator"),
            format!(
                "The {system} emulators' licences forbid redistribution, so OpenLator can't include one and {} can't start.",
                subject.title
            ),
        ),
        Problem::NoCore(Unavailable::ThisDevice) => ok(
            format!("{system} isn't available on this device yet"),
            format!(
                "OpenLator doesn't have a {system} emulator for this device yet, so {} can't start.",
                subject.title
            ),
        ),
        Problem::NoCore(Unavailable::Missing) => ok(
            format!("{system} emulator missing"),
            format!(
                "This copy of OpenLator is missing its built-in {system} emulator, so {} can't start.",
                subject.title
            ),
        ),
        Problem::NotAGame { reason } => ok(
            "This file can't be played".into(),
            format!("{file} can't run as a {system} game: {reason}."),
        ),
        Problem::SystemFiles { files, any } => {
            let wrong: Vec<&(BiosRequirement, BiosStatus)> = files
                .iter()
                .filter(|(_, s)| matches!(s, BiosStatus::Invalid(_)))
                .collect();
            let needed: Vec<&BiosRequirement> = files.iter().map(|(r, _)| r).collect();
            let (title, message) = if let [(r, _), ..] = wrong.as_slice() {
                (
                    format!("{system} BIOS doesn't match"),
                    format!(
                        "The {} in OpenLator's BIOS folder isn't the right file: {} should be {} with MD5 {}. Choose a good copy and OpenLator checks it.",
                        r.description,
                        r.file_name,
                        r.file_size
                            .map_or_else(|| "a BIOS file".into(), |n| format!("{n} bytes")),
                        r.md5
                    ),
                )
            } else {
                let phrases: Vec<String> = needed.iter().map(|r| file_phrase(r)).collect();
                let what = match (phrases.len(), *any) {
                    (1, _) => format!("the {}", phrases[0]),
                    (_, true) => format!("one of these BIOS files: {}", list(&phrases, "or")),
                    (_, false) => format!("these BIOS files: {}", list(&phrases, "and")),
                };
                (
                    format!("{system} BIOS needed"),
                    format!(
                        "{system} games need {what}. Choose your copy and OpenLator checks it before use."
                    ),
                )
            };
            Prompt {
                title,
                message,
                problem: None,
                action_label: "Browse…".into(),
                action: PromptAction::Browse,
                identifier: system_file_fix(&needed),
            }
        }
    }
}

/// A core that refused the game at load: say which, in its words, and offer the
/// alternative core or the original of a free stand-in the bundle used.
pub fn failure_prompt(
    subject: &Subject,
    core_name: &str,
    error: &str,
    alternative: Option<(&str, &str)>,
    stand_ins: &[&BiosRequirement],
) -> Prompt {
    let reason = error
        .split_once(" could not start this game: ")
        .map_or(error, |(_, reason)| reason)
        .trim_end_matches('.');
    let reported = if reason.ends_with("could not start this game") || reason.is_empty() {
        String::new()
    } else {
        format!(" It reported: {reason}.")
    };
    let title = format!("{core_name} couldn't start {}", subject.title);
    if let Some((id, name)) = alternative {
        return Prompt {
            title,
            message: format!(
                "{reported} {name} also plays {} games.",
                subject.system_name
            )
            .trim_start()
            .to_string(),
            problem: None,
            action_label: format!("Try {name}"),
            action: PromptAction::Play,
            identifier: format!("{CORE_PREFIX}{id}\n{}", subject.game_id),
        };
    }
    if let [first, ..] = stand_ins {
        return Prompt {
            title,
            message: format!(
                "{reported} It ran on a free stand-in for the {}; some games need the original {}. Choose your copy to use it instead.",
                first.description, first.file_name
            )
            .trim_start()
            .to_string(),
            problem: None,
            action_label: "Browse…".into(),
            action: PromptAction::Browse,
            identifier: system_file_fix(stand_ins),
        };
    }
    Prompt {
        title,
        message: format!(
            "{reported} The file may be damaged, or a version this emulator does not support.",
        )
        .trim_start()
        .to_string(),
        problem: None,
        action_label: String::new(),
        action: PromptAction::None,
        identifier: String::new(),
    }
}

/// A prompt's fix is in place: offer to play.
pub fn ready_prompt(subject: &Subject, title: &str, done: &str) -> Prompt {
    Prompt {
        title: title.into(),
        message: format!("{done} Play {} now?", subject.title),
        problem: None,
        action_label: "Play".into(),
        action: PromptAction::Play,
        identifier: subject.game_id.into(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn subject() -> Subject<'static> {
        Subject {
            game_id: "game-1",
            rom_id: Some("rom-1"),
            title: "Super Mario Brothers 2 (Japan)",
            file_name: "Super Mario Brothers 2 (Japan).fds",
            folder: "/games",
            system_name: "Famicom Disk System",
        }
    }

    #[test]
    fn every_hiccup_has_its_own_words_and_fix() {
        let bios = BiosRequirement::bundled().unwrap();
        let name = |id: &str| {
            if id == "openemu.system.snes" {
                "Super Nintendo".to_string()
            } else {
                id.to_string()
            }
        };
        let fds: Vec<_> = bios
            .iter()
            .filter(|r| r.file_name == "disksys.rom")
            .cloned()
            .collect();
        let missing = prompt(
            &Problem::SystemFiles {
                files: vec![(fds[0].clone(), BiosStatus::Missing)],
                any: false,
            },
            &subject(),
            name,
        );
        assert!(
            missing.message.starts_with(
                "Famicom Disk System games need the Disk System BIOS (disksys.rom, 8 KB)."
            ),
            "{}",
            missing.message
        );
        assert_eq!(missing.action, PromptAction::Browse);
        assert_eq!(
            missing.identifier,
            format!("{FIX_PREFIX}bios\n{}", fds[0].id())
        );
        let wrong = prompt(
            &Problem::SystemFiles {
                files: vec![(fds[0].clone(), BiosStatus::Invalid("00".into()))],
                any: false,
            },
            &subject(),
            name,
        );
        assert_eq!(wrong.title, "Famicom Disk System BIOS doesn't match");
        assert!(
            wrong
                .message
                .contains("8192 bytes with MD5 CA30B50F880EB660A320674ED365EF7A")
        );
        let scd: Vec<_> = bios
            .iter()
            .filter(|r| r.system_id == "openemu.system.scd")
            .map(|r| (r.clone(), BiosStatus::Missing))
            .collect();
        let any = prompt(
            &Problem::SystemFiles {
                files: scd,
                any: true,
            },
            &subject(),
            name,
        );
        assert!(
            any.message.contains("one of these BIOS files"),
            "{}",
            any.message
        );
        assert!(
            any.message.contains("BIOS_CD_U.bin or bios_CD_U.bin"),
            "{}",
            any.message
        );
        let tracks = prompt(
            &Problem::MissingTracks {
                sheet: "/games/a.cue".into(),
                missing: vec!["a (Track 2).bin".into(), "b.bin".into()],
            },
            &subject(),
            name,
        );
        assert!(
            tracks
                .message
                .contains("needs a (Track 2).bin in the same folder (/games)")
        );
        assert!(tracks.message.contains("One more file is missing too."));
        assert_eq!(
            tracks.identifier,
            format!("{FIX_PREFIX}track\nrom-1\na (Track 2).bin")
        );
        let moved = prompt(
            &Problem::MissingRom {
                path: "/games/x".into(),
            },
            &subject(),
            name,
        );
        assert_eq!(
            (moved.action, moved.identifier.as_str()),
            (PromptAction::Browse, "launch\nlocate\nrom-1")
        );
        let other = prompt(
            &Problem::Archive(ArchiveProblem::OtherSystem("openemu.system.snes")),
            &subject(),
            name,
        );
        assert_eq!(other.title, "This is a Super Nintendo game");
        let several = prompt(
            &Problem::Archive(ArchiveProblem::Several(3)),
            &subject(),
            name,
        );
        assert!(several.message.contains("holds 3 games"));
        let empty = prompt(&Problem::Archive(ArchiveProblem::Empty), &subject(), name);
        assert_eq!(empty.title, "No game in this archive");
        let core = prompt(&Problem::NoCore(Unavailable::ThisDevice), &subject(), name);
        assert_eq!(
            core.title,
            "Famicom Disk System isn't available on this device yet"
        );
        let dump = prompt(
            &Problem::NotAGame {
                reason: "it is not a Disk System disk image".into(),
            },
            &subject(),
            name,
        );
        assert!(
            dump.message
                .ends_with("game: it is not a Disk System disk image.")
        );
        for p in [
            &missing, &wrong, &tracks, &moved, &other, &several, &empty, &core, &dump,
        ] {
            assert!(
                !p.title.is_empty() && !p.message.contains("rejected"),
                "{p:?}"
            );
        }
    }

    #[test]
    fn a_core_failure_names_the_core_and_offers_the_way_out() {
        let bios = BiosRequirement::bundled().unwrap();
        let fds = bios.iter().find(|r| r.file_name == "disksys.rom").unwrap();
        let error = "Nestopia UE could not start this game: Disk read failed.";
        let alternative = failure_prompt(
            &subject(),
            "Nestopia UE",
            error,
            Some(("org.x", "Other")),
            &[],
        );
        assert_eq!(
            alternative.title,
            "Nestopia UE couldn't start Super Mario Brothers 2 (Japan)"
        );
        assert!(
            alternative
                .message
                .starts_with("It reported: Disk read failed.")
        );
        assert_eq!(
            alternative.identifier,
            format!("{CORE_PREFIX}org.x\ngame-1")
        );
        let stand_in = failure_prompt(&subject(), "Nestopia UE", error, None, &[fds]);
        assert_eq!(stand_in.action, PromptAction::Browse);
        assert!(stand_in.message.contains("original disksys.rom"));
        let plain = failure_prompt(
            &subject(),
            "Nestopia UE",
            "Nestopia UE could not start this game",
            None,
            &[],
        );
        assert_eq!(plain.action, PromptAction::None);
        assert!(!plain.message.starts_with(' '));
    }

    #[test]
    fn disc_sheets_report_each_missing_track_by_the_name_they_use() {
        let temp = crate::TestDirectory::new();
        let cue = temp.0.join("Game (USA).cue");
        std::fs::write(
            &cue,
            "FILE \"Game (USA) (Track 1).bin\" BINARY\n  TRACK 01 MODE2/2352\n\
             FILE \"Game (USA) (Track 2).bin\" BINARY\n  TRACK 02 AUDIO\nFILE track3.bin BINARY\n",
        )
        .unwrap();
        std::fs::write(temp.0.join("Game (USA) (Track 1).bin"), b"x").unwrap();
        assert_eq!(
            missing_tracks(&cue).unwrap(),
            ["Game (USA) (Track 2).bin", "track3.bin"]
        );
        let m3u = temp.0.join("Game.m3u");
        std::fs::write(&m3u, "#EXTM3U\nGame (USA).cue\nGame (Disc 2).cue\n").unwrap();
        assert_eq!(missing_tracks(&m3u).unwrap(), ["Game (Disc 2).cue"]);
        let gdi = temp.0.join("Game.gdi");
        std::fs::write(
            &gdi,
            "2\n1 0 4 2352 \"track 01.bin\" 0\n2 600 0 2352 track02.raw 0\n",
        )
        .unwrap();
        assert_eq!(
            missing_tracks(&gdi).unwrap(),
            ["track 01.bin", "track02.raw"]
        );
        assert!(
            missing_tracks(&temp.0.join("Game (USA) (Track 1).bin"))
                .unwrap()
                .is_empty()
        );
    }

    #[test]
    fn cartridge_headers_tell_a_game_from_a_damaged_or_packed_file() {
        let mut n64 = vec![0x80, 0x37, 0x12, 0x40];
        n64.resize(0x1000, 0);
        assert_eq!(dump_problem("openemu.system.n64", "a.z64", &n64), None);
        let swapped = [0x37, 0x80, 0x40, 0x12, 0, 0];
        assert_eq!(dump_problem("openemu.system.n64", "a.v64", &swapped), None);
        let packed = dump_problem("openemu.system.n64", "a.z64", b"PK\x03\x04rest").unwrap();
        assert!(packed.contains("still compressed"), "{packed}");
        // Headerless NES images can still play from Nestopia's database: the core decides.
        assert_eq!(
            dump_problem("openemu.system.nes", "a.nes", b"\0\0\0\0"),
            None
        );
        assert_eq!(
            dump_problem("openemu.system.fds", "a.fds", b"FDS\x1a\x01"),
            None
        );
        assert_eq!(
            dump_problem("openemu.system.fds", "a.fds", b"\x01*NINTENDO-HVC*"),
            None
        );
        let mut gba = vec![0u8; 0xC0];
        gba[0xB2] = 0x96;
        assert_eq!(dump_problem("openemu.system.gba", "a.gba", &gba), None);
        assert!(dump_problem("openemu.system.gba", "a.gba", &[0u8; 0xC0]).is_some());
        // Systems without a fixed header are left to the core.
        assert_eq!(dump_problem("openemu.system.snes", "a.sfc", b""), None);
    }

    #[test]
    fn archives_with_no_game_several_or_a_console_cartridge_are_named() {
        let supported: BTreeSet<String> = ["sfc".to_string(), "smc".into()].into();
        let none = |_: &str| None;
        let entries = |names: &[&str]| names.iter().map(|n| (n.to_string(), 1)).collect::<Vec<_>>();
        assert_eq!(
            archive_problem(
                "openemu.system.snes",
                &entries(&["readme.txt"]),
                &supported,
                none
            ),
            Some(ArchiveProblem::Empty)
        );
        assert_eq!(
            archive_problem(
                "openemu.system.snes",
                &entries(&["a.sfc", "b.smc"]),
                &supported,
                none
            ),
            Some(ArchiveProblem::Several(2))
        );
        assert_eq!(
            archive_problem(
                "openemu.system.snes",
                &entries(&["a.sfc", "a.txt"]),
                &supported,
                none
            ),
            None
        );
        // An arcade entry holding one Super Nintendo cartridge (LoROM header).
        let mut snes = vec![0u8; 0x8000];
        snes[0x7FDC..0x7FE0].copy_from_slice(&[0x34, 0x12, 0xCB, 0xED]);
        let read = |_: &str| Some(snes.clone());
        assert_eq!(
            archive_problem(ARCADE, &entries(&["aladdin"]), &supported, read),
            Some(ArchiveProblem::OtherSystem("openemu.system.snes"))
        );
        // A real arcade set (several chip dumps) is left alone.
        assert_eq!(
            archive_problem(ARCADE, &entries(&["a.1", "a.2", "a.3"]), &supported, read),
            None
        );
    }

    #[test]
    fn system_file_problems_count_a_bundled_stand_in_and_report_wrong_files() {
        let bios = BiosRequirement::bundled().unwrap();
        let missing = |_: &BiosRequirement| BiosStatus::Missing;
        let fds = |shipped: bool| {
            system_file_problem(
                &bios,
                "openemu.system.fds",
                SystemFileRule::All,
                "Super Mario Brothers 2 (Japan).fds",
                missing,
                move |_| shipped,
            )
        };
        assert_eq!(fds(true), None);
        let Some(Problem::SystemFiles { files, any }) = fds(false) else {
            panic!("expected a system-file problem");
        };
        assert!(!any);
        assert_eq!(files[0].0.file_name, "disksys.rom");
        let wrong = |_: &BiosRequirement| BiosStatus::Invalid("0000".into());
        let Some(Problem::SystemFiles { files, any }) = system_file_problem(
            &bios,
            "openemu.system.scd",
            SystemFileRule::Any,
            "Sonic CD (USA).cue",
            wrong,
            |_| false,
        ) else {
            panic!("expected a system-file problem");
        };
        assert!(any);
        assert_eq!(files.len(), 1);
        assert_eq!(files[0].0.file_name, "BIOS_CD_U.bin");
        assert_eq!(files[0].1, BiosStatus::Invalid("0000".into()));
    }

    #[test]
    fn a_missing_core_says_why_from_the_catalog() {
        let n64 = "openemu.system.n64";
        let x86_only = serde_json::json!({"cores": [
            {"name": "mupen64plus_next", "systems": [n64], "arches": ["x86_64"]},
            {"name": "opera", "systems": ["openemu.system.3do"], "bundle": false},
        ]});
        assert_eq!(
            unavailable_in(&x86_only, n64, "aarch64"),
            Unavailable::ThisDevice
        );
        assert_eq!(
            unavailable_in(&x86_only, n64, "x86_64"),
            Unavailable::Missing
        );
        assert_eq!(
            unavailable_in(&x86_only, "openemu.system.3do", "x86_64"),
            Unavailable::Licence
        );
        assert_eq!(
            unavailable_in(&x86_only, "openemu.system.unknown", "x86_64"),
            Unavailable::ThisDevice
        );
        let catalog =
            serde_json::from_str(include_str!("../Packaging/libretro-cores.json")).unwrap();
        for arch in ["x86_64", "aarch64"] {
            assert_eq!(unavailable_in(&catalog, n64, arch), Unavailable::Missing);
        }
        let n64_subject = Subject {
            system_name: "Nintendo 64",
            ..subject()
        };
        let name = |id: &str| id.to_string();
        for why in [
            Unavailable::Licence,
            Unavailable::ThisDevice,
            Unavailable::Missing,
        ] {
            let p = prompt(&Problem::NoCore(why), &n64_subject, name);
            let text = format!("{} {}", p.title, p.message).to_lowercase();
            assert!(!text.contains("install"), "{p:?}");
        }
        let device = prompt(
            &Problem::NoCore(Unavailable::ThisDevice),
            &n64_subject,
            name,
        );
        assert_eq!(
            device.title,
            "Nintendo 64 isn't available on this device yet"
        );
    }

    #[test]
    fn bios_only_cores_ask_for_exactly_the_files_they_read() {
        let bios = BiosRequirement::bundled().unwrap();
        let catalog: serde_json::Value =
            serde_json::from_str(include_str!("../Packaging/libretro-cores.json")).unwrap();
        let mut checked = 0;
        for core in catalog["cores"].as_array().unwrap() {
            let Some(rules) = core["systemFiles"].as_object() else {
                continue;
            };
            for (system, rule) in rules {
                let rule: SystemFileRule = serde_json::from_value(rule.clone()).unwrap();
                let names = core["systemFileNames"][system].as_array();
                let used: Vec<BiosRequirement> = bios
                    .iter()
                    .filter(|r| {
                        names.is_none_or(|n| {
                            n.iter().any(|x| x.as_str() == Some(r.file_name.as_str()))
                        })
                    })
                    .cloned()
                    .collect();
                let Some(Problem::SystemFiles { files, .. }) = system_file_problem(
                    &used,
                    system,
                    rule,
                    "Game (USA).bin",
                    |_| BiosStatus::Missing,
                    |_| false,
                ) else {
                    panic!("{} on {system} starts without its BIOS", core["name"]);
                };
                if let Some(names) = names {
                    assert_eq!(files.len(), names.len(), "{system}");
                }
                checked += 1;
            }
        }
        assert!(checked >= 7);
    }
}
