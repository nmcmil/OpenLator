// SPDX-License-Identifier: BSD-3-Clause
use crate::{Result, invalid, paths::Paths};
use serde::{Deserialize, Serialize};
use std::{collections::BTreeMap, io::Read, path::PathBuf};

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct CoreManifest {
    pub id: String,
    pub display_name: String,
    pub version: String,
    pub abi_version: u32,
    pub library: String,
    #[serde(rename = "supportedSystemIDs")]
    pub supported_systems: Vec<String>,
    pub license: String,
    #[serde(rename = "projectURL")]
    pub project_url: Option<String>,
    /// A distribution engine the bridge loads. The core is not offered where it is
    /// missing, and ranks after self-contained cores.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub requires_engine: Option<RequiredEngine>,
    /// What the core needs of each system's files in bios.json; absent is optional.
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub system_files: BTreeMap<String, crate::domain::SystemFileRule>,
    /// The only bios.json files of a system the core reads; absent means all of them.
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub system_file_names: BTreeMap<String, Vec<String>>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct RequiredEngine {
    /// Absolute default location.
    pub path: String,
    /// Variable the bridge reads to override the location, if any.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub environment: Option<String>,
}

impl RequiredEngine {
    fn installed(&self) -> bool {
        let overridden = self
            .environment
            .as_deref()
            .and_then(std::env::var_os)
            .filter(|value| !value.is_empty());
        let path = overridden.map_or_else(|| PathBuf::from(&self.path), PathBuf::from);
        path.is_absolute() && path.is_file()
    }
}

impl CoreManifest {
    fn validate(&self) -> Result<()> {
        if self.abi_version != 1
            || [&self.id, &self.display_name, &self.version, &self.license]
                .iter()
                .any(|s| s.trim().is_empty())
            || self.supported_systems.is_empty()
            || self.supported_systems.iter().any(|s| s.trim().is_empty())
            || self
                .library
                .split('/')
                .any(|s| s.is_empty() || s == "." || s == "..")
            || self.library.contains('\0')
            || self
                .requires_engine
                .as_ref()
                .is_some_and(|engine| !engine.path.starts_with('/'))
        {
            return Err(invalid("Invalid or incompatible core manifest."));
        }
        Ok(())
    }
}

#[derive(Debug, Clone)]
pub struct InstalledCore {
    pub manifest: CoreManifest,
    pub bundle: PathBuf,
}
impl InstalledCore {
    pub fn system_file_rule(&self, system: &str) -> crate::domain::SystemFileRule {
        self.manifest
            .system_files
            .get(system)
            .copied()
            .unwrap_or_default()
    }
    /// Whether the core reads `file_name` for `system` (FreeIntv: not the ECS ROM).
    pub fn uses_system_file(&self, system: &str, file_name: &str) -> bool {
        self.manifest
            .system_file_names
            .get(system)
            .is_none_or(|names| names.iter().any(|name| name == file_name))
    }
    /// A free stand-in for `file_name` the bundle ships (system/<file>), used until the
    /// person installs the real file.
    pub fn ships_system_file(&self, file_name: &str) -> bool {
        !file_name.contains('/') && self.bundle.join("system").join(file_name).is_file()
    }
    pub fn library_path(&self) -> Result<PathBuf> {
        self.manifest.validate()?;
        let bundle = self.bundle.canonicalize()?;
        let path = bundle.join(&self.manifest.library).canonicalize()?;
        if !path.starts_with(&bundle) {
            return Err(invalid("The core library escapes its bundle."));
        }
        Ok(path)
    }
}

pub fn scan(paths: &Paths) -> Result<Vec<InstalledCore>> {
    let mut found = BTreeMap::new();
    for directory in paths.core_directories() {
        if !directory.try_exists()? {
            continue;
        }
        let mut bundles = std::fs::read_dir(directory)?.collect::<std::io::Result<Vec<_>>>()?;
        bundles.sort_by_key(|entry| entry.file_name());
        for bundle in bundles {
            if bundle.file_name().to_string_lossy().starts_with('.') {
                continue;
            }
            let manifest_path = bundle.path().join("core.json");
            let parsed = (|| -> Result<CoreManifest> {
                let file = std::fs::File::open(&manifest_path)?;
                let size = file.metadata()?.len();
                if size == 0 || size > 64 * 1024 {
                    return Err(invalid("Invalid core manifest size."));
                }
                let mut bytes = Vec::new();
                file.take(64 * 1024 + 1).read_to_end(&mut bytes)?;
                if bytes.len() > 64 * 1024 {
                    return Err(invalid("Invalid core manifest size."));
                }
                let manifest: CoreManifest = serde_json::from_slice(&bytes)?;
                manifest.validate()?;
                Ok(manifest)
            })();
            let parsed = parsed.ok().filter(|manifest| {
                manifest
                    .requires_engine
                    .as_ref()
                    .is_none_or(RequiredEngine::installed)
            });
            if let Some(manifest) = parsed {
                // User data comes first; later distro copies never replace it.
                found.entry(manifest.id.clone()).or_insert(InstalledCore {
                    manifest,
                    bundle: bundle.path(),
                });
            }
        }
    }
    let mut cores: Vec<_> = found.into_values().collect();
    // Self-contained cores first: one that depends on a distribution engine only
    // plays what it was chosen for (a saved session it made) or what nothing else plays.
    cores.sort_by(|a, b| {
        a.manifest
            .requires_engine
            .is_some()
            .cmp(&b.manifest.requires_engine.is_some())
            .then_with(|| {
                a.manifest
                    .display_name
                    .to_lowercase()
                    .cmp(&b.manifest.display_name.to_lowercase())
            })
    });
    Ok(cores)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn write_bundle(path: &std::path::Path, id: &str, name: &str) {
        std::fs::create_dir_all(path).unwrap();
        let manifest = CoreManifest {
            id: id.into(),
            display_name: name.into(),
            version: "1.0".into(),
            abi_version: 1,
            library: "core.so".into(),
            supported_systems: vec!["test.system".into()],
            license: "BSD-3-Clause".into(),
            project_url: None,
            requires_engine: None,
            system_files: BTreeMap::new(),
            system_file_names: BTreeMap::new(),
        };
        std::fs::write(
            path.join("core.json"),
            serde_json::to_vec(&manifest).unwrap(),
        )
        .unwrap();
    }
    #[test]
    fn registry_uses_user_precedence_and_skips_broken_bundles() {
        let temp = crate::TestDirectory::new();
        let paths = Paths {
            data: temp.0.join("user/openlator"),
            config: temp.0.join("config"),
            cache: temp.0.join("cache"),
            system_data: vec![temp.0.join("system")],
        };
        write_bundle(
            &paths.core_directories()[0].join("user"),
            "test.core",
            "User core",
        );
        write_bundle(
            &paths.core_directories()[1].join("distro"),
            "test.core",
            "Distro core",
        );
        let broken = paths.core_directories()[0].join("broken");
        std::fs::create_dir_all(&broken).unwrap();
        std::fs::write(broken.join("core.json"), b"not json").unwrap();
        let found = scan(&paths).unwrap();
        assert_eq!(found.len(), 1);
        assert_eq!(found[0].manifest.display_name, "User core");
    }
    #[test]
    fn engine_bridges_need_their_files_and_rank_after_self_contained_cores() {
        let temp = crate::TestDirectory::new();
        let paths = Paths {
            data: temp.0.join("user/openlator"),
            config: temp.0.join("config"),
            cache: temp.0.join("cache"),
            system_data: vec![],
        };
        let cores = paths.core_directories()[0].clone();
        let engine = temp.0.join("engine.so");
        std::fs::write(&engine, b"synthetic").unwrap();
        for (directory, id, name, requires) in [
            (
                "bridge",
                "bridge.core",
                "A bridge",
                engine.to_string_lossy().into_owned(),
            ),
            (
                "missing",
                "missing.core",
                "A missing",
                "/nonexistent/engine.so".into(),
            ),
        ] {
            write_bundle(&cores.join(directory), id, name);
            let path = cores.join(directory).join("core.json");
            let mut manifest: CoreManifest =
                serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
            manifest.requires_engine = Some(RequiredEngine {
                path: requires,
                environment: None,
            });
            std::fs::write(&path, serde_json::to_vec(&manifest).unwrap()).unwrap();
        }
        write_bundle(&cores.join("bundled"), "bundled.core", "Z bundled");
        let found: Vec<_> = scan(&paths)
            .unwrap()
            .into_iter()
            .map(|core| core.manifest.id)
            .collect();
        assert_eq!(found, ["bundled.core", "bridge.core"]);
    }
    #[test]
    fn rejects_absolute_parent_and_symlink_library_escapes() {
        let temp = crate::TestDirectory::new();
        write_bundle(&temp.0.join("bundle"), "test.core", "Core");
        let mut manifest: CoreManifest =
            serde_json::from_slice(&std::fs::read(temp.0.join("bundle/core.json")).unwrap())
                .unwrap();
        for path in [
            "/outside.so",
            "../outside.so",
            "nested/../outside.so",
            "./core.so",
            "",
        ] {
            manifest.library = path.into();
            assert!(manifest.validate().is_err());
        }
        #[cfg(unix)]
        {
            std::fs::write(temp.0.join("outside.so"), b"synthetic").unwrap();
            std::os::unix::fs::symlink(temp.0.join("outside.so"), temp.0.join("bundle/link.so"))
                .unwrap();
            manifest.library = "link.so".into();
            assert!(
                InstalledCore {
                    manifest,
                    bundle: temp.0.join("bundle")
                }
                .library_path()
                .is_err()
            );
        }
    }
}
