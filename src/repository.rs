// SPDX-License-Identifier: BSD-3-Clause
use crate::{Result, domain::*, invalid, new_id, now};
use rusqlite::{Connection, OptionalExtension, Row, TransactionBehavior, params, types::Value};
use std::{
    collections::BTreeMap,
    path::{Path, PathBuf},
    time::Duration,
};

#[derive(Default, Debug, Clone)]
pub struct Filter {
    pub system: Option<String>,
    pub collection: Option<String>,
    pub search: String,
    pub favorites: bool,
    pub recent: bool,
    pub sort: Sort,
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub enum Sort {
    #[default]
    Automatic,
    Title,
    Rating,
    Recent,
    System,
}
#[derive(Debug, Clone)]
pub struct GameSummary {
    pub game: Game,
    pub favorite: bool,
    pub last_played: Option<f64>,
}

#[derive(Debug, Clone)]
pub struct ScreenshotEntry {
    pub shot: Screenshot,
    pub title: Option<String>,
    pub system_id: Option<String>,
}

#[derive(Debug, Clone)]
pub struct SavedSession {
    pub state: SaveState,
    pub game_id: String,
    pub title: String,
    pub system_id: String,
    pub slot: Option<Slot>,
}

/// A game keeps one quick save and the quick save it last replaced. Saves made
/// before quick saves existed have no slot and are kept as they are.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Slot {
    Quick,
    Previous,
}
impl Slot {
    fn key(self) -> &'static str {
        match self {
            Self::Quick => "quick",
            Self::Previous => "previous",
        }
    }
    fn parse(value: &str) -> Option<Self> {
        match value {
            "quick" => Some(Self::Quick),
            "previous" => Some(Self::Previous),
            _ => None,
        }
    }
}

/// What a new quick save changed.
#[derive(Debug, Default)]
pub struct QuickChange {
    /// The quick save it replaced, now the previous one.
    pub replaced: Option<String>,
    /// The previous quick save it pushed out; its row is gone, its files are the caller's.
    pub dropped: Option<SaveState>,
}

/// Games the person removed. Their files stay, so without this a repair would
/// bring them back. Beside the numbered schema, like the slots.
const REMOVED_GAMES: &str = "
CREATE TABLE IF NOT EXISTS removed_games (
    md5 TEXT NOT NULL COLLATE NOCASE,
    file_size INTEGER NOT NULL,
    removed_at REAL NOT NULL,
    PRIMARY KEY (md5, file_size)
);";

/// Slots live beside the numbered schema, not in it, so earlier builds still open
/// the same library (they ignore the table). Created and filled once, idempotently.
const SAVE_SLOTS: &str = "
CREATE TABLE IF NOT EXISTS save_slots (
    rom_id TEXT NOT NULL REFERENCES roms(id) ON DELETE CASCADE,
    slot TEXT NOT NULL CHECK (slot IN ('quick', 'previous')),
    save_id TEXT NOT NULL UNIQUE REFERENCES save_states(id) ON DELETE CASCADE,
    PRIMARY KEY (rom_id, slot)
);
CREATE TABLE IF NOT EXISTS save_slots_migrated (done INTEGER PRIMARY KEY CHECK (done = 1));";

#[derive(Debug, Clone)]
pub struct ImportJob {
    pub id: String,
    pub source: PathBuf,
    pub collection: Option<String>,
    pub preferred_system: Option<String>,
    pub state: String,
    pub progress: f64,
    pub error: Option<String>,
    pub created: f64,
    pub updated: f64,
}

impl ImportJob {
    pub fn new(source: PathBuf, system: Option<String>, collection: Option<String>) -> Self {
        Self {
            id: new_id(),
            source,
            collection,
            preferred_system: system,
            state: "queued".into(),
            progress: 0.0,
            error: None,
            created: now(),
            updated: now(),
        }
    }
}

impl Filter {
    fn predicate(&self) -> (String, Vec<Value>) {
        let mut conditions = Vec::new();
        let mut bindings = Vec::<Value>::new();
        if let Some(system) = &self.system {
            conditions.push("g.system_id=?");
            bindings.push(system.clone().into());
        }
        if let Some(collection) = &self.collection {
            conditions.push("EXISTS(SELECT 1 FROM collection_games cg WHERE cg.game_id=g.id AND cg.collection_id=?)");
            bindings.push(collection.clone().into());
        }
        if self.favorites {
            conditions.push("EXISTS(SELECT 1 FROM roms r WHERE r.game_id=g.id AND r.favorite=1)");
        }
        if self.recent {
            conditions.push(
                "EXISTS(SELECT 1 FROM roms r WHERE r.game_id=g.id AND r.last_played IS NOT NULL)",
            );
        }
        if !self.search.trim().is_empty() {
            conditions.push("(g.name LIKE ? ESCAPE '\\' COLLATE NOCASE OR g.title LIKE ? ESCAPE '\\' COLLATE NOCASE)");
            let pattern = format!(
                "%{}%",
                self.search
                    .trim()
                    .replace('\\', "\\\\")
                    .replace('%', "\\%")
                    .replace('_', "\\_")
            );
            bindings.push(pattern.clone().into());
            bindings.push(pattern.into());
        }
        let predicate = if conditions.is_empty() {
            String::new()
        } else {
            format!("WHERE {}", conditions.join(" AND "))
        };
        (predicate, bindings)
    }
}

/// One connection per worker; no SQLite connection or statement crosses GTK's
/// thread boundary. WAL permits readers alongside a bounded import worker.
pub struct Library {
    pub(crate) connection: Connection,
    /// The folder of the library, which its files are below.
    root: PathBuf,
}

impl Library {
    pub fn open(path: &Path) -> Result<Self> {
        let mut connection = Connection::open(path)?;
        connection.busy_timeout(Duration::from_secs(5))?;
        connection.execute_batch(
            "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;",
        )?;
        connection.execute_batch("CREATE TABLE IF NOT EXISTS schema_migrations(version INTEGER PRIMARY KEY, applied_at REAL NOT NULL);")?;
        let current: u32 = connection.query_row(
            "SELECT COALESCE(MAX(version),0) FROM schema_migrations",
            [],
            |row| row.get(0),
        )?;
        if current > 3 {
            return Err(invalid(
                "This library was created by a newer OpenLator version.",
            ));
        }
        let migrations = [
            include_str!("migrations/001.sql"),
            include_str!("migrations/002.sql"),
            include_str!("migrations/003.sql"),
        ];
        for (index, sql) in migrations.iter().enumerate().skip(current as usize) {
            let transaction =
                connection.transaction_with_behavior(TransactionBehavior::Immediate)?;
            transaction.execute_batch(sql)?;
            transaction.execute(
                "INSERT INTO schema_migrations VALUES (?,?)",
                params![index + 1, now()],
            )?;
            transaction.commit()?;
        }
        connection.execute_batch(SAVE_SLOTS)?;
        connection.execute_batch(REMOVED_GAMES)?;
        // Existing save states: each game's newest becomes its quick save; the
        // rest stay reachable with no slot, so a new quick save never drops them.
        let transaction = connection.transaction_with_behavior(TransactionBehavior::Immediate)?;
        if transaction
            .query_row("SELECT done FROM save_slots_migrated", [], |_| Ok(()))
            .optional()?
            .is_none()
        {
            transaction.execute_batch(
                "INSERT OR IGNORE INTO save_slots(rom_id, slot, save_id)
                 SELECT rom_id, 'quick', id FROM (
                     SELECT rom_id, id, row_number() OVER (
                         PARTITION BY rom_id ORDER BY timestamp DESC, id DESC) AS n
                     FROM save_states)
                 WHERE n = 1;
                 INSERT INTO save_slots_migrated VALUES (1);",
            )?;
        }
        transaction.commit()?;
        let root = path.parent().unwrap_or(Path::new("")).to_owned();
        Ok(Self { connection, root })
    }
    /// Paths as they are on this device; see `paths::local`.
    fn here(&self, path: PathBuf) -> PathBuf {
        crate::paths::local(&self.root, path)
    }
    pub(crate) fn rom_here(&self, mut rom: Rom) -> Rom {
        rom.file_path = self.here(rom.file_path);
        rom
    }
    fn save_here(&self, mut save: SaveState) -> SaveState {
        save.file_path = self.here(save.file_path);
        save.preview_path = save.preview_path.map(|path| self.here(path));
        save
    }

    /// Every slot a game's saves fill, by save id.
    pub fn slots(&self, rom: &str) -> Result<BTreeMap<String, Slot>> {
        let mut query = self
            .connection
            .prepare("SELECT save_id, slot FROM save_slots WHERE rom_id=?")?;
        let rows = query.query_map([rom], |r| {
            Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?))
        })?;
        let mut slots = BTreeMap::new();
        for row in rows {
            let (id, slot) = row?;
            if let Some(slot) = Slot::parse(&slot) {
                slots.insert(id, slot);
            }
        }
        Ok(slots)
    }

    pub fn quick_save(&self, rom: &str) -> Result<Option<SaveState>> {
        Ok(self
            .connection
            .query_row(
                "SELECT s.* FROM save_states s JOIN save_slots q ON q.save_id=s.id
                 WHERE q.rom_id=? AND q.slot='quick'",
                [rom],
                read_save,
            )
            .optional()?
            .map(|save| self.save_here(save)))
    }

    /// Make `save` the game's quick save. The one it replaces becomes the
    /// previous quick save; the previous one before that is removed.
    pub fn promote_quick(&mut self, rom: &str, save: &str) -> Result<QuickChange> {
        let transaction = self
            .connection
            .transaction_with_behavior(TransactionBehavior::Immediate)?;
        let slot = |slot: Slot| -> Result<Option<String>> {
            Ok(transaction
                .query_row(
                    "SELECT save_id FROM save_slots WHERE rom_id=? AND slot=?",
                    params![rom, slot.key()],
                    |r| r.get(0),
                )
                .optional()?)
        };
        let (quick, previous) = (slot(Slot::Quick)?, slot(Slot::Previous)?);
        let mut change = QuickChange::default();
        if let Some(previous) = previous {
            change.dropped = transaction
                .query_row(
                    "SELECT * FROM save_states WHERE id=?",
                    [&previous],
                    read_save,
                )
                .optional()?;
            transaction.execute("DELETE FROM save_states WHERE id=?", [&previous])?;
            transaction.execute("DELETE FROM save_slots WHERE save_id=?", [&previous])?;
        }
        if let Some(quick) = &quick {
            transaction.execute(
                "UPDATE save_slots SET slot='previous' WHERE rom_id=? AND slot='quick'",
                [rom],
            )?;
            change.replaced = Some(quick.clone());
        }
        transaction.execute(
            "INSERT INTO save_slots(rom_id, slot, save_id) VALUES (?, 'quick', ?)",
            params![rom, save],
        )?;
        transaction.commit()?;
        change.dropped = change.dropped.map(|save| self.save_here(save));
        Ok(change)
    }

    /// Undo a quick save that replaced another: the replaced one is the quick
    /// save again and the new one is kept as the previous. False when there is
    /// nothing to swap.
    pub fn swap_quick(&mut self, rom: &str) -> Result<bool> {
        let transaction = self
            .connection
            .transaction_with_behavior(TransactionBehavior::Immediate)?;
        let rows: Vec<(String, String)> = transaction
            .prepare("SELECT slot, save_id FROM save_slots WHERE rom_id=?")?
            .query_map([rom], |r| Ok((r.get(0)?, r.get(1)?)))?
            .collect::<rusqlite::Result<_>>()?;
        if rows.len() != 2 {
            return Ok(false);
        }
        transaction.execute("DELETE FROM save_slots WHERE rom_id=?", [rom])?;
        for (slot, id) in rows {
            let swapped = if slot == "quick" { "previous" } else { "quick" };
            transaction.execute(
                "INSERT INTO save_slots(rom_id, slot, save_id) VALUES (?, ?, ?)",
                params![rom, swapped, id],
            )?;
        }
        transaction.commit()?;
        Ok(true)
    }

    pub fn schema_version(&self) -> Result<u32> {
        Ok(self
            .connection
            .query_row("SELECT MAX(version) FROM schema_migrations", [], |r| {
                r.get(0)
            })?)
    }

    pub fn synchronize_systems(&mut self, systems: &[SystemDefinition]) -> Result<()> {
        let transaction = self.connection.transaction()?;
        for system in systems {
            transaction.execute("INSERT INTO systems(id,name,short_name,kind,enabled,extensions_json,player_count,manifest_json,created_at,updated_at)
                VALUES (?,?,?,?,1,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET name=excluded.name,short_name=excluded.short_name,kind=excluded.kind,
                extensions_json=excluded.extensions_json,player_count=excluded.player_count,manifest_json=excluded.manifest_json,updated_at=excluded.updated_at
                WHERE manifest_json<>excluded.manifest_json",
                params![system.id, system.name, system.short_name, system.kind, serde_json::to_string(&system.supported_extensions)?,
                    system.player_count, serde_json::to_string(system)?, now(), now()])?;
        }
        transaction.commit()?;
        Ok(())
    }

    pub fn systems(&self, enabled_only: bool) -> Result<Vec<SystemDefinition>> {
        let mut query = self.connection.prepare(if enabled_only {
            "SELECT manifest_json FROM systems WHERE enabled=1 ORDER BY name COLLATE NOCASE"
        } else {
            "SELECT manifest_json FROM systems ORDER BY name COLLATE NOCASE"
        })?;
        let values = query.query_map([], |r| r.get::<_, String>(0))?;
        values
            .map(|value| Ok(serde_json::from_str(&value?)?))
            .collect()
    }

    pub fn set_system_enabled(&self, id: &str, enabled: bool) -> Result<()> {
        self.connection.execute(
            "UPDATE systems SET enabled=?,updated_at=? WHERE id=?",
            params![enabled, now(), id],
        )?;
        Ok(())
    }

    pub fn insert_game(&mut self, game: &Game, rom: &Rom, collection: Option<&str>) -> Result<()> {
        let transaction = self
            .connection
            .transaction_with_behavior(TransactionBehavior::Immediate)?;
        transaction.execute("INSERT INTO games(id,system_id,name,title,game_description,rating,status,import_date) VALUES (?,?,?,?,?,?,?,?)",
            params![game.id, game.system_id, game.name, game.title, game.game_description, game.rating, game.status, game.import_date])?;
        transaction.execute("INSERT INTO roms(id,game_id,file_path,source_path,file_name,file_size,md5,crc32,header,serial,archive_file_index,favorite,last_played,play_count,play_time)
            VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)", params![rom.id, rom.game_id, crate::paths::database_path(&rom.file_path)?,
                rom.source_path.as_deref().map(crate::paths::database_path).transpose()?, rom.file_name, rom.file_size, rom.md5, rom.crc32,
                rom.header, rom.serial, rom.archive_file_index, rom.favorite, rom.last_played, rom.play_count, rom.play_time])?;
        transaction.execute(
            "DELETE FROM removed_games WHERE md5=? AND file_size=?",
            params![rom.md5, rom.file_size],
        )?;
        if let Some(collection) = collection {
            transaction.execute(
                "INSERT OR IGNORE INTO collection_games(collection_id,game_id) VALUES (?,?)",
                params![collection, game.id],
            )?;
        }
        transaction.commit()?;
        Ok(())
    }

    pub fn find_rom(&self, md5: &str, size: u64) -> Result<Option<Rom>> {
        Ok(self
            .connection
            .query_row(
                "SELECT * FROM roms WHERE md5=? COLLATE NOCASE AND file_size=? LIMIT 1",
                params![md5, size],
                read_rom,
            )
            .optional()?
            .map(|rom| self.rom_here(rom)))
    }

    pub fn rom(&self, id: &str) -> Result<Option<Rom>> {
        Ok(self
            .connection
            .query_row("SELECT * FROM roms WHERE id=?", [id], read_rom)
            .optional()?
            .map(|rom| self.rom_here(rom)))
    }
    /// The game file moved: point the ROM at its new absolute path.
    pub fn relocate_rom(&self, id: &str, path: &Path) -> Result<()> {
        let path = path.canonicalize()?;
        self.connection.execute(
            "UPDATE roms SET file_path=?,file_name=? WHERE id=?",
            params![
                crate::paths::database_path(&path)?,
                path.file_name().map(|n| n.to_string_lossy().into_owned()),
                id
            ],
        )?;
        Ok(())
    }
    pub fn rom_for_game(&self, id: &str) -> Result<Option<Rom>> {
        Ok(self
            .connection
            .query_row(
                "SELECT * FROM roms WHERE game_id=? ORDER BY rowid LIMIT 1",
                [id],
                read_rom,
            )
            .optional()?
            .map(|rom| self.rom_here(rom)))
    }

    pub fn games(&self, filter: &Filter, limit: u32, offset: u64) -> Result<Vec<Game>> {
        Ok(self
            .query_games(filter, limit, offset, false)?
            .into_iter()
            .map(|summary| summary.game)
            .collect())
    }
    pub fn filtered_count(&self, filter: &Filter) -> Result<u64> {
        let (predicate, bindings) = filter.predicate();
        Ok(self.connection.query_row(
            &format!("SELECT COUNT(*) FROM games g {predicate}"),
            rusqlite::params_from_iter(bindings),
            |row| row.get(0),
        )?)
    }
    pub fn game(&self, id: &str) -> Result<Option<Game>> {
        Ok(self.connection.query_row("SELECT g.*,a.relative_path AS artwork_path FROM games g LEFT JOIN artwork a ON a.id=g.artwork_id WHERE g.id=?",[id],read_game).optional()?)
    }
    pub fn game_summaries(
        &self,
        filter: &Filter,
        limit: u32,
        offset: u64,
    ) -> Result<Vec<GameSummary>> {
        self.query_games(filter, limit, offset, true)
    }
    fn query_games(
        &self,
        filter: &Filter,
        limit: u32,
        offset: u64,
        summary: bool,
    ) -> Result<Vec<GameSummary>> {
        let (predicate, mut bindings) = filter.predicate();
        let sort = match filter.sort {
            Sort::Automatic if filter.recent => Sort::Recent,
            Sort::Automatic => Sort::Title,
            sort => sort,
        };
        let order = match sort {
            Sort::Rating => "g.rating DESC,",
            Sort::Recent => "played_at DESC,",
            Sort::System => "s.name COLLATE NOCASE,",
            _ => "",
        };
        // Browsing never uses descriptions. Bound display strings before they
        // cross SQLite/worker/UI owners; full detail and export stay lossless.
        let columns = if summary {
            "g.id,g.system_id,substr(g.name,1,4096) AS name,substr(g.title,1,4096) AS title,NULL AS game_description,g.rating,g.status,g.import_date,substr(a.relative_path,1,4096) AS artwork_path"
        } else {
            "g.*,a.relative_path AS artwork_path"
        };
        let sql=format!("SELECT {columns},
            EXISTS(SELECT 1 FROM roms r WHERE r.game_id=g.id AND r.favorite=1) AS is_favorite,
            (SELECT MAX(last_played) FROM roms r WHERE r.game_id=g.id) AS played_at
            FROM games g JOIN systems s ON s.id=g.system_id LEFT JOIN artwork a ON a.id=g.artwork_id {predicate}
            ORDER BY {order} COALESCE(NULLIF(g.title,''),g.name) COLLATE NOCASE,g.id LIMIT ? OFFSET ?");
        bindings.push(i64::from(limit.min(4096)).into());
        bindings.push(i64::try_from(offset)?.into());
        let mut statement = self.connection.prepare(&sql)?;
        Ok(statement
            .query_map(rusqlite::params_from_iter(bindings), |row| {
                Ok(GameSummary {
                    game: read_game(row)?,
                    favorite: row.get("is_favorite")?,
                    last_played: row.get("played_at")?,
                })
            })?
            .collect::<rusqlite::Result<_>>()?)
    }

    pub fn counts(&self) -> Result<(u64, u64, u64)> {
        Ok(self.connection.query_row("SELECT COUNT(*),COALESCE(SUM(EXISTS(SELECT 1 FROM roms r WHERE r.game_id=g.id AND r.last_played IS NOT NULL)),0),
            COALESCE(SUM(EXISTS(SELECT 1 FROM roms r WHERE r.game_id=g.id AND r.favorite=1)),0) FROM games g", [], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)))?)
    }

    pub fn system_counts(&self) -> Result<BTreeMap<String, u32>> {
        let mut statement = self
            .connection
            .prepare("SELECT system_id,COUNT(*) FROM games GROUP BY system_id")?;
        Ok(statement
            .query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?
            .collect::<rusqlite::Result<_>>()?)
    }

    pub fn collection_counts(&self) -> Result<BTreeMap<String, u32>> {
        let mut statement = self.connection.prepare(
            "SELECT collection_id,COUNT(*) FROM collection_games GROUP BY collection_id",
        )?;
        Ok(statement
            .query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?
            .collect::<rusqlite::Result<_>>()?)
    }

    pub fn collections(&self) -> Result<Vec<Collection>> {
        let mut statement = self
            .connection
            .prepare("SELECT * FROM collections ORDER BY sort_order,name COLLATE NOCASE")?;
        Ok(statement
            .query_map([], |r| {
                Ok(Collection {
                    id: read_id(r, "id")?,
                    name: r.get("name")?,
                    kind: r.get("kind")?,
                    folder_id: r.get("folder_id")?,
                    smart_query: r.get("smart_query")?,
                })
            })?
            .collect::<rusqlite::Result<_>>()?)
    }

    pub fn create_collection(&self, name: &str) -> Result<String> {
        if name.trim().is_empty() {
            return Err(invalid("Give the collection a name."));
        }
        let id = new_id();
        self.connection.execute(
            "INSERT INTO collections(id,name,kind) VALUES (?,?,'regular')",
            params![id, name.trim()],
        )?;
        Ok(id)
    }

    pub fn add_to_collection(&self, game: &str, collection: &str) -> Result<()> {
        self.connection.execute(
            "INSERT OR IGNORE INTO collection_games(collection_id,game_id) VALUES (?,?)",
            params![collection, game],
        )?;
        Ok(())
    }

    pub fn set_favorite(&self, game: &str, value: bool) -> Result<()> {
        self.connection.execute(
            "UPDATE roms SET favorite=? WHERE game_id=?",
            params![value, game],
        )?;
        Ok(())
    }
    pub fn set_rating(&self, game: &str, value: u32) -> Result<()> {
        self.connection.execute(
            "UPDATE games SET rating=? WHERE id=?",
            params![value.min(5), game],
        )?;
        Ok(())
    }
    pub fn update_metadata(
        &mut self,
        id: &str,
        metadata: &crate::metadata::Metadata,
        artwork: Option<&str>,
    ) -> Result<()> {
        if artwork.is_some_and(|path| {
            path.is_empty()
                || !Path::new(path)
                    .components()
                    .all(|part| matches!(part, std::path::Component::Normal(_)))
        }) {
            return Err(invalid("Invalid artwork cache path."));
        }
        let transaction = self.connection.transaction()?;
        let artwork_id = if let Some(path) = artwork {
            transaction.execute("INSERT INTO artwork(id,relative_path,source_url,created_at) VALUES (?,?,?,?) ON CONFLICT(relative_path) DO UPDATE SET source_url=excluded.source_url",params![new_id(),path,metadata.cover_url,now()])?;
            Some(transaction.query_row(
                "SELECT id FROM artwork WHERE relative_path=?",
                [path],
                |row| row.get::<_, String>(0),
            )?)
        } else {
            None
        };
        let updated=transaction.execute("UPDATE games SET title=COALESCE(?,title),game_description=COALESCE(?,game_description),last_info_sync=?,artwork_id=COALESCE(?,artwork_id),openvgdb_release_id=COALESCE(?,openvgdb_release_id) WHERE id=?",params![metadata.title,metadata.description,now(),artwork_id,metadata.archive_identifier,id])?;
        if updated == 0 {
            return Err(invalid("Game is missing from the library."));
        }
        transaction.commit()?;
        Ok(())
    }
    pub fn remove_game(&self, game: &str) -> Result<()> {
        // Removing a database record must never delete a user's ROM.
        let transaction = self.connection.unchecked_transaction()?;
        transaction.execute(
            "INSERT OR REPLACE INTO removed_games(md5,file_size,removed_at)
             SELECT md5,file_size,? FROM roms WHERE game_id=?",
            params![now(), game],
        )?;
        transaction.execute("DELETE FROM games WHERE id=?", [game])?;
        transaction.commit()?;
        Ok(())
    }
    pub fn record_play(&self, rom: &str) -> Result<()> {
        self.connection.execute(
            "UPDATE roms SET last_played=?,play_count=play_count+1 WHERE id=?",
            params![now(), rom],
        )?;
        Ok(())
    }
    pub fn add_play_time(&self, rom: &str, seconds: f64) -> Result<()> {
        if seconds.is_finite() && seconds > 0.0 {
            self.connection.execute(
                "UPDATE roms SET play_time=play_time+? WHERE id=?",
                params![seconds, rom],
            )?;
        }
        Ok(())
    }
    pub fn organize(&self) -> Result<()> {
        self.connection.execute_batch("PRAGMA optimize; VACUUM;")?;
        Ok(())
    }

    pub fn insert_save(&self, state: &SaveState) -> Result<()> {
        insert_save(&self.connection, state)
    }

    pub fn saves(&self, rom: Option<&str>) -> Result<Vec<SaveState>> {
        let mut statement = self.connection.prepare(
            "SELECT * FROM save_states WHERE (? IS NULL OR rom_id=?) ORDER BY timestamp DESC",
        )?;
        Ok(statement
            .query_map(params![rom, rom], |r| Ok(self.save_here(read_save(r)?)))?
            .collect::<rusqlite::Result<_>>()?)
    }

    pub fn saved_sessions(&self, limit: u32, offset: u64) -> Result<(u64, Vec<SavedSession>)> {
        let total = self.connection.query_row("SELECT count(*) FROM save_states s JOIN roms r ON r.id=s.rom_id JOIN games g ON g.id=r.game_id", [], |r| r.get(0))?;
        let offset =
            i64::try_from(offset).map_err(|_| invalid("Saved-session offset is too large."))?;
        let mut query = self.connection.prepare("SELECT s.id,s.rom_id,s.core_identifier,s.core_version,s.file_path,substr(s.name,1,512) AS name,s.timestamp,NULL AS user_description,s.preview_path,g.id AS saved_game_id,substr(CASE WHEN g.title IS NULL OR trim(g.title)='' THEN g.name ELSE g.title END,1,512) AS saved_title,g.system_id AS saved_system,sl.slot AS saved_slot FROM save_states s JOIN roms r ON r.id=s.rom_id JOIN games g ON g.id=r.game_id LEFT JOIN save_slots sl ON sl.save_id=s.id ORDER BY s.timestamp DESC,s.id LIMIT ? OFFSET ?")?;
        let rows = query
            .query_map(params![limit.min(256), offset], |r| {
                Ok(SavedSession {
                    state: self.save_here(read_save(r)?),
                    game_id: read_id(r, "saved_game_id")?,
                    title: r.get("saved_title")?,
                    system_id: r.get("saved_system")?,
                    slot: r
                        .get::<_, Option<String>>("saved_slot")?
                        .as_deref()
                        .and_then(Slot::parse),
                })
            })?
            .collect::<rusqlite::Result<_>>()?;
        Ok((total, rows))
    }

    pub fn save(&self, id: &str) -> Result<Option<SaveState>> {
        Ok(self
            .connection
            .query_row("SELECT * FROM save_states WHERE id=?", [id], read_save)
            .optional()?
            .map(|save| self.save_here(save)))
    }
    pub fn insert_screenshot(&self, screenshot: &Screenshot) -> Result<()> {
        self.connection.execute("INSERT INTO screenshots(id,rom_id,file_path,name,timestamp,user_description) VALUES (?,?,?,?,?,?)",
            params![screenshot.id,screenshot.rom_id,crate::paths::database_path(&screenshot.file_path)?,screenshot.name,screenshot.timestamp,screenshot.user_description])?;
        Ok(())
    }
    pub fn screenshots(
        &self,
        rom: Option<&str>,
        limit: u32,
        offset: u64,
    ) -> Result<Vec<Screenshot>> {
        let mut statement=self.connection.prepare("SELECT * FROM screenshots WHERE (? IS NULL OR rom_id=?) ORDER BY timestamp DESC,id LIMIT ? OFFSET ?")?;
        Ok(statement
            .query_map(
                params![rom, rom, limit.min(512), i64::try_from(offset)?],
                |row| {
                    Ok(Screenshot {
                        id: row.get("id")?,
                        rom_id: row.get("rom_id")?,
                        file_path: self.here(row.get::<_, String>("file_path")?.into()),
                        name: row.get("name")?,
                        timestamp: row.get("timestamp")?,
                        user_description: row.get("user_description")?,
                    })
                },
            )?
            .collect::<rusqlite::Result<_>>()?)
    }

    /// A page of the Screenshots view, newest first, with the game each was taken
    /// in (when the game is still in the library).
    pub fn screenshot_page(&self, limit: u32, offset: u64) -> Result<(u64, Vec<ScreenshotEntry>)> {
        let total = self
            .connection
            .query_row("SELECT count(*) FROM screenshots", [], |r| r.get(0))?;
        let offset =
            i64::try_from(offset).map_err(|_| invalid("Screenshot offset is too large."))?;
        let mut query = self.connection.prepare("SELECT s.id,s.rom_id,s.file_path,s.name,s.timestamp,s.user_description,substr(CASE WHEN g.title IS NULL OR trim(g.title)='' THEN g.name ELSE g.title END,1,512) AS shot_title,g.system_id AS shot_system FROM screenshots s LEFT JOIN roms r ON r.id=s.rom_id LEFT JOIN games g ON g.id=r.game_id ORDER BY s.timestamp DESC,s.id LIMIT ? OFFSET ?")?;
        let rows = query
            .query_map(params![limit.min(256), offset], |r| {
                Ok(ScreenshotEntry {
                    shot: Screenshot {
                        id: r.get("id")?,
                        rom_id: r.get("rom_id")?,
                        file_path: self.here(r.get::<_, String>("file_path")?.into()),
                        name: r.get("name")?,
                        timestamp: r.get("timestamp")?,
                        user_description: r.get("user_description")?,
                    },
                    title: r.get("shot_title")?,
                    system_id: r.get("shot_system")?,
                })
            })?
            .collect::<rusqlite::Result<_>>()?;
        Ok((total, rows))
    }
    /// Bring the screenshot records in line with the folder: a PNG in it with no
    /// record gets one (dated by the file), and a record whose file is gone is
    /// dropped. Returns how many records changed.
    pub fn reconcile_screenshots(&self, folder: &Path) -> Result<usize> {
        let mut changed = 0;
        let known: Vec<(String, PathBuf)> = self
            .connection
            .prepare("SELECT id,file_path FROM screenshots")?
            .query_map([], |r| {
                Ok((r.get(0)?, self.here(r.get::<_, String>(1)?.into())))
            })?
            .collect::<rusqlite::Result<_>>()?;
        for (id, path) in &known {
            if !path.exists() {
                changed += self
                    .connection
                    .execute("DELETE FROM screenshots WHERE id=?", [id])?;
            }
        }
        let entries = match std::fs::read_dir(folder) {
            Ok(entries) => entries,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(changed),
            Err(error) => return Err(error.into()),
        };
        let recorded: std::collections::HashSet<&Path> =
            known.iter().map(|(_, path)| path.as_path()).collect();
        for entry in entries {
            let entry = entry?;
            let path = entry.path();
            let metadata = entry.metadata()?;
            if !metadata.is_file()
                || !path
                    .extension()
                    .is_some_and(|extension| extension.eq_ignore_ascii_case("png"))
            {
                continue;
            }
            if crate::paths::database_path(&path).is_err() || recorded.contains(path.as_path()) {
                continue;
            }
            // Captures are named by their id; keep it when the name is one.
            let id = path
                .file_stem()
                .and_then(|stem| stem.to_str())
                .and_then(|stem| uuid::Uuid::parse_str(stem).ok())
                .map(|id| id.to_string().to_uppercase())
                .filter(|id| {
                    self.connection
                        .query_row("SELECT 1 FROM screenshots WHERE id=?", [id], |_| Ok(()))
                        .optional()
                        .ok()
                        .flatten()
                        .is_none()
                })
                .unwrap_or_else(crate::new_id);
            let timestamp = metadata
                .modified()
                .ok()
                .and_then(|time| time.duration_since(std::time::UNIX_EPOCH).ok())
                .map_or_else(crate::now, |time| time.as_secs_f64());
            self.insert_screenshot(&Screenshot {
                id,
                rom_id: None,
                file_path: path,
                name: None,
                timestamp,
                user_description: None,
            })?;
            changed += 1;
        }
        Ok(changed)
    }

    pub fn enqueue(&self, job: &ImportJob) -> Result<()> {
        self.connection.execute("INSERT INTO import_queue(id,source_path,collection_id,preferred_system_id,state,progress,error_message,created_at,updated_at) VALUES (?,?,?,?,?,?,?,?,?)",
            params![job.id,crate::paths::database_path(&job.source)?,job.collection,job.preferred_system,job.state,job.progress,job.error,job.created,job.updated])?;
        Ok(())
    }

    pub fn recover_imports(&self) -> Result<()> {
        self.connection.execute("UPDATE import_queue SET state='queued',progress=0,updated_at=? WHERE state='processing'", [now()])?;
        Ok(())
    }

    pub fn update_import(
        &self,
        id: &str,
        state: &str,
        progress: f64,
        error: Option<&str>,
    ) -> Result<()> {
        if !["queued", "processing", "completed", "failed"].contains(&state)
            || !progress.is_finite()
        {
            return Err(invalid("Invalid import state."));
        }
        self.connection.execute(
            "UPDATE import_queue SET state=?,progress=?,error_message=?,updated_at=? WHERE id=?",
            params![state, progress.clamp(0.0, 1.0), error, now(), id],
        )?;
        Ok(())
    }

    pub fn next_import(&mut self) -> Result<Option<ImportJob>> {
        let transaction = self
            .connection
            .transaction_with_behavior(TransactionBehavior::Immediate)?;
        loop {
            let row = transaction.query_row("SELECT rowid,* FROM import_queue WHERE state='queued' ORDER BY created_at,rowid LIMIT 1",
                [], |r| Ok((r.get::<_,i64>("rowid")?, read_job(r)))).optional()?;
            match row {
                None => {
                    transaction.commit()?;
                    return Ok(None);
                }
                Some((rowid, Ok(mut job))) => {
                    transaction.execute(
                        "UPDATE import_queue SET state='processing',updated_at=? WHERE rowid=?",
                        params![now(), rowid],
                    )?;
                    job.state = "processing".into();
                    transaction.commit()?;
                    return Ok(Some(job));
                }
                Some((rowid, Err(error))) => {
                    transaction.execute("UPDATE import_queue SET id=?,source_path=COALESCE(source_path,?),collection_id=NULL,preferred_system_id=NULL,
                        state='failed',progress=1,error_message=?,created_at=?,updated_at=? WHERE rowid=?",
                        params![new_id(),"/invalid-import-source",format!("Quarantined invalid persisted import job: {error}"),now(),now(),rowid])?;
                }
            }
        }
    }

    pub fn import_jobs(&self, include_finished: bool) -> Result<Vec<ImportJob>> {
        let mut statement = self.connection.prepare("SELECT * FROM import_queue WHERE (? OR state IN ('queued','processing')) ORDER BY created_at,rowid")?;
        Ok(statement
            .query_map([include_finished], read_job)?
            .collect::<rusqlite::Result<_>>()?)
    }
}

/// One that is recorded already is left as it is: an error would make the caller
/// take back a save that is complete on disk.
pub(crate) fn insert_save(connection: &Connection, state: &SaveState) -> Result<()> {
    connection.execute("INSERT INTO save_states(id,rom_id,core_identifier,core_version,file_path,name,timestamp,user_description,preview_path) VALUES (?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO NOTHING",
            params![state.id,state.rom_id,state.core_identifier,state.core_version,crate::paths::database_path(&state.file_path)?,state.name,state.timestamp,state.user_description,state.preview_path.as_deref().map(crate::paths::database_path).transpose()?])?;
    Ok(())
}
fn read_id(row: &Row<'_>, column: &str) -> rusqlite::Result<String> {
    let value: String = row.get(column)?;
    uuid::Uuid::parse_str(&value).map_err(|e| {
        rusqlite::Error::FromSqlConversionFailure(
            row.as_ref().column_index(column).unwrap_or(0),
            rusqlite::types::Type::Text,
            Box::new(e),
        )
    })?;
    Ok(value)
}

fn read_game(row: &Row<'_>) -> rusqlite::Result<Game> {
    Ok(Game {
        id: read_id(row, "id")?,
        system_id: row.get("system_id")?,
        name: row.get("name")?,
        title: row.get("title")?,
        game_description: row.get("game_description")?,
        rating: row.get("rating")?,
        status: row.get("status")?,
        import_date: row.get("import_date")?,
        artwork_path: row.get("artwork_path")?,
    })
}

fn read_save(r: &Row<'_>) -> rusqlite::Result<SaveState> {
    Ok(SaveState {
        id: read_id(r, "id")?,
        rom_id: read_id(r, "rom_id")?,
        core_identifier: r.get("core_identifier")?,
        core_version: r.get("core_version")?,
        file_path: PathBuf::from(r.get::<_, String>("file_path")?),
        name: r.get("name")?,
        timestamp: r.get("timestamp")?,
        user_description: r.get("user_description")?,
        preview_path: r
            .get::<_, Option<String>>("preview_path")?
            .map(PathBuf::from),
    })
}
pub(crate) fn read_rom(row: &Row<'_>) -> rusqlite::Result<Rom> {
    Ok(Rom {
        id: read_id(row, "id")?,
        game_id: read_id(row, "game_id")?,
        file_path: PathBuf::from(row.get::<_, String>("file_path")?),
        source_path: row
            .get::<_, Option<String>>("source_path")?
            .map(PathBuf::from),
        file_name: row.get("file_name")?,
        file_size: row.get("file_size")?,
        md5: row.get("md5")?,
        crc32: row.get("crc32")?,
        header: row.get("header")?,
        serial: row.get("serial")?,
        archive_file_index: row.get("archive_file_index")?,
        favorite: row.get("favorite")?,
        last_played: row.get("last_played")?,
        play_count: row.get("play_count")?,
        play_time: row.get("play_time")?,
    })
}

fn read_job(row: &Row<'_>) -> rusqlite::Result<ImportJob> {
    let created: f64 = row.get("created_at")?;
    let updated: f64 = row.get("updated_at")?;
    let state: String = row.get("state")?;
    let collection: Option<String> = row.get("collection_id")?;
    if !created.is_finite()
        || !updated.is_finite()
        || !["queued", "processing", "completed", "failed"].contains(&state.as_str())
        || collection
            .as_deref()
            .is_some_and(|id| uuid::Uuid::parse_str(id).is_err())
    {
        return Err(rusqlite::Error::InvalidQuery);
    }
    Ok(ImportJob {
        id: read_id(row, "id")?,
        source: PathBuf::from(row.get::<_, String>("source_path")?),
        collection,
        preferred_system: row.get("preferred_system_id")?,
        state,
        progress: row.get("progress")?,
        error: row.get("error_message")?,
        created,
        updated,
    })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    #[test]
    fn saved_session_pages_are_bounded_stable_and_include_automatic_saves() {
        let (_temp, mut library, game, rom) = fixture();
        library.insert_game(&game, &rom, None).unwrap();
        for index in 0..257 {
            library
                .insert_save(&SaveState {
                    id: new_id(),
                    rom_id: rom.id.clone(),
                    core_identifier: "fixture.core".into(),
                    core_version: None,
                    file_path: PathBuf::from(format!("/saved/{index}")),
                    name: Some(
                        if index % 2 == 0 {
                            "Auto Save"
                        } else {
                            "Manual Save"
                        }
                        .into(),
                    ),
                    timestamp: 42.0,
                    user_description: Some("unused large description".repeat(100)),
                    preview_path: Some(PathBuf::from("/preview.png")),
                })
                .unwrap();
        }
        let (total, first) = library.saved_sessions(1000, 0).unwrap();
        let (_, last) = library.saved_sessions(256, 256).unwrap();
        assert_eq!(total, 257);
        assert_eq!(first.len(), 256);
        assert_eq!(last.len(), 1);
        let ids = first
            .iter()
            .chain(&last)
            .map(|row| row.state.id.clone())
            .collect::<Vec<_>>();
        assert!(ids.windows(2).all(|pair| pair[0] < pair[1]));
        assert!(first.iter().all(|row| row.game_id == game.id
            && row.state.rom_id == rom.id
            && row.system_id == game.system_id
            && row.state.user_description.is_none()));
        assert!(
            first
                .iter()
                .any(|row| row.state.name.as_deref() == Some("Auto Save"))
        );
        assert!(library.saved_sessions(10, u64::MAX).is_err());
        assert_eq!(library.saved_sessions(0, 0).unwrap().0, 257);
    }
    #[test]
    fn screenshots_reconcile_with_their_folder_and_page_with_their_game() {
        let (temp, mut library, game, rom) = fixture();
        library.insert_game(&game, &rom, None).unwrap();
        let folder = temp.0.join("Screenshots");
        std::fs::create_dir_all(&folder).unwrap();
        // A capture with its record, a file from before records, a record whose file
        // is gone, and a file that is not a PNG.
        let taken = folder.join(format!("{}.png", new_id()));
        std::fs::write(&taken, b"png").unwrap();
        let id = taken.file_stem().unwrap().to_str().unwrap().to_owned();
        library
            .insert_screenshot(&Screenshot {
                id: id.clone(),
                rom_id: Some(rom.id.clone()),
                file_path: taken.clone(),
                name: None,
                timestamp: 50.0,
                user_description: None,
            })
            .unwrap();
        let loose = folder.join("Earlier Capture.PNG");
        std::fs::write(&loose, b"png").unwrap();
        std::fs::write(folder.join("notes.txt"), b"text").unwrap();
        library
            .insert_screenshot(&Screenshot {
                id: new_id(),
                rom_id: None,
                file_path: folder.join("deleted.png"),
                name: None,
                timestamp: 60.0,
                user_description: None,
            })
            .unwrap();
        assert_eq!(library.reconcile_screenshots(&folder).unwrap(), 2);
        // Safe to run again: nothing left to change.
        assert_eq!(library.reconcile_screenshots(&folder).unwrap(), 0);
        let (total, rows) = library.screenshot_page(10, 0).unwrap();
        assert_eq!(total, 2);
        let capture = rows.iter().find(|row| row.shot.id == id).unwrap();
        assert_eq!(
            capture.title.as_deref(),
            Some(game.title.as_deref().unwrap_or(&game.name))
        );
        assert_eq!(capture.system_id.as_deref(), Some(game.system_id.as_str()));
        let found = rows.iter().find(|row| row.shot.file_path == loose).unwrap();
        assert!(found.title.is_none() && found.shot.rom_id.is_none());
        assert!(
            library
                .reconcile_screenshots(&temp.0.join("missing"))
                .is_ok()
        );
    }
    fn save(rom: &Rom, timestamp: f64) -> SaveState {
        SaveState {
            id: new_id(),
            rom_id: rom.id.clone(),
            core_identifier: "fixture.core".into(),
            core_version: None,
            file_path: PathBuf::from(format!("/saved/{}", new_id())),
            name: Some("Auto Save".into()),
            timestamp,
            user_description: None,
            preview_path: None,
        }
    }
    #[test]
    fn existing_saves_migrate_newest_to_quick_and_keep_the_rest() {
        let (temp, mut library, game, rom) = fixture();
        library.insert_game(&game, &rom, None).unwrap();
        let states: Vec<_> = [10.0, 30.0, 20.0].iter().map(|t| save(&rom, *t)).collect();
        for state in &states {
            library.insert_save(state).unwrap();
        }
        // An earlier build's library: saves but no slots yet.
        library
            .connection
            .execute_batch("DELETE FROM save_slots; DELETE FROM save_slots_migrated;")
            .unwrap();
        drop(library);
        let library = Library::open(&temp.0.join("Library.sqlite3")).unwrap();
        assert_eq!(
            library.quick_save(&rom.id).unwrap().unwrap().id,
            states[1].id
        );
        let slots = library.slots(&rom.id).unwrap();
        assert_eq!(slots.len(), 1, "older saves stay without a slot");
        assert_eq!(library.saves(Some(&rom.id)).unwrap().len(), 3);
        // Runs once: a later open never re-promotes.
        library
            .connection
            .execute("DELETE FROM save_slots", [])
            .unwrap();
        drop(library);
        let library = Library::open(&temp.0.join("Library.sqlite3")).unwrap();
        assert!(library.quick_save(&rom.id).unwrap().is_none());
        let (_, sessions) = library.saved_sessions(10, 0).unwrap();
        assert!(sessions.iter().all(|row| row.slot.is_none()));
    }
    #[test]
    fn quick_saves_roll_one_back_and_never_touch_migrated_saves() {
        let (_temp, mut library, game, rom) = fixture();
        library.insert_game(&game, &rom, None).unwrap();
        let old = save(&rom, 1.0);
        library.insert_save(&old).unwrap();
        library
            .connection
            .execute("DELETE FROM save_slots", [])
            .unwrap();
        let first = save(&rom, 2.0);
        library.insert_save(&first).unwrap();
        let change = library.promote_quick(&rom.id, &first.id).unwrap();
        assert!(change.replaced.is_none() && change.dropped.is_none());
        let second = save(&rom, 3.0);
        library.insert_save(&second).unwrap();
        let change = library.promote_quick(&rom.id, &second.id).unwrap();
        assert_eq!(change.replaced.as_deref(), Some(first.id.as_str()));
        assert!(change.dropped.is_none());
        let third = save(&rom, 4.0);
        library.insert_save(&third).unwrap();
        let change = library.promote_quick(&rom.id, &third.id).unwrap();
        assert_eq!(change.dropped.unwrap().id, first.id);
        let slots = library.slots(&rom.id).unwrap();
        assert_eq!(slots.get(&third.id), Some(&Slot::Quick));
        assert_eq!(slots.get(&second.id), Some(&Slot::Previous));
        assert!(library.save(&first.id).unwrap().is_none());
        assert!(
            library.save(&old.id).unwrap().is_some(),
            "migrated save kept"
        );
        // Undo swaps the two back; a second swap restores the new one.
        assert!(library.swap_quick(&rom.id).unwrap());
        assert_eq!(library.quick_save(&rom.id).unwrap().unwrap().id, second.id);
        let (_, sessions) = library.saved_sessions(10, 0).unwrap();
        let slot = |id: &str| sessions.iter().find(|row| row.state.id == id).unwrap().slot;
        assert_eq!(slot(&third.id), Some(Slot::Previous));
        assert_eq!(slot(&old.id), None);
    }
    #[test]
    fn queue_claim_is_atomic_between_connections() {
        let (temp, mut first, _game, _rom) = fixture();
        let mut second = Library::open(&temp.0.join("Library.sqlite3")).unwrap();
        let job = ImportJob::new(temp.0.join("diagnostic.gba"), None, None);
        first.enqueue(&job).unwrap();
        assert_eq!(first.next_import().unwrap().unwrap().state, "processing");
        assert!(second.next_import().unwrap().is_none());
        first.update_import(&job.id, "queued", 0.0, None).unwrap();
        assert_eq!(second.next_import().unwrap().unwrap().id, job.id);
    }
    #[test]
    fn sorting_is_global_before_paging_and_summary_contains_rom_fields() {
        let (_temp, mut library, mut game, mut rom) = fixture();
        let mut ids = Vec::new();
        for (name, rating, played) in [("Alpha", 1, 10.0), ("Zulu", 5, 30.0), ("Middle", 3, 20.0)] {
            game.id = new_id();
            game.name = name.into();
            game.rating = rating;
            rom.id = new_id();
            rom.game_id = game.id.clone();
            rom.md5 = new_id();
            rom.file_path = PathBuf::from(format!("/{name}.gba"));
            rom.last_played = Some(played);
            rom.favorite = rating == 5;
            library.insert_game(&game, &rom, None).unwrap();
            ids.push(game.id.clone());
        }
        let filter = Filter {
            sort: Sort::Rating,
            ..Default::default()
        };
        assert_eq!(library.filtered_count(&filter).unwrap(), 3);
        let first = library.game_summaries(&filter, 1, 0).unwrap();
        assert_eq!(first[0].game.id, ids[1]);
        assert!(first[0].favorite);
        assert_eq!(first[0].last_played, Some(30.0));
        assert_eq!(
            library.game_summaries(&filter, 1, 1).unwrap()[0].game.id,
            ids[2]
        );
        assert_eq!(
            library
                .game_summaries(
                    &Filter {
                        sort: Sort::Recent,
                        ..Default::default()
                    },
                    1,
                    0
                )
                .unwrap()[0]
                .game
                .id,
            ids[1]
        );
    }
    #[test]
    fn rejects_unrepresentable_paths_without_partial_game_records() {
        use std::{ffi::OsString, os::unix::ffi::OsStringExt};
        let (_temp, mut library, game, mut rom) = fixture();
        rom.file_path = PathBuf::from(OsString::from_vec(b"/invalid-\xff.gba".to_vec()));
        assert!(library.insert_game(&game, &rom, None).is_err());
        assert!(library.games(&Filter::default(), 10, 0).unwrap().is_empty());
        assert!(library.rom_for_game(&game.id).unwrap().is_none());
    }
    pub(crate) fn fixture() -> (crate::TestDirectory, Library, Game, Rom) {
        let temp = crate::TestDirectory::new();
        let mut library = Library::open(&temp.0.join("Library.sqlite3")).unwrap();
        library
            .synchronize_systems(&SystemDefinition::bundled().unwrap())
            .unwrap();
        let game = Game {
            id: new_id(),
            system_id: "openemu.system.gba".into(),
            name: "Test game".into(),
            title: None,
            game_description: None,
            rating: 0,
            status: 0,
            import_date: 1_700_000_000.25,
            artwork_path: None,
        };
        let rom = Rom {
            id: new_id(),
            game_id: game.id.clone(),
            file_path: temp.0.join("test.gba"),
            source_path: None,
            file_name: "test.gba".into(),
            file_size: 3,
            md5: "900150983CD24FB0D6963F7D28E17F72".into(),
            crc32: "352441C2".into(),
            header: None,
            serial: None,
            archive_file_index: None,
            favorite: false,
            last_played: None,
            play_count: 0,
            play_time: 0.0,
        };
        (temp, library, game, rom)
    }

    #[test]
    fn browse_projection_bounds_text_and_omits_large_description_without_changing_details() {
        let (_directory, mut library, mut game, rom) = fixture();
        game.name = "🕹".repeat(5000);
        game.title = Some("A".repeat(5000));
        game.game_description = Some("Description".repeat(100_000));
        library.insert_game(&game, &rom, None).unwrap();
        let summary = library
            .game_summaries(&Filter::default(), 1, 0)
            .unwrap()
            .remove(0);
        assert_eq!(summary.game.name.chars().count(), 4096);
        assert_eq!(summary.game.title.as_ref().unwrap().len(), 4096);
        assert!(summary.game.game_description.is_none());
        assert_eq!(library.game(&game.id).unwrap().unwrap(), game);
        assert_eq!(library.games(&Filter::default(), 1, 0).unwrap(), vec![game]);
    }

    #[test]
    fn migration_and_round_trip_keep_uppercase_ids_and_epoch_dates() {
        let (temp, mut library, game, rom) = fixture();
        assert_eq!(library.schema_version().unwrap(), 3);
        assert!(library.systems(true).unwrap().len() >= 40);
        library.insert_game(&game, &rom, None).unwrap();
        let collection = library.create_collection("Handhelds").unwrap();
        library.add_to_collection(&game.id, &collection).unwrap();
        drop(library);
        let library = Library::open(&temp.0.join("Library.sqlite3")).unwrap();
        assert_eq!(
            library.games(&Filter::default(), 100, 0).unwrap(),
            vec![game.clone()]
        );
        assert_eq!(library.rom_for_game(&game.id).unwrap(), Some(rom));
        assert_eq!(
            library
                .games(
                    &Filter {
                        collection: Some(collection.clone()),
                        ..Default::default()
                    },
                    10,
                    0
                )
                .unwrap()
                .len(),
            1
        );
        assert_eq!(library.collection_counts().unwrap()[&collection], 1);
        assert_eq!(library.system_counts().unwrap()["openemu.system.gba"], 1);
        library
            .set_system_enabled("openemu.system.gba", false)
            .unwrap();
        assert!(
            !library
                .systems(true)
                .unwrap()
                .iter()
                .any(|s| s.id == "openemu.system.gba")
        );
    }

    #[test]
    fn literal_search_escapes_sql_wildcards_and_paging_is_stable() {
        let (_temp, mut library, mut game, rom) = fixture();
        game.name = "100%_\\ complete".into();
        library.insert_game(&game, &rom, None).unwrap();
        let filter = Filter {
            search: "%_\\".into(),
            ..Default::default()
        };
        assert_eq!(library.games(&filter, 1, 0).unwrap().len(), 1);
        assert!(library.games(&filter, 1, 1).unwrap().is_empty());
        assert!(
            library
                .games(
                    &Filter {
                        search: "' OR 1=1 --".into(),
                        ..Default::default()
                    },
                    1,
                    0
                )
                .unwrap()
                .is_empty()
        );
        assert!(library.games(&filter, 0, 0).unwrap().is_empty());
    }

    #[test]
    fn filters_and_counts_follow_rom_state_and_removal_preserves_file() {
        let (_temp, mut library, game, rom) = fixture();
        std::fs::write(&rom.file_path, b"abc").unwrap();
        library.insert_game(&game, &rom, None).unwrap();
        assert_eq!(library.counts().unwrap(), (1, 0, 0));
        library.set_favorite(&game.id, true).unwrap();
        library.record_play(&rom.id).unwrap();
        library.add_play_time(&rom.id, 2.5).unwrap();
        library.set_rating(&game.id, 99).unwrap();
        assert_eq!(library.counts().unwrap(), (1, 1, 1));
        assert_eq!(
            library
                .games(
                    &Filter {
                        favorites: true,
                        recent: true,
                        ..Default::default()
                    },
                    10,
                    0
                )
                .unwrap()[0]
                .rating,
            5
        );
        assert_eq!(
            library.rom_for_game(&game.id).unwrap().unwrap().play_time,
            2.5
        );
        library.organize().unwrap();
        library.remove_game(&game.id).unwrap();
        assert_eq!(library.counts().unwrap(), (0, 0, 0));
        assert_eq!(std::fs::read(&rom.file_path).unwrap(), b"abc");
    }

    #[test]
    fn failed_related_insert_rolls_back_game_and_rom_together() {
        let (_temp, mut library, game, rom) = fixture();
        assert!(library.insert_game(&game, &rom, Some(&new_id())).is_err());
        assert_eq!(library.counts().unwrap(), (0, 0, 0));
        assert!(library.find_rom(&rom.md5, rom.file_size).unwrap().is_none());
    }

    #[test]
    fn corrupt_oldest_queue_row_is_retained_as_failed_and_does_not_block() {
        let (temp, mut library, _, _) = fixture();
        let malformed = ImportJob {
            id: "not-a-uuid".into(),
            created: 0.0,
            ..ImportJob::new(temp.0.join("bad.gba"), None, None)
        };
        let next = ImportJob::new(
            temp.0.join("good.bin"),
            Some("openemu.system.snes".into()),
            None,
        );
        library.enqueue(&malformed).unwrap();
        library.enqueue(&next).unwrap();
        assert_eq!(library.next_import().unwrap().unwrap().id, next.id);
        let jobs = library.import_jobs(true).unwrap();
        assert_eq!(jobs.len(), 2);
        assert!(jobs.iter().any(|job| {
            job.state == "failed"
                && job
                    .error
                    .as_deref()
                    .unwrap_or("")
                    .contains("Quarantined invalid persisted import job")
        }));
        library
            .update_import(&next.id, "processing", 0.5, None)
            .unwrap();
        library.recover_imports().unwrap();
        let recovered = library.next_import().unwrap().unwrap();
        assert_eq!(
            recovered.preferred_system,
            Some("openemu.system.snes".into())
        );
        assert_eq!(recovered.progress, 0.0);
        library
            .update_import(&next.id, "completed", 1.0, None)
            .unwrap();
        assert!(library.next_import().unwrap().is_none());
    }
}
