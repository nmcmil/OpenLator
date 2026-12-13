// SPDX-License-Identifier: BSD-3-Clause
//! Read-only OpenVGDB lookup, preserving recovered matching/region rules.
//! Artwork retrieval runs on a bounded background owner after import.
use crate::{Result, cancellation::Cancellation, domain::Rom, hashing, invalid};
use rusqlite::{Connection, OpenFlags, OptionalExtension, Row, limits::Limit, types::ValueRef};
use std::{
    path::Path,
    time::{Duration, Instant},
};
const MAX_CATALOG_BYTES: u64 = 256 * 1024 * 1024;
#[derive(Default, Debug, Clone)]
pub struct Metadata {
    pub title: Option<String>,
    pub description: Option<String>,
    pub cover_url: Option<String>,
    pub region: Option<String>,
    pub archive_identifier: Option<i64>,
}
pub struct Provider {
    connection: Connection,
}
impl Provider {
    pub fn open(path: &Path, cancel: &Cancellation) -> Result<Self> {
        cancel.check()?;
        let file = std::fs::metadata(path)?;
        if !file.is_file() || file.len() == 0 || file.len() > MAX_CATALOG_BYTES {
            return Err(invalid("Metadata catalog has an invalid size."));
        }
        let connection = Connection::open_with_flags(
            path,
            OpenFlags::SQLITE_OPEN_READ_ONLY | OpenFlags::SQLITE_OPEN_NO_MUTEX,
        )?;
        connection.set_limit(Limit::SQLITE_LIMIT_LENGTH, 1024 * 1024)?;
        connection.set_limit(Limit::SQLITE_LIMIT_SQL_LENGTH, 32 * 1024)?;
        connection.set_limit(Limit::SQLITE_LIMIT_ATTACHED, 0)?;
        connection.set_limit(Limit::SQLITE_LIMIT_WORKER_THREADS, 0)?;
        connection.execute_batch("PRAGMA query_only=ON; PRAGMA trusted_schema=OFF; PRAGMA mmap_size=0; PRAGMA cache_size=-2048;")?;
        let provider = Self { connection };
        provider.budget(cancel);
        provider.connection.prepare("SELECT systemID,systemoeid,systemhashless,systemheader,systemserial FROM systems LIMIT 0")?;
        provider.connection.prepare("SELECT rom.romID,rom.systemID,rom.romExtensionlessFileName,rom.romHeader,rom.romSerial,rom.romHashMD5,release.releaseTitleName,release.releaseCoverFront,release.releaseDescription,region.regionName FROM ROMs rom LEFT JOIN RELEASES release USING(romID) LEFT JOIN REGIONS region ON release.regionLocalizedID=region.regionID LIMIT 0")?;
        Ok(provider)
    }
    fn budget(&self, cancel: &Cancellation) {
        let cancel = cancel.clone();
        let deadline = Instant::now() + Duration::from_secs(5);
        self.connection.progress_handler(
            1000,
            Some(move || cancel.is_cancelled() || Instant::now() >= deadline),
        );
    }
    pub fn lookup(
        &self,
        system: &str,
        rom: &Rom,
        cancel: &Cancellation,
    ) -> Result<Option<Metadata>> {
        cancel.check()?;
        self.budget(cancel);
        let capabilities=self.connection.query_row("SELECT systemhashless,systemheader,systemserial FROM systems WHERE systemoeid=? LIMIT 1",[system],|row|Ok((truth(row,0)?,truth(row,1)?,truth(row,2)?))).optional()?;
        let (hashless, header, serial) = capabilities.unwrap_or_default();
        let (column, value) = if hashless {
            (
                "romExtensionlessFileName",
                rom.file_path
                    .file_stem()
                    .and_then(|name| name.to_str())
                    .ok_or_else(|| invalid("Game filename is not valid UTF-8."))?
                    .to_lowercase(),
            )
        } else if header && rom.header.as_ref().is_some_and(|value| !value.is_empty()) {
            ("romHeader", rom.header.as_ref().unwrap().to_uppercase())
        } else if serial && rom.serial.as_ref().is_some_and(|value| !value.is_empty()) {
            ("romSerial", rom.serial.as_ref().unwrap().to_uppercase())
        } else {
            ("romHashMD5", rom.md5.to_uppercase())
        };
        let mut values = vec![value];
        if column == "romHashMD5" && system == "openemu.system.snes" {
            if let Ok(metadata) = std::fs::metadata(&rom.file_path) {
                if metadata.len() > 512 && metadata.len() % 1024 == 512 {
                    let normalized =
                        hashing::fingerprint_cancellable(&rom.file_path, 512, cancel)?.md5;
                    if !normalized.eq_ignore_ascii_case(&values[0]) {
                        values.push(normalized);
                    }
                }
            }
        }
        // Column is selected from the four constants above. Bind all values and
        // scope hashless names to their system rather than matching another console.
        let sql=format!("SELECT release.releaseTitleName,release.releaseCoverFront,release.releaseDescription,region.regionName,rom.romID
            FROM ROMs rom JOIN systems sys ON sys.systemID=rom.systemID
            LEFT JOIN RELEASES release USING(romID) LEFT JOIN REGIONS region ON release.regionLocalizedID=region.regionID
            WHERE rom.{column}=? AND sys.systemoeid=? LIMIT 4096");
        let mut statement = self.connection.prepare(&sql)?;
        for value in values {
            cancel.check()?;
            let mut rows = statement.query(rusqlite::params![value, system])?;
            let mut selected = None;
            while let Some(row) = rows.next()? {
                let candidate = read_metadata(row)?;
                if candidate.region.as_deref() == Some("USA") {
                    return Ok(Some(candidate));
                }
                selected = Some(candidate);
            }
            if selected.is_some() {
                return Ok(selected);
            }
        }
        cancel.check()?;
        Ok(None)
    }
}
fn truth(row: &Row<'_>, index: usize) -> rusqlite::Result<bool> {
    Ok(matches!(
        row.get_ref(index)?,
        ValueRef::Integer(1) | ValueRef::Text(b"1")
    ))
}
fn read_metadata(row: &Row<'_>) -> rusqlite::Result<Metadata> {
    Ok(Metadata {
        title: row.get(0)?,
        cover_url: row.get(1)?,
        description: row.get(2)?,
        region: row.get(3)?,
        archive_identifier: row.get(4)?,
    })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    fn game(system: &str, name: &str) -> crate::domain::Game {
        crate::domain::Game {
            id: "g".into(),
            system_id: system.into(),
            name: name.into(),
            title: None,
            game_description: None,
            rating: 0,
            status: 0,
            import_date: 0.0,
            artwork_path: None,
        }
    }
    #[test]
    fn published_box_art_names_match_multi_region_and_article_titles() {
        let page = r#"<a href="../">..</a><a href="?C=N;O=D">Name</a>
            <a href="Super%20Mario%20Advance%20(USA)%20(Demo)%20(Kiosk).png">x</a>
            <a href="Super%20Mario%20Advance%20(USA,%20Europe)%20(Virtual%20Console).png">x</a>
            <a href="Super%20Mario%20Advance%20(USA,%20Europe).png">x</a>
            <a href="Super%20Mario%20Advance%20-%20Super%20Mario%20USA%20+%20Mario%20Brothers%20(Japan).png">x</a>
            <a href="Super%20Mario%20Advance%202%20-%20Super%20Mario%20World%20(USA,%20Australia).png">x</a>
            <a href="Legend%20of%20Zelda,%20The%20-%20The%20Minish%20Cap%20(USA).png">x</a>
            <a href="Legend%20of%20Zelda,%20The%20-%20The%20Minish%20Cap%20(Europe)%20(En,Fr,De,Es,It).png">x</a>"#;
        let names = index_names(page);
        assert_eq!(names.len(), 7);
        let root =
            "https://thumbnails.libretro.com/Nintendo%20-%20Game%20Boy%20Advance/Named_Boxarts/";
        let metadata = Metadata {
            title: Some("Super Mario Advance".into()),
            region: Some("USA".into()),
            ..Default::default()
        };
        let mario = game("openemu.system.gba", "Super Mario Advance (U) [!]");
        let found = indexed_candidates(
            &names,
            Some(&metadata),
            &mario,
            Some("Super Mario Advance (U) [!]"),
        );
        assert_eq!(
            found[0],
            format!("{root}Super%20Mario%20Advance%20%28USA%2C%20Europe%29.png")
        );
        assert!(
            found
                .iter()
                .all(|url| !url.contains("Kiosk") && !url.contains("Japan"))
        );
        let zelda = game("openemu.system.gba", "The Legend of Zelda: The Minish Cap");
        let found = indexed_candidates(&names, None, &zelda, None);
        assert!(
            found[0].ends_with("The%20Minish%20Cap%20%28USA%29.png"),
            "{found:?}"
        );
        assert!(
            indexed_candidates(&names, None, &game("openemu.system.gba", "Unrelated"), None)
                .is_empty()
        );
        assert!(
            indexed_candidates(
                &names,
                None,
                &game("openemu.system.arcade", "Super Mario Advance"),
                None
            )
            .is_empty()
        );
        let snes = index_names(r#"<a href="Tetris%20_%20Dr.%20Mario%20(USA).png">x</a>"#);
        let tetris = game("openemu.system.snes", "Tetris & Dr. Mario");
        assert!(
            indexed_candidates(&snes, None, &tetris, None)[0].contains("Tetris%20_%20Dr.%20Mario")
        );
        let disk = index_names(r#"<a href="Super%20Mario%20Bros.%202%20(Japan).png">x</a>"#);
        let fds = game("openemu.system.fds", "Super Mario Brothers 2");
        assert!(
            indexed_candidates(&disk, None, &fds, None)[0]
                .contains("Family%20Computer%20Disk%20System")
        );
        let color = index_names(
            r#"<a href="Tony%20Hawk%27s%20Pro%20Skater%203%20(USA,%20Europe).png">x</a>"#,
        );
        let hawk = game("openemu.system.gb", "Tony Hawk's Pro Skater 3");
        assert!(
            indexed_candidates(&color, None, &hawk, None)[0].contains("Nintendo%20-%20Game%20Boy/")
        );
        assert!(
            indexed_candidates_in("Nintendo - Game Boy Color", &color, None, &hawk, None)[0]
                .contains("Game%20Boy%20Color")
        );
    }
    #[test]
    fn mirror_urls_and_listing_resolve_minish_cap_by_region() {
        let sources = ThumbnailSources::default();
        let server = "https://thumbnails.libretro.com/Nintendo%20-%20Game%20Boy%20Advance/Named_Boxarts/Legend%20of%20Zelda%2C%20The%20-%20The%20Minish%20Cap%20%28USA%29.png";
        assert_eq!(
            sources.urls(server),
            [
                server.to_owned(),
                "https://raw.githubusercontent.com/libretro-thumbnails/Nintendo_-_Game_Boy_Advance/master/Named_Boxarts/Legend%20of%20Zelda%2C%20The%20-%20The%20Minish%20Cap%20%28USA%29.png".to_owned()
            ]
        );
        assert_eq!(sources.urls("https://example.invalid/cover.png").len(), 1);
        let listing = r#"{"sha":"x","tree":[
            {"path":"Legend of Zelda, The - The Minish Cap (Europe) (En,Fr,De,Es,It).png","type":"blob"},
            {"path":"Legend of Zelda, The - The Minish Cap (USA).png","type":"blob"},
            {"path":"Legend of Zelda, The - The Minish Cap (Japan).png","type":"blob"},
            {"path":"nested","type":"tree"},
            {"path":"readme.txt","type":"blob"}],"truncated":false}"#;
        let names = tree_names(listing);
        assert_eq!(names.len(), 3);
        assert!(tree_names("not json").is_empty());
        let zelda = game("openemu.system.gba", "The Legend of Zelda: The Minish Cap");
        let usa = Metadata {
            region: Some("USA".into()),
            ..Default::default()
        };
        let found = indexed_candidates(&names, Some(&usa), &zelda, None);
        assert!(
            found[0].ends_with("The%20Minish%20Cap%20%28USA%29.png"),
            "{found:?}"
        );
        let europe = Metadata {
            region: Some("Europe".into()),
            ..Default::default()
        };
        let found = indexed_candidates(&names, Some(&europe), &zelda, None);
        assert!(found[0].contains("%28Europe%29"), "{found:?}");
    }
    pub(crate) fn catalog(path: &Path) -> Connection {
        let database = Connection::open(path).unwrap();
        database.execute_batch("CREATE TABLE systems(systemID INTEGER PRIMARY KEY,systemoeid TEXT,systemhashless,systemheader,systemserial);
            CREATE TABLE ROMs(romID INTEGER PRIMARY KEY,systemID INTEGER,romExtensionlessFileName TEXT,romHeader TEXT,romSerial TEXT,romHashMD5 TEXT);
            CREATE TABLE RELEASES(releaseID INTEGER PRIMARY KEY,romID INTEGER,releaseTitleName TEXT,releaseCoverFront TEXT,releaseDescription TEXT,regionLocalizedID INTEGER);
            CREATE TABLE REGIONS(regionID INTEGER PRIMARY KEY,regionName TEXT);
            INSERT INTO REGIONS VALUES(1,'Europe'),(2,'USA');").unwrap();
        database
    }
    #[test]
    fn hashless_names_are_scoped_to_system_and_prefer_usa() {
        let (directory, _library, _game, mut rom) = crate::repository::tests::fixture();
        rom.file_path = directory.0.join("example.gba");
        let path = directory.0.join("catalog.sqlite");
        let database = catalog(&path);
        database.execute_batch("INSERT INTO systems VALUES(1,'openemu.system.gba','1',0,0),(2,'other.system',1,0,0);
            INSERT INTO ROMs VALUES(1,2,'example',NULL,NULL,NULL),(2,1,'example',NULL,NULL,NULL);
            INSERT INTO RELEASES VALUES(1,1,'Wrong system',NULL,NULL,2),(2,2,'European title',NULL,NULL,1),(3,2,'American title',NULL,'Description',2);").unwrap();
        let cancel = Cancellation::default();
        let provider = Provider::open(&path, &cancel).unwrap();
        let result = provider
            .lookup("openemu.system.gba", &rom, &cancel)
            .unwrap()
            .unwrap();
        assert_eq!(result.title.as_deref(), Some("American title"));
        assert_eq!(result.archive_identifier, Some(2));
    }
    #[test]
    fn serial_and_header_matching_do_not_interpolate_user_values() {
        let (directory, _library, _game, mut rom) = crate::repository::tests::fixture();
        let path = directory.0.join("catalog.sqlite");
        let database = catalog(&path);
        database.execute_batch("INSERT INTO systems VALUES(1,'serial.system',0,0,'1'),(2,'header.system',0,1,0);
            INSERT INTO ROMs VALUES(1,1,'unused',NULL,'CODE',NULL),(2,2,'unused','HEADER',NULL,NULL);
            INSERT INTO RELEASES VALUES(1,1,'Serial result',NULL,NULL,1),(2,2,'Header result',NULL,NULL,1);").unwrap();
        let cancel = Cancellation::default();
        let provider = Provider::open(&path, &cancel).unwrap();
        rom.serial = Some("code".into());
        assert_eq!(
            provider
                .lookup("serial.system", &rom, &cancel)
                .unwrap()
                .unwrap()
                .title
                .as_deref(),
            Some("Serial result")
        );
        rom.header = Some("header".into());
        assert_eq!(
            provider
                .lookup("header.system", &rom, &cancel)
                .unwrap()
                .unwrap()
                .title
                .as_deref(),
            Some("Header result")
        );
        rom.serial = Some("' OR 1=1 --".into());
        assert!(
            provider
                .lookup("serial.system", &rom, &cancel)
                .unwrap()
                .is_none()
        );
    }
    #[test]
    fn legacy_snes_full_file_hash_retries_headerless_payload() {
        let (directory, _library, _game, mut rom) = crate::repository::tests::fixture();
        rom.file_path = directory.0.join("legacy.smc");
        let mut bytes = vec![0; 512];
        bytes.extend_from_slice(&vec![42; 1024]);
        std::fs::write(&rom.file_path, bytes).unwrap();
        rom.md5 = hashing::fingerprint(&rom.file_path, 0).unwrap().md5;
        let hash = hashing::fingerprint(&rom.file_path, 512).unwrap().md5;
        let path = directory.0.join("catalog.sqlite");
        let database = catalog(&path);
        database
            .execute_batch(
                "INSERT INTO systems VALUES(1,'openemu.system.snes',0,0,0);
            INSERT INTO RELEASES VALUES(1,1,'Headerless match',NULL,NULL,2);",
            )
            .unwrap();
        database
            .execute("INSERT INTO ROMs VALUES(1,1,'unused',NULL,NULL,?)", [hash])
            .unwrap();
        let cancel = Cancellation::default();
        let provider = Provider::open(&path, &cancel).unwrap();
        assert_eq!(
            provider
                .lookup("openemu.system.snes", &rom, &cancel)
                .unwrap()
                .unwrap()
                .title
                .as_deref(),
            Some("Headerless match")
        );
    }
    #[test]
    fn canceled_or_invalid_catalog_is_rejected_without_modification() {
        let (directory, _library, _game, rom) = crate::repository::tests::fixture();
        let path = directory.0.join("invalid.sqlite");
        std::fs::write(&path, b"original invalid catalog").unwrap();
        let cancel = Cancellation::default();
        assert!(Provider::open(&path, &cancel).is_err());
        assert_eq!(std::fs::read(&path).unwrap(), b"original invalid catalog");
        let valid = directory.0.join("valid.sqlite");
        let _database = catalog(&valid);
        let provider = Provider::open(&valid, &cancel).unwrap();
        cancel.cancel();
        assert!(
            provider
                .lookup("openemu.system.gba", &rom, &cancel)
                .is_err()
        );
    }
}

/// Escape one UTF-8 URL path component, preserving no path/query separators.
fn component(value: &str) -> String {
    use std::fmt::Write;
    let mut output = String::new();
    for byte in value.as_bytes() {
        if byte.is_ascii_alphanumeric() || b"-._~".contains(byte) {
            output.push(char::from(*byte));
        } else {
            write!(&mut output, "%{byte:02X}").expect("writing to String cannot fail");
        }
    }
    output
}
/// libretro-thumbnails repository for an OpenEmu system, when one exists.
/// libretro-thumbnails libraries that hold a system's box art, primary first. Some
/// systems span two (Game Boy and Game Boy Color carts share one OpenEmu system).
pub fn thumbnail_repositories(system_id: &str) -> &'static [&'static str] {
    match system_id {
        "openemu.system.gb" => &["Nintendo - Game Boy", "Nintendo - Game Boy Color"],
        "openemu.system.gba" => &["Nintendo - Game Boy Advance"],
        "openemu.system.nes" => &["Nintendo - Nintendo Entertainment System"],
        "openemu.system.fds" => &["Nintendo - Family Computer Disk System"],
        "openemu.system.snes" => &["Nintendo - Super Nintendo Entertainment System"],
        "openemu.system.n64" => &["Nintendo - Nintendo 64"],
        "openemu.system.nds" => &["Nintendo - Nintendo DS"],
        "openemu.system.gc" => &["Nintendo - GameCube"],
        "openemu.system.vb" => &["Nintendo - Virtual Boy"],
        "openemu.system.pokemonmini" => &["Nintendo - Pokemon Mini"],
        "openemu.system.sg" => &["Sega - Mega Drive - Genesis"],
        "openemu.system.32x" => &["Sega - 32X"],
        "openemu.system.scd" => &["Sega - Mega-CD - Sega CD"],
        "openemu.system.sms" => &["Sega - Master System - Mark III"],
        "openemu.system.gg" => &["Sega - Game Gear"],
        "openemu.system.sg1000" => &["Sega - SG-1000"],
        "openemu.system.saturn" => &["Sega - Saturn"],
        "openemu.system.dc" => &["Sega - Dreamcast"],
        "openemu.system.psx" => &["Sony - PlayStation"],
        "openemu.system.ps2" => &["Sony - PlayStation 2"],
        "openemu.system.psp" => &["Sony - PlayStation Portable"],
        "openemu.system.pce" => &[
            "NEC - PC Engine - TurboGrafx 16",
            "NEC - PC Engine SuperGrafx",
        ],
        "openemu.system.pcecd" => &["NEC - PC Engine CD - TurboGrafx-CD"],
        "openemu.system.pcfx" => &["NEC - PC-FX"],
        "openemu.system.2600" => &["Atari - 2600"],
        "openemu.system.5200" => &["Atari - 5200"],
        "openemu.system.7800" => &["Atari - 7800"],
        "openemu.system.atari8bit" => &["Atari - 8-bit Family", "Atari - 8-bit"],
        "openemu.system.jaguar" => &["Atari - Jaguar"],
        "openemu.system.lynx" => &["Atari - Lynx"],
        "openemu.system.colecovision" => &["Coleco - ColecoVision"],
        "openemu.system.intellivision" => &["Mattel - Intellivision"],
        "openemu.system.odyssey2" => &["Magnavox - Odyssey2", "Philips - Videopac+"],
        "openemu.system.vectrex" => &["GCE - Vectrex"],
        "openemu.system.msx" => &["Microsoft - MSX", "Microsoft - MSX2"],
        "openemu.system.c64" => &["Commodore - 64"],
        "openemu.system.ngp" => &["SNK - Neo Geo Pocket", "SNK - Neo Geo Pocket Color"],
        "openemu.system.ws" => &["Bandai - WonderSwan", "Bandai - WonderSwan Color"],
        "openemu.system.sv" => &["Watara - Supervision"],
        "openemu.system.3do" => &["The 3DO Company - 3DO"],
        _ => &[],
    }
}
/// The primary box-art library for a system.
pub fn thumbnail_repository(system_id: &str) -> Option<&'static str> {
    thumbnail_repositories(system_id).first().copied()
}
/// libretro's thumbnail server, where box-art URLs are made first.
const THUMBNAIL_SERVER: &str = "https://thumbnails.libretro.com";
fn thumbnail_root(repository: &str) -> String {
    format!("{THUMBNAIL_SERVER}/{}/Named_Boxarts", component(repository))
}
/// Where box art comes from, in order: libretro's thumbnail server, then the
/// libretro-thumbnails mirror on GitHub (one repository per system: the system's
/// folder name with its spaces as underscores). Either may be down or empty.
#[derive(Clone, Debug)]
pub struct ThumbnailSources {
    /// The thumbnail server ("https://thumbnails.libretro.com").
    pub server: String,
    /// The mirror's raw files ("https://raw.githubusercontent.com/libretro-thumbnails").
    pub raw: String,
    /// The mirror's repository API, for the name listing.
    pub api: String,
    /// A private certificate authority (the loopback test fixture only).
    pub authority: Option<std::path::PathBuf>,
}
impl Default for ThumbnailSources {
    fn default() -> Self {
        Self {
            server: THUMBNAIL_SERVER.into(),
            raw: "https://raw.githubusercontent.com/libretro-thumbnails".into(),
            api: "https://api.github.com/repos/libretro-thumbnails".into(),
            authority: None,
        }
    }
}
/// The mirror's repository for a system folder ("Nintendo - Game Boy Advance" ->
/// "Nintendo_-_Game_Boy_Advance").
pub fn mirror_repository(repository: &str) -> String {
    repository.replace(' ', "_")
}
impl ThumbnailSources {
    /// A box-art URL made against the thumbnail server, from each source in order.
    pub fn urls(&self, url: &str) -> Vec<String> {
        let mut urls = Vec::new();
        let Some(rest) = url.strip_prefix(THUMBNAIL_SERVER) else {
            urls.push(url.to_owned());
            return urls;
        };
        urls.push(format!("{}{rest}", self.server));
        // "/<System>/Named_Boxarts/<name>.png" on the mirror.
        let mut parts = rest.trim_start_matches('/').splitn(2, '/');
        if let (Some(system), Some(tail)) = (parts.next(), parts.next()) {
            let system = percent_decode(system).unwrap_or_else(|| system.to_owned());
            urls.push(format!(
                "{}/{}/master/{tail}",
                self.raw,
                component(&mirror_repository(&system))
            ));
        }
        urls
    }
}
/// Box-art names (without ".png") in a GitHub git-trees listing.
pub fn tree_names(listing: &str) -> Vec<String> {
    let Ok(value) = serde_json::from_str::<serde_json::Value>(listing) else {
        return Vec::new();
    };
    value["tree"]
        .as_array()
        .into_iter()
        .flatten()
        .filter(|entry| entry["type"] == "blob")
        .filter_map(|entry| entry["path"].as_str()?.strip_suffix(".png"))
        .filter(|name| !name.is_empty() && name.len() <= 512 && !name.contains('/'))
        .map(str::to_owned)
        .collect()
}
pub fn artwork_candidates(metadata: Option<&Metadata>, game: &crate::domain::Game) -> Vec<String> {
    let mut candidates = Vec::new();
    if let Some(url) = metadata.and_then(|value| value.cover_url.as_ref()) {
        candidates.push(url.clone());
    }
    let Some(repository) = thumbnail_repository(&game.system_id) else {
        return candidates;
    };
    let root = thumbnail_root(repository);
    let mut titles = Vec::new();
    for title in [
        metadata.and_then(|value| value.title.as_deref()),
        Some(game.display_title()),
    ]
    .into_iter()
    .flatten()
    {
        let title = title.trim();
        if title.is_empty() || title.len() > 4096 {
            continue;
        }
        for variant in [title.to_owned(), base_title(title)] {
            if !variant.is_empty() && !titles.contains(&variant) {
                titles.push(variant);
            }
        }
    }
    let region = thumbnail_region(
        metadata.and_then(|value| value.region.as_deref()),
        game.display_title(),
    );
    for title in titles {
        for variant in [
            Some(title.clone()),
            title
                .strip_prefix("The ")
                .map(|rest| format!("{rest}, The")),
        ]
        .into_iter()
        .flatten()
        {
            if let Some(region) = &region {
                candidates.push(format!(
                    "{root}/{}.png",
                    component(&format!("{variant} ({region})"))
                ));
            }
            candidates.push(format!("{root}/{}.png", component(&variant)));
        }
    }
    let mut seen = std::collections::BTreeSet::new();
    candidates.retain(|value| seen.insert(value.clone()));
    candidates
}
/// Box-art file names libretro actually publishes (`names`, decoded, without ".png")
/// whose title matches the game, best first. Guessed names miss multi-region carts
/// such as "Super Mario Advance (USA, Europe)"; the published list does not.
pub fn indexed_candidates(
    names: &[String],
    metadata: Option<&Metadata>,
    game: &crate::domain::Game,
    rom_stem: Option<&str>,
) -> Vec<String> {
    match thumbnail_repository(&game.system_id) {
        Some(repository) => indexed_candidates_in(repository, names, metadata, game, rom_stem),
        None => Vec::new(),
    }
}
/// As indexed_candidates, for one named library of a system.
pub fn indexed_candidates_in(
    repository: &str,
    names: &[String],
    metadata: Option<&Metadata>,
    game: &crate::domain::Game,
    rom_stem: Option<&str>,
) -> Vec<String> {
    let wanted: Vec<String> = [
        metadata.and_then(|value| value.title.as_deref()),
        Some(game.display_title()),
        rom_stem,
    ]
    .into_iter()
    .flatten()
    .map(match_key)
    .filter(|key| !key.is_empty())
    .collect();
    if wanted.is_empty() {
        return Vec::new();
    }
    let preferred = thumbnail_region(
        metadata.and_then(|value| value.region.as_deref()),
        game.display_title(),
    );
    let mut ranked: Vec<(usize, u32, &String)> = names
        .iter()
        .filter_map(|name| {
            let key = match_key(name);
            let source = wanted.iter().position(|wanted| *wanted == key)?;
            Some((source, rank_tags(name, preferred.as_deref()), name))
        })
        .collect();
    ranked.sort();
    // A demo or kiosk cover only when nothing better was published.
    if ranked.first().is_some_and(|(_, rank, _)| *rank < 300) {
        ranked.retain(|(_, rank, _)| *rank < 300);
    }
    let root = thumbnail_root(repository);
    ranked
        .into_iter()
        .take(3)
        .map(|(_, _, name)| format!("{root}/{}.png", component(name)))
        .collect()
}
/// A title reduced for comparison: no tags, "The" placement, case or punctuation.
/// libretro writes "&" (and other characters files cannot hold) as "_", so "&" and
/// "and" are dropped rather than matched.
fn match_key(title: &str) -> String {
    let mut base = String::new();
    let mut depth = 0u32;
    for character in title.chars() {
        match character {
            '(' | '[' => depth += 1,
            ')' | ']' => depth = depth.saturating_sub(1),
            _ if depth == 0 => base.push(character),
            _ => {}
        }
    }
    let lowered = base.to_lowercase();
    let words: Vec<String> = lowered
        .split(|c: char| !c.is_alphanumeric())
        .filter(|word| !word.is_empty())
        .map(str::to_owned)
        .collect();
    words
        .into_iter()
        .filter(|word| word != "the" && word != "and")
        // Common spellings of one name: "Brothers"/"Bros.", "Versus"/"vs.".
        .map(|word| match word.as_str() {
            "brothers" => "bros".to_owned(),
            "versus" => "vs".to_owned(),
            _ => word,
        })
        .collect::<Vec<_>>()
        .join(" ")
}
/// Lower is better: the preferred region, then USA, World, Europe, Japan; plain
/// retail releases before demos, kiosks, betas, promos and re-releases.
fn rank_tags(name: &str, preferred: Option<&str>) -> u32 {
    let tags = name.to_lowercase();
    let tagged = |word: &str| {
        tags.split(['(', ')'])
            .skip(1)
            .step_by(2)
            .any(|tag| tag.split([',', ' ']).any(|part| part.trim() == word))
    };
    let mut rank = 50;
    if let Some(region) = preferred.map(str::to_lowercase) {
        if tagged(&region) {
            rank = 0;
        }
    }
    if rank != 0 {
        for (index, region) in ["usa", "world", "europe", "japan"].iter().enumerate() {
            if tagged(region) {
                rank = 10 + index as u32;
                break;
            }
        }
    }
    for (word, penalty) in [
        ("demo", 400),
        ("kiosk", 400),
        ("beta", 400),
        ("proto", 400),
        ("sample", 400),
        ("promo", 300),
        ("pirate", 300),
        ("unl", 200),
        ("virtual console", 100),
        ("switch online", 100),
        ("rev", 5),
    ] {
        if tags.contains(&format!("({word}")) || tags.contains(&format!(" {word})")) {
            rank += penalty;
        }
    }
    rank
}
/// Decoded `.png` targets of a directory index page, without the extension.
pub fn index_names(page: &str) -> Vec<String> {
    let mut names = Vec::new();
    for part in page.split("href=\"").skip(1) {
        let Some(target) = part.split('"').next() else {
            continue;
        };
        if target.starts_with(['?', '/']) || target.contains("://") {
            continue;
        }
        let Some(stem) = target.strip_suffix(".png") else {
            continue;
        };
        if let Some(name) = percent_decode(stem) {
            if !name.is_empty() && name.len() <= 512 && !name.contains('/') {
                names.push(name);
            }
        }
    }
    names
}
fn percent_decode(value: &str) -> Option<String> {
    let bytes = value.as_bytes();
    let mut output = Vec::with_capacity(bytes.len());
    let mut index = 0;
    while index < bytes.len() {
        if bytes[index] == b'%' {
            let hex = value.get(index + 1..index + 3)?;
            output.push(u8::from_str_radix(hex, 16).ok()?);
            index += 3;
        } else {
            output.push(bytes[index]);
            index += 1;
        }
    }
    String::from_utf8(output)
        .ok()
        .map(|text| text.replace("&amp;", "&").replace("&#39;", "'"))
}
fn base_title(title: &str) -> String {
    let mut output = String::new();
    let mut remaining = title;
    while let Some(open) = remaining.find('[') {
        let Some(close) = remaining[open + 1..].find(']') else {
            break;
        };
        if close == 0 {
            output.push_str(&remaining[..open + 2]);
            remaining = &remaining[open + 2..];
            continue;
        }
        output.push_str(remaining[..open].trim_end());
        remaining = &remaining[open + close + 2..];
    }
    output.push_str(remaining);
    let mut output = output.trim().to_owned();
    if output.ends_with(')') {
        if let Some(open) = output.rfind('(') {
            if ["U", "USA", "US", "E", "EUROPE", "J", "JAPAN", "WORLD"]
                .contains(&output[open + 1..output.len() - 1].to_uppercase().as_str())
            {
                output.truncate(open);
            }
        }
    }
    output.trim().to_owned()
}
fn thumbnail_region(region: Option<&str>, title: &str) -> Option<String> {
    let explicit = region.map(str::trim).filter(|value| !value.is_empty());
    let source = explicit.unwrap_or(title).to_uppercase();
    for (name, aliases) in [
        ("USA", &["USA", "US", "(U)", "(USA)"][..]),
        ("Europe", &["EUROPE", "EUR", "(E)", "(EUROPE)"][..]),
        ("Japan", &["JAPAN", "JP", "(J)", "(JAPAN)"][..]),
        ("World", &["WORLD", "(WORLD)"][..]),
    ] {
        if aliases.iter().any(|alias| {
            if alias.starts_with('(') {
                source.contains(alias)
            } else {
                source == *alias
            }
        }) {
            return Some(name.into());
        }
    }
    explicit.map(str::to_owned)
}

#[cfg(feature = "native-ui")]
pub mod artwork {
    use super::*;
    use crate::{paths::Paths, repository::Library};
    use std::{ffi::CString, fs::File, os::unix::ffi::OsStrExt, path::PathBuf};
    pub const CATALOG_URL: &str =
        "https://github.com/OpenVGDB/OpenVGDB/releases/download/v29.0/openvgdb.zip";
    struct Directory(PathBuf);
    impl Drop for Directory {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }
    struct FileCleanup(PathBuf);
    impl Drop for FileCleanup {
        fn drop(&mut self) {
            let _ = std::fs::remove_file(&self.0);
        }
    }
    pub fn catalog(paths: &Paths, cancel: &Cancellation) -> Result<PathBuf> {
        let parent = paths.data.join("Metadata");
        let destination = parent.join("openvgdb.sqlite");
        if Provider::open(&destination, cancel).is_ok() {
            return Ok(destination);
        }
        cancel.check()?;
        std::fs::create_dir_all(&parent)?;
        let directory = Directory(parent.join(format!(".openvgdb-{}", crate::new_id())));
        std::fs::create_dir(&directory.0)?;
        let archive = directory.0.join("openvgdb.zip");
        crate::http::download_with_timeout(
            CATALOG_URL,
            &archive,
            16 * 1024 * 1024,
            Duration::from_secs(8),
            cancel,
        )?;
        let entries = crate::archive::entries_cancellable(
            &archive,
            &std::collections::BTreeSet::from(["sqlite".into()]),
            cancel,
        )?;
        let selected = entries
            .iter()
            .find(|entry| {
                Path::new(&entry.path)
                    .file_name()
                    .and_then(|name| name.to_str())
                    == Some("openvgdb.sqlite")
            })
            .ok_or_else(|| invalid("Metadata archive did not contain its database."))?;
        let extracted = crate::archive::extract_bounded(
            &archive,
            selected,
            &directory.0,
            cancel,
            MAX_CATALOG_BYTES,
        )?;
        Provider::open(&extracted, cancel)?;
        cancel.check()?;
        File::open(&extracted)?.sync_all()?;
        std::fs::rename(extracted, &destination)?;
        File::open(&parent)?.sync_all()?;
        Ok(destination)
    }
    fn relative_path(url: &str) -> String {
        use md5::{Digest, Md5};
        let clean = url.split(['?', '#']).next().unwrap_or(url);
        let extension = Path::new(clean)
            .extension()
            .and_then(|value| value.to_str())
            .unwrap_or("")
            .to_lowercase();
        let extension = if ["png", "jpg", "jpeg", "webp"].contains(&extension.as_str()) {
            extension.as_str()
        } else {
            "image"
        };
        format!("original/{:X}.{extension}", Md5::digest(url.as_bytes()))
    }
    fn valid(path: &Path) -> Result<bool> {
        let metadata = match std::fs::metadata(path) {
            Ok(metadata) => metadata,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(false),
            Err(error) => return Err(error.into()),
        };
        if !metadata.is_file() || metadata.len() == 0 || metadata.len() > 25 * 1024 * 1024 {
            return Ok(false);
        }
        let path = CString::new(path.as_os_str().as_bytes())?;
        // SAFETY: terminated path lives through worker-only header/scaled decode;
        // C checks dimensions before allocating and never accesses GTK widgets.
        Ok(unsafe { crate::native_raw::oe_linux_platform_validate_artwork(path.as_ptr()) } != 0)
    }
    fn cache(
        paths: &Paths,
        url: &str,
        timeout: Duration,
        sources: &ThumbnailSources,
        cancel: &Cancellation,
    ) -> Result<String> {
        cancel.check()?;
        let relative = relative_path(url);
        let destination = paths.artwork().join(&relative);
        if valid(&destination)? {
            return Ok(relative);
        }
        let parent = destination.parent().unwrap();
        std::fs::create_dir_all(parent)?;
        let staged = FileCleanup(parent.join(format!(".artwork-{}.download", crate::new_id())));
        crate::http::download_trusting(
            url,
            &staged.0,
            25 * 1024 * 1024,
            timeout,
            cancel,
            sources.authority.as_deref(),
        )?;
        if !valid(&staged.0)? {
            return Err(invalid("Artwork server did not return a supported image."));
        }
        cancel.check()?;
        File::open(&staged.0)?.sync_all()?;
        std::fs::rename(&staged.0, &destination)?;
        File::open(parent)?.sync_all()?;
        Ok(relative)
    }
    /// Downloads a small text resource (an index or a listing) from a source.
    fn fetch_text(
        url: &str,
        directory: &Path,
        sources: &ThumbnailSources,
        cancel: &Cancellation,
    ) -> Result<String> {
        let staged = FileCleanup(directory.join(format!(".index-{}.download", crate::new_id())));
        crate::http::download_trusting(
            url,
            &staged.0,
            16 * 1024 * 1024,
            Duration::from_secs(20),
            cancel,
            sources.authority.as_deref(),
        )?;
        Ok(std::fs::read_to_string(&staged.0)?)
    }
    /// The mirror's box-art names for a system: the git-trees listing of its
    /// Named_Boxarts folder (by path; else the branch's tree, then the folder's).
    /// Unauthenticated, the API allows 60 requests an hour: a refusal is just a miss.
    fn mirror_names(
        repository: &str,
        directory: &Path,
        sources: &ThumbnailSources,
        cancel: &Cancellation,
    ) -> Result<Vec<String>> {
        let base = format!(
            "{}/{}/git/trees",
            sources.api,
            super::component(&super::mirror_repository(repository))
        );
        if let Ok(listing) = fetch_text(
            &format!("{base}/master:Named_Boxarts"),
            directory,
            sources,
            cancel,
        ) {
            let names = super::tree_names(&listing);
            if !names.is_empty() {
                return Ok(names);
            }
        }
        cancel.check()?;
        let root: serde_json::Value = serde_json::from_str(&fetch_text(
            &format!("{base}/master"),
            directory,
            sources,
            cancel,
        )?)
        .map_err(|_| invalid("Box-art listing was not readable."))?;
        let folder = root["tree"]
            .as_array()
            .into_iter()
            .flatten()
            .find(|entry| entry["path"] == "Named_Boxarts" && entry["type"] == "tree")
            .and_then(|entry| entry["sha"].as_str())
            .filter(|sha| sha.len() == 40 && sha.bytes().all(|b| b.is_ascii_hexdigit()))
            .ok_or_else(|| invalid("Box-art listing has no Named_Boxarts."))?
            .to_owned();
        let names = super::tree_names(&fetch_text(
            &format!("{base}/{folder}"),
            directory,
            sources,
            cancel,
        )?);
        if names.is_empty() {
            return Err(invalid("Box-art listing was empty."));
        }
        Ok(names)
    }
    /// The system's published box-art names, cached for a week under Metadata:
    /// the thumbnail server's index, or the mirror's listing when the server's is
    /// empty or unreachable. A failed fetch is not retried for ten minutes, so one
    /// outage cannot spend every game's time budget.
    fn thumbnail_names(
        paths: &Paths,
        repository: &str,
        sources: &ThumbnailSources,
        cancel: &Cancellation,
    ) -> Result<Vec<String>> {
        use std::{collections::HashMap, sync::Mutex, sync::OnceLock};
        static FAILED: OnceLock<Mutex<HashMap<String, Instant>>> = OnceLock::new();
        let failed = FAILED.get_or_init(Default::default);
        let directory = paths.data.join("Metadata/thumbnail-index");
        let cached = directory.join(format!("{}.txt", repository.replace(['/', ' '], "_")));
        if let Ok(meta) = std::fs::metadata(&cached) {
            let fresh = meta
                .modified()
                .ok()
                .and_then(|time| time.elapsed().ok())
                .is_some_and(|age| age < Duration::from_secs(7 * 24 * 3600));
            if fresh {
                return Ok(std::fs::read_to_string(&cached)?
                    .lines()
                    .map(str::to_owned)
                    .collect());
            }
        }
        let key = format!("{}|{repository}", sources.server);
        if failed
            .lock()
            .map(|map| {
                map.get(&key)
                    .is_some_and(|at| at.elapsed() < Duration::from_secs(600))
            })
            .unwrap_or(false)
        {
            return Err(invalid("Box-art index recently unavailable."));
        }
        cancel.check()?;
        std::fs::create_dir_all(&directory)?;
        let url = format!(
            "{}/{}/Named_Boxarts/",
            sources.server,
            super::component(repository)
        );
        let mut names = fetch_text(&url, &directory, sources, cancel)
            .map(|page| super::index_names(&page))
            .unwrap_or_default();
        cancel.check()?;
        if names.is_empty() {
            names = mirror_names(repository, &directory, sources, cancel).unwrap_or_default();
        }
        cancel.check()?;
        if names.is_empty() {
            if let Ok(mut map) = failed.lock() {
                map.insert(key, Instant::now());
            }
            return Err(invalid("Box-art index unavailable."));
        }
        let written = FileCleanup(directory.join(format!(".index-{}.txt", crate::new_id())));
        std::fs::write(&written.0, names.join("\n"))?;
        File::open(&written.0)?.sync_all()?;
        std::fs::rename(&written.0, &cached)?;
        Ok(names)
    }
    /// Games whose art was not found wait before the automatic pass asks again:
    /// an hour after the first miss, doubling to a week. Finding art (or the person
    /// asking) clears it. Kept as "game<TAB>misses<TAB>seconds since the epoch".
    fn misses_path(paths: &Paths) -> PathBuf {
        paths.data.join("Metadata/artwork-misses.txt")
    }
    fn misses(paths: &Paths) -> std::collections::BTreeMap<String, (u32, u64)> {
        std::fs::read_to_string(misses_path(paths))
            .unwrap_or_default()
            .lines()
            .filter_map(|line| {
                let mut fields = line.split('\t');
                let id = fields.next()?.to_owned();
                let count = fields.next()?.parse().ok()?;
                let at = fields.next()?.parse().ok()?;
                Some((id, (count, at)))
            })
            .collect()
    }
    fn now() -> u64 {
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |time| time.as_secs())
    }
    fn write_misses(paths: &Paths, misses: &std::collections::BTreeMap<String, (u32, u64)>) {
        let text: String = misses
            .iter()
            .map(|(id, (count, at))| format!("{id}\t{count}\t{at}\n"))
            .collect();
        let _ = std::fs::create_dir_all(paths.data.join("Metadata"));
        let _ = std::fs::write(misses_path(paths), text);
    }
    /// Whether the automatic pass should look for this game's art now.
    pub fn due(paths: &Paths, game_id: &str) -> bool {
        match misses(paths).get(game_id) {
            None => true,
            Some((count, at)) => {
                let wait = (3600u64 << (*count).saturating_sub(1).min(8)).min(7 * 24 * 3600);
                now() >= at.saturating_add(wait)
            }
        }
    }
    fn record(paths: &Paths, game_id: &str, found: bool) {
        let mut all = misses(paths);
        if found {
            if all.remove(game_id).is_none() {
                return;
            }
        } else {
            let count = all.get(game_id).map_or(0, |(count, _)| *count);
            all.insert(game_id.to_owned(), (count.saturating_add(1), now()));
        }
        write_misses(paths, &all);
    }
    pub fn update(
        library: &mut Library,
        paths: &Paths,
        game_id: &str,
        cancel: &Cancellation,
    ) -> Result<()> {
        update_from(
            library,
            paths,
            game_id,
            &ThumbnailSources::default(),
            cancel,
        )
    }
    /// Looks for a game's cover art: each candidate name from every source in
    /// order. Found art is kept in Artwork/ and never fetched again; a miss waits
    /// (see `due`) and says only "not found" (the automatic pass shows nothing).
    pub fn update_from(
        library: &mut Library,
        paths: &Paths,
        game_id: &str,
        sources: &ThumbnailSources,
        cancel: &Cancellation,
    ) -> Result<()> {
        let result = find(library, paths, game_id, sources, cancel);
        if !(result.is_err() && cancel.is_cancelled()) {
            record(paths, game_id, result.is_ok());
        }
        result
    }
    fn find(
        library: &mut Library,
        paths: &Paths,
        game_id: &str,
        sources: &ThumbnailSources,
        cancel: &Cancellation,
    ) -> Result<()> {
        let game = library
            .game(game_id)?
            .ok_or_else(|| invalid("Game is missing from the library."))?;
        let rom = library
            .rom_for_game(game_id)?
            .ok_or_else(|| invalid("Game file is missing from the library."))?;
        // A missing or unreachable metadata catalog must not disable the
        // independent title/region thumbnail fallback.
        let mut metadata = catalog(paths, cancel)
            .and_then(|database| Provider::open(&database, cancel))
            .and_then(|provider| provider.lookup(&game.system_id, &rom, cancel))
            .ok()
            .flatten()
            .unwrap_or_default();
        cancel.check()?;
        // Published names first: they exist. Then the recovered guesses and catalog URL.
        let stem = rom.file_path.file_stem().and_then(|stem| stem.to_str());
        let mut candidates = Vec::new();
        for repository in super::thumbnail_repositories(&game.system_id) {
            if let Ok(names) = thumbnail_names(paths, repository, sources, cancel) {
                candidates.extend(indexed_candidates_in(
                    repository,
                    &names,
                    Some(&metadata),
                    &game,
                    stem,
                ));
            }
        }
        for url in artwork_candidates(Some(&metadata), &game) {
            if !candidates.contains(&url) {
                candidates.push(url);
            }
        }
        // Each name from the server, then from the mirror.
        let candidates: Vec<String> =
            candidates
                .iter()
                .flat_map(|url| sources.urls(url))
                .fold(Vec::new(), |mut all, url| {
                    if !all.contains(&url) {
                        all.push(url);
                    }
                    all
                });
        cancel.check()?;
        let deadline = Instant::now() + Duration::from_secs(45);
        // A source that hangs (a timeout, not a quick 404) is left for this game, so
        // the next one still gets its turn.
        let mut stalled: Vec<&str> = Vec::new();
        for url in candidates {
            cancel.check()?;
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining < Duration::from_millis(1) {
                break;
            }
            let source = [sources.server.as_str(), sources.raw.as_str()]
                .into_iter()
                .find(|root| url.starts_with(root));
            if source.is_some_and(|root| stalled.contains(&root)) {
                continue;
            }
            let started = Instant::now();
            let fetched = cache(
                paths,
                &url,
                remaining.min(Duration::from_secs(10)),
                sources,
                cancel,
            );
            if fetched.is_err() && started.elapsed() > Duration::from_secs(5) {
                stalled.extend(source);
            }
            if let Ok(relative) = fetched {
                metadata.cover_url = Some(url);
                cancel.check()?;
                library.update_metadata(game_id, &metadata, Some(&relative))?;
                return Ok(());
            }
        }
        cancel.check()?;
        Err(invalid(format!(
            "No cover art found for {}.",
            game.display_title()
        )))
    }
    #[cfg(test)]
    mod tests {
        use super::*;
        #[test]
        fn unavailable_or_unmatched_catalog_keeps_title_fallback() {
            for unavailable in [false, true] {
                let (directory, mut library, game, rom) = crate::repository::tests::fixture();
                library.insert_game(&game, &rom, None).unwrap();
                let paths = Paths::from_environment(&Default::default(), &directory.0);
                paths.create().unwrap();
                if unavailable {
                    std::fs::remove_dir(paths.data.join("Metadata")).unwrap();
                    std::fs::write(
                        paths.data.join("Metadata"),
                        b"synthetic unavailable catalog directory",
                    )
                    .unwrap();
                } else {
                    let _catalog =
                        super::super::tests::catalog(&paths.data.join("Metadata/openvgdb.sqlite"));
                }
                let url = artwork_candidates(None, &game).into_iter().next().unwrap();
                let image = paths.artwork().join(relative_path(&url));
                crate::native::Capture {
                    pixels: vec![0x55; 4 * 3 * 4],
                    width: 4,
                    height: 3,
                    aspect: 4.0 / 3.0,
                }
                .write_png(&image)
                .unwrap();
                update(&mut library, &paths, &game.id, &Cancellation::default()).unwrap();
                assert!(
                    library
                        .game(&game.id)
                        .unwrap()
                        .unwrap()
                        .artwork_path
                        .is_some()
                );
            }
        }
        #[test]
        fn a_miss_waits_and_found_art_clears_it() {
            let (directory, _library, _game, _rom) = crate::repository::tests::fixture();
            let paths = Paths::from_environment(&Default::default(), &directory.0);
            paths.create().unwrap();
            assert!(due(&paths, "a"));
            record(&paths, "a", false);
            assert!(!due(&paths, "a"), "a miss waits an hour");
            assert!(due(&paths, "b"));
            let mut all = misses(&paths);
            all.insert("a".into(), (1, now() - 3601));
            write_misses(&paths, &all);
            assert!(due(&paths, "a"), "after the hour it is looked for again");
            record(&paths, "a", false);
            assert_eq!(misses(&paths)["a"].0, 2);
            record(&paths, "a", true);
            assert!(due(&paths, "a") && misses(&paths).is_empty());
        }
        /// The thumbnail server and its mirror, faked over loopback TLS
        /// (Scripts/test-native-http.sh): the server's index is empty and its files
        /// 404, so the mirror's listing and files are used; with both down the game
        /// has no art yet, waits, and is found once a source is back.
        #[test]
        #[ignore = "requires the loopback TLS fixture; run Scripts/test-native-http.sh"]
        fn thumbnail_mirror_fixture() {
            let base =
                std::env::var("OE_HTTP_FIXTURE_URL").expect("Run Scripts/test-native-http.sh");
            let ca = std::path::PathBuf::from(std::env::var_os("OE_HTTP_FIXTURE_CA").unwrap());
            let source = |server: &str, mirror: &str| ThumbnailSources {
                server: format!("{base}/{server}"),
                raw: format!("{base}/{mirror}/raw"),
                api: format!("{base}/{mirror}/api"),
                authority: Some(ca.clone()),
            };
            let cancel = Cancellation::default();
            let setup = || {
                let (directory, mut library, mut game, mut rom) =
                    crate::repository::tests::fixture();
                game.name = "The Legend of Zelda: The Minish Cap".into();
                rom.file_name = "zelda.gba".into();
                library.insert_game(&game, &rom, None).unwrap();
                let paths = Paths::from_environment(&Default::default(), &directory.0);
                paths.create().unwrap();
                // An empty catalog: the title and the published names decide.
                let catalog =
                    super::super::tests::catalog(&paths.data.join("Metadata/openvgdb.sqlite"));
                drop(catalog);
                (directory, library, game, paths)
            };
            // Server empty: the mirror's listing finds Minish Cap (USA), from the mirror.
            let (_directory, mut library, game, paths) = setup();
            update_from(
                &mut library,
                &paths,
                &game.id,
                &source("empty", "mirror"),
                &cancel,
            )
            .unwrap();
            let found = library.game(&game.id).unwrap().unwrap();
            assert!(found.artwork_path.is_some());
            let cover: String = library
                .connection
                .query_row("SELECT source_url FROM artwork", [], |row| row.get(0))
                .unwrap_or_default();
            assert!(cover.contains("/mirror/raw/Nintendo_-_Game_Boy_Advance/master/Named_Boxarts/Legend%20of%20Zelda%2C%20The%20-%20The%20Minish%20Cap%20%28USA%29.png"), "{cover}");
            // Fetched art is kept: the automatic pass never asks again, and a later
            // explicit search that finds nothing leaves it as it is.
            assert!(
                update_from(
                    &mut library,
                    &paths,
                    &game.id,
                    &source("down", "down"),
                    &cancel
                )
                .is_err()
            );
            assert!(
                library
                    .game(&game.id)
                    .unwrap()
                    .unwrap()
                    .artwork_path
                    .is_some()
            );
            // Both down: no art now, a wait before the automatic pass asks again.
            let (_directory, mut library, game, paths) = setup();
            let miss = update_from(
                &mut library,
                &paths,
                &game.id,
                &source("down", "down"),
                &cancel,
            );
            assert!(
                miss.is_err()
                    && library
                        .game(&game.id)
                        .unwrap()
                        .unwrap()
                        .artwork_path
                        .is_none()
            );
            assert!(!due(&paths, &game.id));
            // Later (the server is back): found, and the wait is over.
            update_from(
                &mut library,
                &paths,
                &game.id,
                &source("server", "down"),
                &cancel,
            )
            .unwrap();
            assert!(
                library
                    .game(&game.id)
                    .unwrap()
                    .unwrap()
                    .artwork_path
                    .is_some()
            );
            assert!(due(&paths, &game.id));
        }
        #[test]
        fn cached_catalog_and_image_update_metadata_without_network_and_reuse_artwork_row() {
            let (directory, mut library, game, rom) = crate::repository::tests::fixture();
            library.insert_game(&game, &rom, None).unwrap();
            let paths = Paths::from_environment(&Default::default(), &directory.0);
            paths.create().unwrap();
            let database =
                super::super::tests::catalog(&paths.data.join("Metadata/openvgdb.sqlite"));
            database.execute_batch("INSERT INTO systems VALUES(1,'openemu.system.gba',0,0,0);
                INSERT INTO RELEASES VALUES(1,1,'Catalog title','https://example.invalid/cover.png','Description',2);").unwrap();
            database
                .execute(
                    "INSERT INTO ROMs VALUES(1,1,'unused',NULL,NULL,?)",
                    [&rom.md5],
                )
                .unwrap();
            let image = paths
                .artwork()
                .join(relative_path("https://example.invalid/cover.png"));
            crate::native::Capture {
                pixels: vec![0x55; 4 * 3 * 4],
                width: 4,
                height: 3,
                aspect: 4.0 / 3.0,
            }
            .write_png(&image)
            .unwrap();
            let cancel = Cancellation::default();
            update(&mut library, &paths, &game.id, &cancel).unwrap();
            update(&mut library, &paths, &game.id, &cancel).unwrap();
            let updated = library.game(&game.id).unwrap().unwrap();
            assert_eq!(updated.title.as_deref(), Some("Catalog title"));
            assert!(updated.artwork_path.is_some());
            assert_eq!(
                library
                    .connection
                    .query_row("SELECT COUNT(*) FROM artwork", [], |row| row
                        .get::<_, u64>(0))
                    .unwrap(),
                1
            );
        }
    }
}
