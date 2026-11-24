// SPDX-License-Identifier: BSD-3-Clause
//! Persist discovery atomically, then process one claimed job per worker turn.
//! Browsing uses another WAL connection; neither discovery nor hashing runs GTK.
use crate::{
    Result,
    cancellation::Cancellation,
    domain::SystemDefinition,
    importer::{Importer, Outcome, StoragePolicy},
    invalid,
    paths::Paths,
    repository::{ImportJob, Library},
};
use std::{collections::BTreeSet, path::Path};
const MAX_ENTRIES: usize = 1_000_000;
const MAX_GAMES: u64 = 100_000;
const MAX_DEPTH: usize = 64;
pub struct Progress {
    pub job: Option<String>,
    pub game: Option<String>,
    /// Display title and system of a newly imported game, so the app can say where it went.
    pub placed: Option<(String, String)>,
    pub duplicate: bool,
    pub remaining: u64,
    pub issue: Option<String>,
}
pub fn pending(library: &Library) -> Result<u64> {
    Ok(library.connection.query_row(
        "SELECT COUNT(*) FROM import_queue WHERE state='queued'",
        [],
        |row| row.get(0),
    )?)
}
pub fn enqueue(
    library: &Library,
    path: &Path,
    system: Option<&str>,
    collection: Option<&str>,
    cancel: &Cancellation,
) -> Result<u64> {
    enqueue_paths(library, &[path.to_owned()], system, collection, cancel)
}
pub fn enqueue_paths(
    library: &Library,
    paths: &[std::path::PathBuf],
    system: Option<&str>,
    collection: Option<&str>,
    cancel: &Cancellation,
) -> Result<u64> {
    if paths.is_empty() || paths.len() > 4096 {
        return Err(invalid("Select a folder to import more than 4096 files."));
    }
    cancel.check()?;
    let systems = library.systems(true)?;
    let supported = extensions(&systems);
    let transaction = library.connection.unchecked_transaction()?;
    let mut queued = 0u64;
    let mut add = |path: &Path| -> Result<()> {
        cancel.check()?;
        if !path
            .extension()
            .and_then(|value| value.to_str())
            .is_some_and(|value| supported.contains(&value.to_lowercase()))
        {
            return Ok(());
        }
        if queued >= MAX_GAMES {
            return Err(invalid(
                "Folder contains more than 100,000 game files. Select a smaller folder.",
            ));
        }
        library.enqueue(&ImportJob::new(
            path.to_owned(),
            system.map(str::to_owned),
            collection.map(str::to_owned),
        ))?;
        queued += 1;
        Ok(())
    };
    for path in paths {
        cancel.check()?;
        let root = path.canonicalize()?;
        if root.is_file() {
            add(&root)?;
        } else if root.is_dir() {
            let mut directories = vec![std::fs::read_dir(&root)?];
            let mut visited = 0;
            while let Some(directory) = directories.last_mut() {
                cancel.check()?;
                let Some(entry) = directory.next() else {
                    directories.pop();
                    continue;
                };
                visited += 1;
                if visited > MAX_ENTRIES {
                    return Err(invalid(
                        "Folder discovery limit reached. Select a smaller folder.",
                    ));
                }
                let entry = entry?;
                let kind = entry.file_type()?;
                if kind.is_symlink() {
                    continue;
                }
                if kind.is_file() {
                    add(&entry.path())?;
                } else if kind.is_dir() {
                    if directories.len() >= MAX_DEPTH {
                        return Err(invalid("Game folder nesting exceeds 64 levels."));
                    }
                    directories.push(std::fs::read_dir(entry.path())?);
                }
            }
        } else {
            return Err(invalid("Choose a regular game file or folder."));
        }
    }
    if queued == 0 {
        return Err(invalid("No supported game files were found."));
    }
    cancel.check()?;
    transaction.commit()?;
    Ok(queued)
}
fn extensions(systems: &[SystemDefinition]) -> BTreeSet<String> {
    systems
        .iter()
        .flat_map(|system| {
            system
                .supported_extensions
                .iter()
                .map(|extension| extension.to_lowercase())
        })
        .chain(
            ["zip", "7z", "tar", "gz", "bz2", "xz"]
                .into_iter()
                .map(str::to_owned),
        )
        .collect()
}
pub fn run_next(
    library: &mut Library,
    paths: &Paths,
    policy: StoragePolicy,
    cancel: &Cancellation,
) -> Result<Progress> {
    cancel.check()?;
    let Some(job) = library.next_import()? else {
        return Ok(Progress {
            job: None,
            game: None,
            placed: None,
            duplicate: false,
            remaining: 0,
            issue: None,
        });
    };
    let result = Importer {
        library,
        paths,
        policy,
    }
    .import_cancellable(
        &job.source,
        job.preferred_system.as_deref(),
        job.collection.as_deref(),
        cancel,
    );
    if let Err(error) = cancel.check() {
        // Application shutdown is resumable; retain the original queue row.
        library.update_import(&job.id, "queued", 0.0, None)?;
        return Err(error);
    }
    let mut placed = None;
    let (game, duplicate, issue) = match result {
        Ok(outcome) => {
            library.update_import(&job.id, "completed", 1.0, None)?;
            match outcome {
                Outcome::Imported(game, _) => {
                    placed = Some((game.display_title().to_owned(), game.system_id.clone()));
                    (Some(game.id), false, None)
                }
                Outcome::Duplicate(rom) => (Some(rom.game_id), true, None),
            }
        }
        Err(error) => {
            let message = error.to_string();
            library.update_import(&job.id, "failed", 0.0, Some(&message))?;
            (None, false, Some(message))
        }
    };
    Ok(Progress {
        job: Some(job.id),
        game,
        placed,
        duplicate,
        remaining: pending(library)?,
        issue,
    })
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn shutdown_cancellation_returns_claimed_job_to_persisted_queue() {
        let (temp, mut library, _game, _rom) = crate::repository::tests::fixture();
        let paths = Paths::from_environment(&Default::default(), &temp.0);
        paths.create().unwrap();
        let source = temp.0.join("cancel.gba");
        std::fs::File::create(&source)
            .unwrap()
            .set_len(64 * 1024 * 1024)
            .unwrap();
        let cancel = Cancellation::default();
        enqueue(&library, &source, None, None, &cancel).unwrap();
        let observer_cancel = cancel.clone();
        let directory = paths.roms().join("openemu.system.gba");
        let watched = directory.clone();
        let observer = std::thread::spawn(move || {
            let deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
            while std::time::Instant::now() < deadline {
                if std::fs::read_dir(&watched).is_ok_and(|mut entries| entries.next().is_some()) {
                    observer_cancel.cancel();
                    return;
                }
                std::thread::yield_now();
            }
            panic!("Import never reached staging.");
        });
        let result = run_next(&mut library, &paths, StoragePolicy::Copy, &cancel);
        observer.join().unwrap();
        assert!(result.is_err());
        assert_eq!(pending(&library).unwrap(), 1);
        assert_eq!(library.counts().unwrap().0, 0);
        assert_eq!(library.import_jobs(false).unwrap()[0].state, "queued");
        assert_eq!(std::fs::read_dir(directory).unwrap().count(), 0);
        assert!(source.is_file());
    }
    #[test]
    fn recursive_discovery_skips_symlinks_and_import_failure_does_not_block_next() {
        let (temp, mut library, _game, _rom) = crate::repository::tests::fixture();
        let paths = Paths::from_environment(&Default::default(), &temp.0);
        paths.create().unwrap();
        let folder = temp.0.join("folder");
        std::fs::create_dir_all(folder.join("nested")).unwrap();
        std::fs::write(
            folder.join("nested/good.gba"),
            b"synthetic diagnostic input",
        )
        .unwrap();
        std::fs::write(folder.join("ignored.txt"), b"not a game").unwrap();
        std::os::unix::fs::symlink(&folder, folder.join("loop")).unwrap();
        let missing = ImportJob::new(temp.0.join("missing.gba"), None, None);
        library.enqueue(&missing).unwrap();
        let cancel = Cancellation::default();
        assert_eq!(enqueue(&library, &folder, None, None, &cancel).unwrap(), 1);
        let failed = run_next(&mut library, &paths, StoragePolicy::Copy, &cancel).unwrap();
        assert!(failed.issue.is_some());
        assert_eq!(failed.remaining, 1);
        let success = run_next(&mut library, &paths, StoragePolicy::Copy, &cancel).unwrap();
        assert!(success.issue.is_none() && success.game.is_some());
        assert_eq!(success.remaining, 0);
        assert_eq!(library.counts().unwrap().0, 1);
        assert!(folder.join("nested/good.gba").is_file());
        assert!(
            run_next(&mut library, &paths, StoragePolicy::Copy, &cancel)
                .unwrap()
                .job
                .is_none()
        );
    }
    #[test]
    fn invalid_collection_rolls_back_discovered_queue_and_pre_cancel_keeps_queue_empty() {
        let (temp, library, _game, _rom) = crate::repository::tests::fixture();
        let file = temp.0.join("test.gba");
        std::fs::write(&file, b"diagnostic").unwrap();
        let cancel = Cancellation::default();
        assert!(enqueue(&library, &file, None, Some(&crate::new_id()), &cancel).is_err());
        assert_eq!(pending(&library).unwrap(), 0);
        cancel.cancel();
        assert!(enqueue(&library, &file, None, None, &cancel).is_err());
        assert_eq!(pending(&library).unwrap(), 0);
    }
}
