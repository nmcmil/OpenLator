// SPDX-License-Identifier: BSD-3-Clause
//! Stream the recovered Foundation JSON export shape from one read snapshot.
use crate::{Result, invalid, repository::Library, storage::AtomicFile};
use rusqlite::Row;
use serde::{
    Serialize, Serializer,
    ser::{Error as _, SerializeMap, SerializeSeq},
};
use serde_json::{Value, json};
use std::{
    io::{BufWriter, Write},
    path::Path,
};

pub fn library(library: &Library, destination: &Path) -> Result<()> {
    let transaction = library.connection.unchecked_transaction()?;
    let mut output = AtomicFile::new(destination)?;
    {
        let mut buffer = BufWriter::with_capacity(128 * 1024, output.writer());
        serde_json::to_writer_pretty(
            &mut buffer,
            &Snapshot {
                library,
                exported_at: iso_date(crate::now())?,
            },
        )?;
        buffer.flush()?;
    }
    transaction.commit()?;
    output.publish()
}
struct Snapshot<'a> {
    library: &'a Library,
    exported_at: String,
}
impl Serialize for Snapshot<'_> {
    fn serialize<S: Serializer>(&self, serializer: S) -> std::result::Result<S::Ok, S::Error> {
        let mut map = serializer.serialize_map(Some(3))?;
        map.serialize_entry("collections", &Collections(self.library))?;
        map.serialize_entry("exportedAt", &self.exported_at)?;
        map.serialize_entry("games", &Games(self.library))?;
        map.end()
    }
}
struct Collections<'a>(&'a Library);
impl Serialize for Collections<'_> {
    fn serialize<S: Serializer>(&self, serializer: S) -> std::result::Result<S::Ok, S::Error> {
        let mut statement = self
            .0
            .connection
            .prepare("SELECT * FROM collections ORDER BY name COLLATE NOCASE,id")
            .map_err(S::Error::custom)?;
        let mut rows = statement.query([]).map_err(S::Error::custom)?;
        let mut sequence = serializer.serialize_seq(None)?;
        while let Some(row) = rows.next().map_err(S::Error::custom)? {
            let record = (|| -> Result<Value> {
                Ok(non_null(json!({
                    "id":row.get::<_,String>("id")?,"name":row.get::<_,String>("name")?,"kind":row.get::<_,String>("kind")?,
                    "folderID":row.get::<_,Option<String>>("folder_id")?,"smartQuery":row.get::<_,Option<String>>("smart_query")?,
                })))
            })();
            sequence.serialize_element(&record.map_err(S::Error::custom)?)?;
        }
        sequence.end()
    }
}
struct Games<'a>(&'a Library);
impl Serialize for Games<'_> {
    fn serialize<S: Serializer>(&self, serializer: S) -> std::result::Result<S::Ok, S::Error> {
        // The first ROM matches the existing repository contract. One joined
        // cursor avoids per-game queries and whole-library allocations.
        let mut statement=self.0.connection.prepare("SELECT g.*,a.relative_path AS artwork_path,
            r.id AS r_id,r.file_path AS r_path,r.source_path AS r_source,r.file_name AS r_name,r.file_size AS r_size,
            r.md5 AS r_md5,r.crc32 AS r_crc32,r.header AS r_header,r.serial AS r_serial,r.archive_file_index AS r_archive,
            r.favorite AS r_favorite,r.last_played AS r_played,r.play_count AS r_count,r.play_time AS r_time
            FROM games g LEFT JOIN artwork a ON a.id=g.artwork_id
            LEFT JOIN roms r ON r.rowid=(SELECT rowid FROM roms WHERE game_id=g.id ORDER BY rowid LIMIT 1)
            ORDER BY COALESCE(NULLIF(g.title,''),g.name) COLLATE NOCASE,g.id").map_err(S::Error::custom)?;
        let mut rows = statement.query([]).map_err(S::Error::custom)?;
        let mut sequence = serializer.serialize_seq(None)?;
        while let Some(row) = rows.next().map_err(S::Error::custom)? {
            sequence.serialize_element(&game_record(row).map_err(S::Error::custom)?)?;
        }
        sequence.end()
    }
}
fn game_record(row: &Row<'_>) -> Result<Value> {
    let id: String = row.get("id")?;
    let game = non_null(json!({
        "id":id,"systemID":row.get::<_,String>("system_id")?,"name":row.get::<_,String>("name")?,
        "title":row.get::<_,Option<String>>("title")?,"gameDescription":row.get::<_,Option<String>>("game_description")?,
        "rating":row.get::<_,u32>("rating")?,"status":row.get::<_,i32>("status")?,"importDate":iso_date(row.get("import_date")?)?,
        "lastInfoSync":row.get::<_,Option<f64>>("last_info_sync")?.map(iso_date).transpose()?,
        "artworkID":row.get::<_,Option<String>>("artwork_id")?,"artworkPath":row.get::<_,Option<String>>("artwork_path")?,
    }));
    let mut record = json!({"game":game});
    if let Some(rom_id) = row.get::<_, Option<String>>("r_id")? {
        let play_time: f64 = row.get("r_time")?;
        if !play_time.is_finite() {
            return Err(invalid("Library contains an invalid play time."));
        }
        record["rom"] = non_null(json!({
            "id":rom_id,"gameID":id,"fileURL":file_url(Path::new(&row.get::<_,String>("r_path")?))?,
            "sourceURL":row.get::<_,Option<String>>("r_source")?.map(|p|file_url(Path::new(&p))).transpose()?,
            "fileName":row.get::<_,String>("r_name")?,"fileSize":row.get::<_,u64>("r_size")?,"md5":row.get::<_,String>("r_md5")?,"crc32":row.get::<_,String>("r_crc32")?,
            "header":row.get::<_,Option<String>>("r_header")?,"serial":row.get::<_,Option<String>>("r_serial")?,"archiveFileIndex":row.get::<_,Option<u32>>("r_archive")?,
            "favorite":row.get::<_,bool>("r_favorite")?,"lastPlayed":row.get::<_,Option<f64>>("r_played")?.map(iso_date).transpose()?,
            "playCount":row.get::<_,u64>("r_count")?,"playTime":play_time,
        }));
    }
    Ok(record)
}
fn non_null(mut value: Value) -> Value {
    if let Value::Object(map) = &mut value {
        map.retain(|_, v| !v.is_null());
    }
    value
}
fn iso_date(epoch: f64) -> Result<String> {
    if !epoch.is_finite() {
        return Err(invalid("Library contains an invalid timestamp."));
    }
    let date = chrono::DateTime::from_timestamp(epoch.floor() as i64, 0)
        .ok_or_else(|| invalid("Library timestamp is out of range."))?;
    Ok(date.to_rfc3339_opts(chrono::SecondsFormat::Secs, true))
}
fn file_url(path: &Path) -> Result<String> {
    use std::{fmt::Write, os::unix::ffi::OsStrExt};
    if !path.is_absolute() {
        return Err(invalid("Library contains a relative file path."));
    }
    let mut url = String::from("file://");
    for byte in path.as_os_str().as_bytes() {
        if byte.is_ascii_alphanumeric() || b"/-._~".contains(byte) {
            url.push(char::from(*byte));
        } else {
            write!(&mut url, "%{byte:02X}")?;
        }
    }
    Ok(url)
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn export_keeps_foundation_field_names_iso_dates_and_file_urls() {
        let (temp, mut database, game, mut rom) = crate::repository::tests::fixture();
        rom.file_path = temp.0.join("a game#.gba");
        rom.last_played = Some(0.0);
        database.insert_game(&game, &rom, None).unwrap();
        let destination = temp.0.join("export.json");
        library(&database, &destination).unwrap();
        let value: Value = serde_json::from_slice(&std::fs::read(destination).unwrap()).unwrap();
        assert!(value["exportedAt"].as_str().unwrap().ends_with('Z'));
        assert_eq!(value["games"][0]["game"]["systemID"], game.system_id);
        assert!(
            value["games"][0]["game"]["importDate"]
                .as_str()
                .unwrap()
                .ends_with('Z')
        );
        assert_eq!(
            value["games"][0]["rom"]["lastPlayed"],
            "1970-01-01T00:00:00Z"
        );
        assert!(
            value["games"][0]["rom"]["fileURL"]
                .as_str()
                .unwrap()
                .ends_with("/a%20game%23.gba")
        );
        assert!(value["games"][0]["game"].get("title").is_none());
    }
    #[test]
    fn failed_export_preserves_previous_file() {
        let (temp, mut database, game, rom) = crate::repository::tests::fixture();
        database.insert_game(&game, &rom, None).unwrap();
        database
            .connection
            .execute("UPDATE games SET import_date=?", [f64::INFINITY])
            .unwrap();
        let destination = temp.0.join("export.json");
        std::fs::write(&destination, b"existing export").unwrap();
        assert!(library(&database, &destination).is_err());
        assert_eq!(std::fs::read(&destination).unwrap(), b"existing export");
        assert_eq!(
            std::fs::read_dir(&temp.0)
                .unwrap()
                .filter_map(|e| e.ok())
                .filter(|e| e.file_name().to_string_lossy().ends_with(".tmp"))
                .count(),
            0
        );
    }
}
