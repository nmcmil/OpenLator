-- SPDX-License-Identifier: BSD-3-Clause
-- Existing OpenLator schema, preserved from the Swift implementation.
CREATE TABLE systems (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    short_name TEXT NOT NULL,
    kind TEXT NOT NULL,
    enabled INTEGER NOT NULL DEFAULT 1 CHECK (enabled IN (0, 1)),
    extensions_json TEXT NOT NULL,
    player_count INTEGER NOT NULL DEFAULT 1,
    manifest_json TEXT NOT NULL,
    default_core_id TEXT,
    created_at REAL NOT NULL,
    updated_at REAL NOT NULL
);

CREATE TABLE artwork (
    id TEXT PRIMARY KEY,
    relative_path TEXT NOT NULL UNIQUE,
    source_url TEXT,
    format TEXT,
    width REAL,
    height REAL,
    checksum TEXT,
    created_at REAL NOT NULL
);

CREATE TABLE games (
    id TEXT PRIMARY KEY,
    system_id TEXT NOT NULL REFERENCES systems(id) ON DELETE RESTRICT,
    name TEXT NOT NULL COLLATE NOCASE,
    title TEXT COLLATE NOCASE,
    game_description TEXT,
    rating INTEGER NOT NULL DEFAULT 0 CHECK (rating BETWEEN 0 AND 5),
    status INTEGER NOT NULL DEFAULT 0,
    import_date REAL NOT NULL,
    last_info_sync REAL,
    artwork_id TEXT REFERENCES artwork(id) ON DELETE SET NULL,
    openvgdb_release_id INTEGER
);
CREATE INDEX games_system_title_idx ON games(system_id, title COLLATE NOCASE, name COLLATE NOCASE);
CREATE INDEX games_import_date_idx ON games(import_date DESC);

CREATE TABLE roms (
    id TEXT PRIMARY KEY,
    game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,
    file_path TEXT NOT NULL UNIQUE,
    source_path TEXT,
    file_name TEXT NOT NULL,
    file_size INTEGER NOT NULL,
    md5 TEXT NOT NULL COLLATE NOCASE,
    crc32 TEXT NOT NULL COLLATE NOCASE,
    header TEXT,
    serial TEXT,
    archive_file_index INTEGER,
    favorite INTEGER NOT NULL DEFAULT 0 CHECK (favorite IN (0, 1)),
    last_played REAL,
    play_count INTEGER NOT NULL DEFAULT 0,
    play_time REAL NOT NULL DEFAULT 0
);
CREATE UNIQUE INDEX roms_content_idx ON roms(md5 COLLATE NOCASE, file_size);
CREATE INDEX roms_game_idx ON roms(game_id);

CREATE TABLE collections (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL COLLATE NOCASE,
    kind TEXT NOT NULL CHECK (kind IN ('regular', 'smart', 'folder')),
    folder_id TEXT REFERENCES collections(id) ON DELETE CASCADE,
    smart_query TEXT,
    sort_order INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX collections_folder_idx ON collections(folder_id, sort_order, name COLLATE NOCASE);

CREATE TABLE collection_games (
    collection_id TEXT NOT NULL REFERENCES collections(id) ON DELETE CASCADE,
    game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,
    sort_order INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (collection_id, game_id)
);

CREATE TABLE save_states (
    id TEXT PRIMARY KEY,
    rom_id TEXT NOT NULL REFERENCES roms(id) ON DELETE CASCADE,
    core_identifier TEXT NOT NULL,
    core_version TEXT,
    file_path TEXT NOT NULL UNIQUE,
    name TEXT,
    timestamp REAL NOT NULL,
    user_description TEXT,
    preview_path TEXT
);
CREATE INDEX save_states_rom_time_idx ON save_states(rom_id, timestamp DESC);

CREATE TABLE screenshots (
    id TEXT PRIMARY KEY,
    rom_id TEXT REFERENCES roms(id) ON DELETE SET NULL,
    file_path TEXT NOT NULL UNIQUE,
    name TEXT,
    timestamp REAL NOT NULL,
    user_description TEXT
);
CREATE INDEX screenshots_rom_time_idx ON screenshots(rom_id, timestamp DESC);

CREATE TABLE genres (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL UNIQUE COLLATE NOCASE
);
CREATE TABLE game_genres (
    game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,
    genre_id TEXT NOT NULL REFERENCES genres(id) ON DELETE CASCADE,
    PRIMARY KEY (game_id, genre_id)
);

CREATE TABLE contributors (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL COLLATE NOCASE,
    is_company INTEGER NOT NULL DEFAULT 0 CHECK (is_company IN (0, 1))
);
CREATE TABLE credits (
    id TEXT PRIMARY KEY,
    game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,
    contributor_id TEXT NOT NULL REFERENCES contributors(id) ON DELETE CASCADE,
    job TEXT
);

CREATE TABLE import_queue (
    id TEXT PRIMARY KEY,
    source_path TEXT NOT NULL,
    collection_id TEXT REFERENCES collections(id) ON DELETE SET NULL,
    state TEXT NOT NULL,
    progress REAL NOT NULL DEFAULT 0,
    error_message TEXT,
    created_at REAL NOT NULL,
    updated_at REAL NOT NULL
);
CREATE INDEX import_queue_state_idx ON import_queue(state, created_at);
