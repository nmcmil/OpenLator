// SPDX-License-Identifier: BSD-3-Clause
use crate::{Result, invalid};
use md5::{Digest, Md5};
use std::{
    fs::File,
    io::{Read, Seek, SeekFrom},
    path::Path,
};

#[derive(Debug, Clone, PartialEq)]
pub struct Fingerprint {
    pub md5: String,
    pub crc32: String,
    pub file_size: u64,
}

pub fn fingerprint(path: &Path, md5_offset: u64) -> Result<Fingerprint> {
    fingerprint_cancellable(
        path,
        md5_offset,
        &crate::cancellation::Cancellation::default(),
    )
}

pub fn fingerprint_cancellable(
    path: &Path,
    md5_offset: u64,
    cancellation: &crate::cancellation::Cancellation,
) -> Result<Fingerprint> {
    cancellation.check()?;
    let mut file = File::open(path)?;
    if !file.metadata()?.is_file() {
        return Err(invalid("Choose a regular file."));
    }
    let mut md5 = Md5::new();
    let mut crc = crc32fast::Hasher::new();
    let mut buffer = vec![0u8; 256 * 1024];
    let mut offset = 0u64;
    loop {
        cancellation.check()?;
        let count = file.read(&mut buffer)?;
        if count == 0 {
            break;
        }
        crc.update(&buffer[..count]);
        let end = offset
            .checked_add(count as u64)
            .ok_or_else(|| invalid("File is too large."))?;
        if end > md5_offset {
            let start = md5_offset.saturating_sub(offset) as usize;
            md5.update(&buffer[start..count]);
        }
        offset = end;
    }
    Ok(Fingerprint {
        md5: format!("{:X}", md5.finalize()),
        crc32: format!("{:08X}", crc.finalize()),
        file_size: offset,
    })
}

#[derive(Debug, Clone, Default)]
pub struct Inspection {
    pub md5_offset: u64,
    pub header: Option<String>,
    pub serial: Option<String>,
}

pub fn inspect(path: &Path, system: &str) -> Result<Inspection> {
    let mut file = File::open(path)?;
    let metadata = file.metadata()?;
    if !metadata.is_file() {
        return Err(invalid("Choose a regular file."));
    }
    let mut result = Inspection::default();
    match system {
        "openemu.system.gba" => {
            file.seek(SeekFrom::Start(0xac))?;
            let mut serial = [0u8; 4];
            if file.read(&mut serial)? == 4 && serial.is_ascii() && !serial.contains(&0) {
                let value = String::from_utf8_lossy(&serial).trim().to_string();
                if !value.is_empty() {
                    result.serial = Some(value);
                }
            }
        }
        "openemu.system.nes" => {
            let mut signature = [0u8; 4];
            if file.read(&mut signature)? == 4 && signature == *b"NES\x1a" {
                result.md5_offset = 16;
            }
        }
        "openemu.system.snes" if metadata.len() > 512 && metadata.len() % 1024 == 512 => {
            result.md5_offset = 512
        }
        _ => {}
    }
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn streaming_hashes_match_published_vectors() {
        let temp = crate::TestDirectory::new();
        let path = temp.0.join("abc.bin");
        std::fs::write(&path, b"abc").unwrap();
        assert_eq!(
            fingerprint(&path, 0).unwrap(),
            Fingerprint {
                md5: "900150983CD24FB0D6963F7D28E17F72".into(),
                crc32: "352441C2".into(),
                file_size: 3
            }
        );
    }
    #[test]
    fn snes_copier_header_is_excluded_only_from_metadata_md5() {
        let temp = crate::TestDirectory::new();
        let raw = temp.0.join("raw.sfc");
        let headered = temp.0.join("header.smc");
        let body = vec![42u8; 1024];
        let mut with_header = vec![0; 512];
        with_header.extend_from_slice(&body);
        std::fs::write(&raw, &body).unwrap();
        std::fs::write(&headered, with_header).unwrap();
        let offset = inspect(&headered, "openemu.system.snes")
            .unwrap()
            .md5_offset;
        assert_eq!(offset, 512);
        let plain = fingerprint(&raw, 0).unwrap();
        let wrapped = fingerprint(&headered, offset).unwrap();
        assert_eq!(plain.md5, wrapped.md5);
        assert_ne!(plain.crc32, wrapped.crc32);
        assert_eq!(wrapped.file_size, 1536);
    }
    #[test]
    fn nes_header_and_gba_serial_inspection_match_existing_rules() {
        let temp = crate::TestDirectory::new();
        let nes = temp.0.join("test.nes");
        let gba = temp.0.join("test.gba");
        std::fs::write(&nes, b"NES\x1a...........").unwrap();
        assert_eq!(inspect(&nes, "openemu.system.nes").unwrap().md5_offset, 16);
        let mut bytes = vec![0; 256];
        bytes[0xac..0xb0].copy_from_slice(b"TEST");
        std::fs::write(&gba, bytes).unwrap();
        assert_eq!(
            inspect(&gba, "openemu.system.gba")
                .unwrap()
                .serial
                .as_deref(),
            Some("TEST")
        );
    }
}
