// SPDX-License-Identifier: BSD-3-Clause
//! Worker-confined SQLite and filesystem operations. Admission counts queued
//! requests AND unread replies, so a stopped UI cannot accumulate results.
//! A controller can create a second owner lazily for imports; WAL then keeps
//! browsing independent of long game-file copy/hash work.
use crate::{
    Result,
    cancellation::Cancellation,
    core_registry::{self, InstalledCore},
    domain::{BiosRequirement, Collection, Game, Rom, SaveState, SystemDefinition},
    importer::StoragePolicy,
    invalid,
    paths::Paths,
    repair::Found,
    repository::{Filter, GameSummary, Library},
    state,
};

use std::{
    collections::BTreeMap,
    path::PathBuf,
    sync::{
        Arc, Mutex,
        atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering},
        mpsc,
    },
    thread::{self, JoinHandle},
};
const LIMIT: usize = 32;

#[cfg(feature = "native-ui")]
pub struct SaveJob {
    pub rom: Rom,
    pub core: String,
    pub version: Option<String>,
    pub bytes: Vec<u8>,
    pub name: Option<String>,
    pub preview: Option<crate::native::Capture>,
    /// Fills the game's quick save slot (the one it replaces becomes the previous).
    pub quick: bool,
}
pub enum Request {
    #[cfg(feature = "native-ui")]
    Artwork(String),
    #[cfg(feature = "native-ui")]
    NextArtwork(String),
    QueueImports {
        paths: Vec<PathBuf>,
        system: Option<String>,
        collection: Option<String>,
    },
    RunNextImport {
        policy: StoragePolicy,
    },
    /// Put game files back that are in the games folder but not in the library.
    FindGames,
    #[cfg(feature = "native-ui")]
    SaveState(Box<SaveJob>),
    LoadState {
        id: String,
        rom: String,
        core: String,
    },
    #[cfg(feature = "native-ui")]
    Screenshot {
        rom: Option<String>,
        capture: Box<crate::native::Capture>,
    },
    SetPreference {
        kind: i32,
        value: bool,
    },
    /// An unknown controller (SDL GUID) was offered "Set Up Buttons".
    ControllerOffered(String),
    Bind {
        system: String,
        player: u32,
        device: String,
        control: String,
        input: crate::input::PhysicalInput,
    },
    ResetBindings {
        system: String,
        player: u32,
        device: String,
    },
    Refresh {
        generation: u64,
        filter: Filter,
        offset: u64,
        limit: u32,
    },
    SavedSessions {
        offset: u64,
        limit: u32,
    },
    /// A page of the Screenshots view. The first page also reconciles the records
    /// with the Screenshots folder.
    Screenshots {
        offset: u64,
        limit: u32,
    },
    NewCollection(String),
    ToggleFavorite(String),
    Rating {
        game: String,
        rating: u32,
    },
    Remove(String),
    Organize,
    Export(PathBuf),
    PreparePlay(String),
    /// Play with a chosen core (the alternative a prompt offers).
    PreparePlayWith {
        game: String,
        core: String,
    },
    PrepareSaved(String),
    /// Undo the last quick save of this game file: put the one it replaced back.
    SwapQuick(String),
    /// Copy a disc track the person located next to the game's sheet, under `name`.
    PlaceTrack {
        rom: String,
        name: String,
        path: PathBuf,
    },
    /// The game file moved: use `path` if it is the same file (size and checksum).
    LocateRom {
        rom: String,
        path: PathBuf,
    },
    RecordPlay(String),
    AddPlayTime {
        rom: String,
        seconds: f64,
    },
    /// `id` is one requirement id, or several separated by newlines: the file is
    /// installed as whichever it matches by checksum.
    InstallBios {
        id: String,
        path: PathBuf,
    },
}
impl Request {
    fn reserve_large(&self, busy: &Arc<AtomicBool>) -> Result<Option<LargePermit>> {
        let large = match self {
            Self::LoadState { .. } => true,
            #[cfg(feature = "native-ui")]
            Self::Artwork(_) => true,
            #[cfg(feature = "native-ui")]
            Self::SaveState(job) => {
                if job.bytes.len() > 256 * 1024 * 1024
                    || job
                        .preview
                        .as_ref()
                        .is_some_and(|image| image.pixels.len() > 64 * 1024 * 1024)
                {
                    return Err(invalid("Save-state payload is too large."));
                }
                true
            }
            #[cfg(feature = "native-ui")]
            Self::Screenshot { capture, .. } => {
                if capture.pixels.len() > 64 * 1024 * 1024 {
                    return Err(invalid("Screenshot is too large."));
                }
                true
            }
            _ => false,
        };
        if !large {
            return Ok(None);
        }
        busy.compare_exchange(false, true, Ordering::AcqRel, Ordering::Acquire)
            .map_err(|_| invalid("A save, load or screenshot is already pending."))?;
        Ok(Some(LargePermit(busy.clone())))
    }
}
struct LargePermit(Arc<AtomicBool>);
impl Drop for LargePermit {
    fn drop(&mut self) {
        self.0.store(false, Ordering::Release);
    }
}
pub struct Inventory {
    pub systems: Vec<SystemDefinition>,
    pub cores: Vec<InstalledCore>,
    pub settings: Settings,
    pub pending_imports: u64,
    /// Saves that were put back before this reply.
    pub found: Found,
    /// The games folder has files that may be lost games (`Request::FindGames`).
    pub loose: bool,
    pub assets: BTreeMap<String, crate::assets::SystemAssets>,
}
pub struct BiosEntry {
    pub requirement: BiosRequirement,
    pub status: state::BiosStatus,
}
pub struct Settings {
    pub preferences: crate::preferences::Preferences,
    pub bindings: Vec<crate::input::Binding>,
    pub bios: Vec<BiosEntry>,
    pub issues: Vec<String>,
}
fn bios_inventory(paths: &Paths, cancel: &Cancellation) -> Result<Vec<BiosEntry>> {
    BiosRequirement::bundled()?
        .into_iter()
        .map(|requirement| {
            let status = state::bios_status_cancellable(paths, &requirement, cancel)
                .unwrap_or_else(|error| state::BiosStatus::Invalid(error.to_string()));
            cancel.check()?;
            Ok(BiosEntry {
                requirement,
                status,
            })
        })
        .collect()
}
fn settings(paths: &Paths, cancel: &Cancellation) -> Result<Settings> {
    let mut issues = Vec::new();
    let preferences = match crate::preferences::Store::load(&paths.config.join("preferences.json"))
    {
        Ok(store) => store.snapshot().clone(),
        Err(error) => {
            issues.push(format!("Preferences: {error}"));
            Default::default()
        }
    };
    let bindings = match crate::input::load(&paths.config.join("input-bindings.json")) {
        Ok(bindings) => bindings,
        Err(error) => {
            issues.push(format!("Input bindings: {error}"));
            Vec::new()
        }
    };
    let bios = bios_inventory(paths, cancel)?;
    Ok(Settings {
        preferences,
        bindings,
        bios,
        issues,
    })
}
pub struct Snapshot {
    pub generation: u64,
    pub offset: u64,
    pub total: u64,
    pub games: Vec<GameSummary>,
    pub counts: (u64, u64, u64),
    pub system_counts: BTreeMap<String, u32>,
    pub collections: Vec<Collection>,
    pub collection_counts: BTreeMap<String, u32>,
}
pub struct LaunchProblem {
    pub game: Game,
    pub rom: Option<Rom>,
    pub core: Option<InstalledCore>,
    pub problem: crate::launch::Problem,
}
pub struct PreparedGame {
    pub game: Game,
    pub rom: Rom,
    pub core: InstalledCore,
    pub saves: Vec<SaveState>,
    pub slots: BTreeMap<String, crate::repository::Slot>,
    /// When the game last wrote its own save (seconds since the epoch).
    pub hardware_saved: Option<f64>,
}
pub enum Response {
    SavedSessions {
        total: u64,
        rows: Vec<crate::repository::SavedSession>,
    },
    Screenshots {
        total: u64,
        rows: Vec<crate::repository::ScreenshotEntry>,
    },
    Queued(u64),
    ImportProgress(crate::import_queue::Progress),
    Found(Found),
    StateSaved {
        state: SaveState,
        /// It replaced an earlier quick save, which is now the previous one.
        replaced: bool,
    },
    Swapped(bool),
    StateLoaded(Vec<u8>),
    ScreenshotSaved(crate::domain::Screenshot),
    Preferences(crate::preferences::Preferences),
    Bindings(Vec<crate::input::Binding>),
    Bios(Vec<BiosEntry>),
    Ready(Inventory),
    Snapshot(Box<Snapshot>),
    Prepared(Box<PreparedGame>),
    /// The game cannot start yet; the prompt explains why and offers the fix.
    LaunchProblem(Box<LaunchProblem>),
    /// A prompt's fix is in place (track copied, game file found): play again.
    Fixed(String),
    Collection(String),
    #[cfg(feature = "native-ui")]
    ArtworkProgress {
        game: Option<String>,
        issue: Option<String>,
    },
    Complete,
}
pub struct Reply {
    pub id: u64,
    pub result: Result<Response>,
    _large: Option<LargePermit>,
}
struct Envelope {
    id: u64,
    request: Request,
    _large: Option<LargePermit>,
}
pub struct Worker {
    sender: mpsc::SyncSender<Option<Envelope>>,
    replies: mpsc::Receiver<Reply>,
    outstanding: Arc<AtomicUsize>,
    next_id: AtomicU64,
    large_busy: Arc<AtomicBool>,
    cancellation: Cancellation,
    interrupt: Arc<Mutex<Option<rusqlite::InterruptHandle>>>,
    thread: Option<JoinHandle<()>>,
}
impl Worker {
    pub fn spawn(paths: Paths, wake: impl Fn() + Send + 'static) -> Result<Self> {
        Self::spawn_with_recovery(paths, wake, true, "openemu-library")
    }
    /// Start after the primary owner is ready. Never reset live import jobs
    /// when another connection is already copying a game into this profile.
    pub fn spawn_importer(paths: Paths, wake: impl Fn() + Send + 'static) -> Result<Self> {
        Self::spawn_with_recovery(paths, wake, false, "openemu-import")
    }
    pub fn spawn_artwork(paths: Paths, wake: impl Fn() + Send + 'static) -> Result<Self> {
        Self::spawn_with_recovery(paths, wake, false, "openemu-artwork")
    }
    fn spawn_with_recovery(
        paths: Paths,
        wake: impl Fn() + Send + 'static,
        recover: bool,
        name: &str,
    ) -> Result<Self> {
        let (sender, receiver) = mpsc::sync_channel::<Option<Envelope>>(LIMIT);
        let (reply_sender, replies) = mpsc::channel();
        let outstanding = Arc::new(AtomicUsize::new(1)); // initial inventory reply
        let cancellation = Cancellation::default();
        let cancel = cancellation.clone();
        let interrupt = Arc::new(Mutex::new(None));
        let interrupt_owner = interrupt.clone();
        let thread = thread::Builder::new().name(name.into()).spawn(move || {
            let initialize = (|| -> Result<(Library, Inventory)> {
                cancel.check()?;
                paths.create()?;
                let mut library = Library::open(&paths.database())?;
                *interrupt_owner.lock().unwrap_or_else(|e| e.into_inner()) =
                    Some(library.connection.get_interrupt_handle());
                let systems = SystemDefinition::bundled()?;
                library.synchronize_systems(&systems)?;
                let (mut found, mut loose) = (Found::default(), false);
                if recover {
                    library.recover_imports()?;
                    // A library that cannot be repaired still opens.
                    let mut repair = || -> Result<()> {
                        found = crate::repair::saves(&mut library, &paths)?;
                        loose = crate::repair::needed(&library, &paths)?;
                        Ok(())
                    };
                    if let Err(error) = repair() {
                        eprintln!("openlator: the library was not checked: {error}");
                    }
                }
                let cores = core_registry::scan(&paths)?;
                cancel.check()?;
                let pending_imports = crate::import_queue::pending(&library)?;
                let assets = crate::assets::discover(&paths, &systems)?;
                Ok((
                    library,
                    Inventory {
                        systems,
                        cores,
                        settings: settings(&paths, &cancel)?,
                        pending_imports,
                        found,
                        loose,
                        assets,
                    },
                ))
            })();
            let mut library = match initialize {
                Ok((library, inventory)) => {
                    if reply_sender
                        .send(Reply {
                            id: 0,
                            _large: None,
                            result: Ok(Response::Ready(inventory)),
                        })
                        .is_err()
                    {
                        return;
                    }
                    wake();
                    library
                }
                Err(error) => {
                    let _ = reply_sender.send(Reply {
                        id: 0,
                        _large: None,
                        result: Err(error),
                    });
                    wake();
                    return;
                }
            };
            while let Ok(Some(envelope)) = receiver.recv() {
                if cancel.check().is_err() {
                    break;
                }
                let result = execute(&mut library, &paths, envelope.request, &cancel);
                if reply_sender
                    .send(Reply {
                        id: envelope.id,
                        _large: envelope._large,
                        result,
                    })
                    .is_err()
                {
                    break;
                }
                wake();
            }
            *interrupt_owner.lock().unwrap_or_else(|e| e.into_inner()) = None;
        })?;
        Ok(Self {
            sender,
            replies,
            outstanding,
            next_id: AtomicU64::new(1),
            large_busy: Arc::new(AtomicBool::new(false)),
            cancellation,
            interrupt,
            thread: Some(thread),
        })
    }
    pub fn submit(&self, request: Request) -> Result<u64> {
        self.cancellation.check()?;
        let large = request.reserve_large(&self.large_busy)?;
        let mut count = self.outstanding.load(Ordering::Acquire);
        loop {
            if count >= LIMIT {
                return Err(invalid(
                    "Library is busy; wait for current operations to finish.",
                ));
            }
            match self.outstanding.compare_exchange_weak(
                count,
                count + 1,
                Ordering::AcqRel,
                Ordering::Acquire,
            ) {
                Ok(_) => break,
                Err(current) => count = current,
            }
        }
        let id = self.next_id.fetch_add(1, Ordering::Relaxed);
        if let Err(error) = self.sender.try_send(Some(Envelope {
            id,
            request,
            _large: large,
        })) {
            self.outstanding.fetch_sub(1, Ordering::AcqRel);
            return Err(invalid(format!(
                "Could not queue library operation: {error}"
            )));
        }
        Ok(id)
    }
    pub fn try_reply(&self) -> Option<Reply> {
        self.replies.try_recv().ok().inspect(|_| {
            self.outstanding.fetch_sub(1, Ordering::AcqRel);
        })
    }
    pub fn cancel(&self) {
        self.cancellation.cancel();
        if let Some(interrupt) = self
            .interrupt
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
        {
            interrupt.interrupt();
        }
        let _ = self.sender.try_send(None);
    }
}
impl Drop for Worker {
    fn drop(&mut self) {
        self.cancel();
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}
/// A quick save pushed out of its slot: its bundle goes too, but only from
/// inside the app's own save-state folder.
#[cfg(feature = "native-ui")]
fn remove_save_files(paths: &Paths, state: &SaveState) {
    let root = paths.saves();
    let inside = state.file_path.starts_with(&root)
        && state.file_path != root
        && state
            .file_path
            .components()
            .all(|part| !matches!(part, std::path::Component::ParentDir));
    if inside
        && state
            .file_path
            .extension()
            .is_some_and(|e| e == "oesavestate")
    {
        if let Err(error) = std::fs::remove_dir_all(&state.file_path) {
            eprintln!("OpenLator: an old quick save could not be removed: {error}");
        }
    }
}

fn prepare_game(
    library: &Library,
    paths: &Paths,
    id: &str,
    saved: Option<&SaveState>,
    core_choice: Option<&str>,
) -> Result<Response> {
    use crate::launch::{self, Problem};
    let game = library
        .game(id)?
        .ok_or_else(|| invalid("Game is missing from the library."))?;
    let rom = if let Some(saved) = saved {
        library.rom(&saved.rom_id)?
    } else {
        library.rom_for_game(id)?
    }
    .ok_or_else(|| invalid("Game file is missing from the library."))?;
    let problem = |problem, core: Option<&InstalledCore>, rom: &Rom| {
        Ok(Response::LaunchProblem(Box::new(LaunchProblem {
            game: game.clone(),
            rom: Some(rom.clone()),
            core: core.cloned(),
            problem,
        })))
    };
    if !std::fs::metadata(&rom.file_path).is_ok_and(|m| m.is_file()) {
        let path = rom.file_path.clone();
        return problem(Problem::MissingRom { path }, None, &rom);
    }
    if let Some(found) = archive_check(paths, &game.system_id, &rom.file_path)? {
        return problem(Problem::Archive(found), None, &rom);
    }
    let Some(core) = core_registry::scan(paths)?.into_iter().find(|core| {
        core.manifest.supported_systems.contains(&game.system_id)
            && saved.is_none_or(|save| save.core_identifier == core.manifest.id)
            && core_choice.is_none_or(|choice| choice == core.manifest.id)
    }) else {
        if saved.is_some() {
            return Err(invalid(
                "The emulator core that created this saved session isn't in this copy of OpenLator.",
            ));
        }
        return problem(
            Problem::NoCore(launch::unavailable(&game.system_id)),
            None,
            &rom,
        );
    };
    let missing = launch::missing_tracks(&rom.file_path)?;
    if !missing.is_empty() {
        let sheet = rom.file_path.clone();
        return problem(Problem::MissingTracks { sheet, missing }, Some(&core), &rom);
    }
    let mut header = Vec::new();
    {
        use std::io::Read;
        std::fs::File::open(&rom.file_path)?
            .take(0x200)
            .read_to_end(&mut header)?;
    }
    if let Some(reason) = launch::dump_problem(&game.system_id, &rom.file_name, &header) {
        return problem(Problem::NotAGame { reason }, Some(&core), &rom);
    }
    let mut requirements = BiosRequirement::bundled()?;
    requirements.retain(|r| core.uses_system_file(&r.system_id, &r.file_name));
    if let Some(found) = launch::system_file_problem(
        &requirements,
        &game.system_id,
        core.system_file_rule(&game.system_id),
        &rom.file_name,
        |r| {
            state::bios_status(paths, r)
                .unwrap_or_else(|e| state::BiosStatus::Invalid(e.to_string()))
        },
        |r| core.ships_system_file(&r.file_name),
    ) {
        return problem(found, Some(&core), &rom);
    }
    let saves = library.saves(Some(&rom.id))?;
    let slots = library.slots(&rom.id)?;
    let hardware_saved = crate::hardware_save::HardwareSave::for_rom(paths, &rom)
        .modified()
        .and_then(|time| time.duration_since(std::time::UNIX_EPOCH).ok())
        .map(|time| time.as_secs_f64());
    Ok(Response::Prepared(Box::new(PreparedGame {
        game,
        rom,
        core,
        saves,
        slots,
        hardware_saved,
    })))
}

/// A game kept in an archive: no game in it, several, or another system's cartridge.
fn archive_check(
    paths: &Paths,
    system: &str,
    path: &std::path::Path,
) -> Result<Option<crate::launch::ArchiveProblem>> {
    let packed = path
        .extension()
        .and_then(|e| e.to_str())
        .is_some_and(|e| matches!(e.to_ascii_lowercase().as_str(), "zip" | "7z" | "rar"));
    if !packed {
        return Ok(None);
    }
    let cancel = Cancellation::default();
    let Ok(entries) = crate::archive::regular_entries_cancellable(path, &cancel) else {
        return Ok(None); // not an archive after all; the core decides
    };
    let supported = SystemDefinition::bundled()?
        .into_iter()
        .find(|s| s.id == system)
        .map(|s| {
            s.supported_extensions
                .into_iter()
                .map(|e| e.to_ascii_lowercase())
                .collect()
        })
        .unwrap_or_default();
    let listed: Vec<(String, i64)> = entries.iter().map(|e| (e.path.clone(), e.size)).collect();
    let scratch = paths.cache.join("launch-check").join(crate::new_id());
    let read = |name: &str| {
        let entry = entries.iter().find(|e| e.path == name)?;
        std::fs::create_dir_all(&scratch).ok()?;
        let file =
            crate::archive::extract_bounded(path, entry, &scratch, &cancel, 64 * 1024 * 1024)
                .ok()?;
        let mut bytes = Vec::new();
        use std::io::Read;
        std::fs::File::open(file)
            .ok()?
            .take(0x20000)
            .read_to_end(&mut bytes)
            .ok()?;
        Some(bytes)
    };
    let found = crate::launch::archive_problem(system, &listed, &supported, read);
    let _ = std::fs::remove_dir_all(&scratch);
    Ok(found)
}

fn execute(
    library: &mut Library,
    paths: &Paths,
    request: Request,
    cancel: &Cancellation,
) -> Result<Response> {
    cancel.check()?;
    match request {
        #[cfg(feature = "native-ui")]
        Request::Artwork(game) => {
            crate::metadata::artwork::update(library, paths, &game, cancel)?;
            Ok(Response::Complete)
        }
        #[cfg(feature = "native-ui")]
        Request::NextArtwork(after) => {
            use rusqlite::OptionalExtension;
            let game: Option<String> = library
                .connection
                .query_row(
                    "SELECT id FROM games WHERE artwork_id IS NULL AND id > ? ORDER BY id LIMIT 1",
                    [&after],
                    |row| row.get(0),
                )
                .optional()?;
            // A game whose art was not found recently waits its turn (no network).
            let issue = game.as_ref().and_then(|id| {
                if !crate::metadata::artwork::due(paths, id) {
                    return Some("Cover art was looked for recently.".into());
                }
                crate::metadata::artwork::update(library, paths, id, cancel)
                    .err()
                    .map(|error| error.to_string())
            });
            cancel.check()?;
            Ok(Response::ArtworkProgress { game, issue })
        }
        Request::QueueImports {
            paths,
            system,
            collection,
        } => Ok(Response::Queued(crate::import_queue::enqueue_paths(
            library,
            &paths,
            system.as_deref(),
            collection.as_deref(),
            cancel,
        )?)),
        Request::RunNextImport { policy } => Ok(Response::ImportProgress(
            crate::import_queue::run_next(library, paths, policy, cancel)?,
        )),
        Request::FindGames => Ok(Response::Found(crate::repair::games(
            library, paths, cancel,
        )?)),
        #[cfg(feature = "native-ui")]
        Request::SaveState(job) => {
            let content = state::SaveContent {
                core: &job.core,
                version: job.version.as_deref(),
                bytes: &job.bytes,
                name: job.name.as_deref(),
                preview: None,
            };
            let state =
                state::create_save_with_preview(paths, library, &job.rom, content, |path| {
                    cancel.check()?;
                    if let Some(image) = &job.preview {
                        image.write_png(path)?;
                        Ok(true)
                    } else {
                        Ok(false)
                    }
                })?;
            let mut replaced = false;
            if job.quick {
                let change = library.promote_quick(&job.rom.id, &state.id)?;
                replaced = change.replaced.is_some();
                if let Some(dropped) = change.dropped {
                    remove_save_files(paths, &dropped);
                }
            }
            Ok(Response::StateSaved { state, replaced })
        }
        Request::LoadState { id, rom, core } => {
            let saved = library
                .save(&id)?
                .ok_or_else(|| invalid("Save state is missing from the library."))?;
            if saved.rom_id != rom {
                return Err(invalid("This save state belongs to a different game."));
            }
            let md5 = library.rom(&rom)?.map(|rom| rom.md5).unwrap_or_default();
            let bytes = state::load_save(&saved, &md5, &core)?;
            cancel.check()?;
            Ok(Response::StateLoaded(bytes))
        }
        #[cfg(feature = "native-ui")]
        Request::Screenshot { rom, capture } => {
            let id = crate::new_id();
            let file_path = paths.screenshots().join(format!("{id}.png"));
            capture.write_png(&file_path)?;
            let screenshot = crate::domain::Screenshot {
                id,
                rom_id: rom,
                file_path: file_path.clone(),
                name: None,
                timestamp: crate::now(),
                user_description: None,
            };
            if let Err(error) = cancel
                .check()
                .and_then(|()| library.insert_screenshot(&screenshot))
            {
                let _ = std::fs::remove_file(file_path);
                return Err(error);
            }
            Ok(Response::ScreenshotSaved(screenshot))
        }
        Request::SetPreference { kind, value } => {
            if !(0..=3).contains(&kind) {
                return Err(invalid("Unknown preference."));
            }
            let mut store =
                crate::preferences::Store::load(&paths.config.join("preferences.json"))?;
            store.update(|preferences| match kind {
                0 => preferences.automatic_save_on_close = value,
                1 => preferences.pause_when_inactive = value,
                2 => preferences.hud_auto_hide = value,
                _ => preferences.free_window_shape = value,
            })?;
            Ok(Response::Preferences(store.snapshot().clone()))
        }
        Request::ControllerOffered(guid) => {
            let mut store =
                crate::preferences::Store::load(&paths.config.join("preferences.json"))?;
            store.offered_controller(&guid)?;
            Ok(Response::Preferences(store.snapshot().clone()))
        }
        Request::Bind {
            system,
            player,
            device,
            control,
            input,
        } => {
            let path = paths.config.join("input-bindings.json");
            let mut bindings = crate::input::load(&path)?;
            bindings.retain(|binding| {
                binding.system_id != system
                    || binding.player != player
                    || binding.device_id != device
                    || binding.logical_control != control
            });
            bindings.push(crate::input::Binding::new(
                &system, player, &device, &control, input,
            ));
            crate::input::save(&path, &bindings)?;
            Ok(Response::Bindings(bindings))
        }
        Request::ResetBindings {
            system,
            player,
            device,
        } => {
            let path = paths.config.join("input-bindings.json");
            let mut bindings = crate::input::load(&path)?;
            bindings.retain(|binding| {
                binding.system_id != system
                    || binding.player != player
                    || binding.device_id != device
            });
            crate::input::save(&path, &bindings)?;
            Ok(Response::Bindings(bindings))
        }
        Request::Refresh {
            generation,
            filter,
            offset,
            limit,
        } => {
            let transaction = library.connection.unchecked_transaction()?;
            let snapshot = Snapshot {
                generation,
                offset,
                total: library.filtered_count(&filter)?,
                games: library.game_summaries(&filter, limit.min(512), offset)?,
                counts: library.counts()?,
                system_counts: library.system_counts()?,
                collections: library.collections()?,
                collection_counts: library.collection_counts()?,
            };
            transaction.commit()?;
            Ok(Response::Snapshot(Box::new(snapshot)))
        }
        Request::SavedSessions { offset, limit } => {
            let transaction = library.connection.unchecked_transaction()?;
            let (total, rows) = library.saved_sessions(limit, offset)?;
            transaction.commit()?;
            Ok(Response::SavedSessions { total, rows })
        }
        Request::Screenshots { offset, limit } => {
            let transaction = library.connection.unchecked_transaction()?;
            if offset == 0 {
                library.reconcile_screenshots(&paths.screenshots())?;
            }
            let (total, rows) = library.screenshot_page(limit, offset)?;
            transaction.commit()?;
            Ok(Response::Screenshots { total, rows })
        }
        Request::NewCollection(name) => Ok(Response::Collection(library.create_collection(&name)?)),
        Request::ToggleFavorite(game) => {
            let rom = library
                .rom_for_game(&game)?
                .ok_or_else(|| invalid("Game file is missing from the library."))?;
            library.set_favorite(&game, !rom.favorite)?;
            Ok(Response::Complete)
        }
        Request::Rating { game, rating } => {
            library.set_rating(&game, rating)?;
            Ok(Response::Complete)
        }
        Request::Remove(game) => {
            library.remove_game(&game)?;
            Ok(Response::Complete)
        }
        Request::Organize => {
            library.organize()?;
            Ok(Response::Complete)
        }
        Request::Export(path) => {
            crate::export::library(library, &path)?;
            Ok(Response::Complete)
        }
        Request::PreparePlay(id) => prepare_game(library, paths, &id, None, None),
        Request::PreparePlayWith { game, core } => {
            prepare_game(library, paths, &game, None, Some(&core))
        }
        Request::PlaceTrack { rom, name, path } => {
            let rom = library
                .rom(&rom)?
                .ok_or_else(|| invalid("Game file is missing from the library."))?;
            let folder = rom
                .file_path
                .parent()
                .ok_or_else(|| invalid("The game's folder is missing."))?;
            let file = std::path::Path::new(&name);
            if file.components().count() != 1 || file.file_name().is_none() {
                return Err(invalid("The disc sheet names a track outside its folder."));
            }
            if !std::fs::metadata(&path)?.is_file() {
                return Err(invalid("Choose the track file itself."));
            }
            let target = folder.join(file);
            if target.exists() {
                return Err(invalid(format!("{name} is already in the game's folder.")));
            }
            std::fs::copy(&path, &target)?;
            Ok(Response::Fixed(rom.game_id))
        }
        Request::LocateRom { rom, path } => {
            let rom = library
                .rom(&rom)?
                .ok_or_else(|| invalid("Game file is missing from the library."))?;
            let found = crate::hashing::fingerprint(&path, 0)?;
            if found.file_size != rom.file_size || !found.md5.eq_ignore_ascii_case(&rom.md5) {
                return Err(invalid(format!(
                    "{} is not {}: it is a different file ({} bytes, MD5 {}).",
                    path.file_name()
                        .map(|n| n.to_string_lossy())
                        .unwrap_or_default(),
                    rom.file_name,
                    found.file_size,
                    found.md5.to_ascii_uppercase()
                )));
            }
            library.relocate_rom(&rom.id, &path)?;
            Ok(Response::Fixed(rom.game_id))
        }
        Request::PrepareSaved(id) => {
            let saved = library
                .save(&id)?
                .ok_or_else(|| invalid("Saved session is missing."))?;
            let rom = library
                .rom(&saved.rom_id)?
                .ok_or_else(|| invalid("Saved session's game file is missing."))?;
            prepare_game(library, paths, &rom.game_id, Some(&saved), None)
        }
        Request::SwapQuick(rom) => Ok(Response::Swapped(library.swap_quick(&rom)?)),
        Request::RecordPlay(rom) => {
            library.record_play(&rom)?;
            Ok(Response::Complete)
        }
        Request::AddPlayTime { rom, seconds } => {
            library.add_play_time(&rom, seconds)?;
            Ok(Response::Complete)
        }
        Request::InstallBios { id, path } => {
            let wanted: Vec<&str> = id.split('\n').collect();
            let candidates: Vec<BiosRequirement> = BiosRequirement::bundled()?
                .into_iter()
                .filter(|value| wanted.contains(&value.id().as_str()))
                .collect();
            if candidates.is_empty() {
                return Err(invalid("Unknown system file requirement."));
            }
            state::install_matching_bios(paths, &candidates, &path)?;
            Ok(Response::Bios(bios_inventory(paths, cancel)?))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::repository::ImportJob;
    fn fixture() -> (crate::TestDirectory, Paths, Worker, mpsc::Receiver<()>) {
        let directory = crate::TestDirectory::new();
        let paths = Paths::from_environment(&std::collections::HashMap::new(), &directory.0);
        let (wake, signals) = mpsc::channel();
        let worker = Worker::spawn(paths.clone(), move || {
            let _ = wake.send(());
        })
        .unwrap();
        (directory, paths, worker, signals)
    }
    fn reply(worker: &Worker, signals: &mpsc::Receiver<()>) -> Reply {
        loop {
            if let Some(reply) = worker.try_reply() {
                return reply;
            }
            signals
                .recv_timeout(std::time::Duration::from_secs(5))
                .unwrap();
        }
    }
    #[test]
    fn settings_io_preserves_unknown_preferences_and_explicit_unbinding() {
        let (_directory, paths, worker, signals) = fixture();
        reply(&worker, &signals).result.unwrap();
        let path = paths.config.join("preferences.json");
        std::fs::write(&path, br#"{"futureKey":42,"hudAutoHide":false}"#).unwrap();
        worker
            .submit(Request::SetPreference {
                kind: 0,
                value: false,
            })
            .unwrap();
        let Response::Preferences(preferences) = reply(&worker, &signals).result.unwrap() else {
            panic!("missing preferences")
        };
        assert!(!preferences.automatic_save_on_close && !preferences.hud_auto_hide);
        assert_eq!(preferences.additional["futureKey"], 42);
        worker
            .submit(Request::Bind {
                system: "openemu.system.gba".into(),
                player: 0,
                device: crate::default_bindings::KEYBOARD.into(),
                control: "OEGBAButtonA".into(),
                input: crate::input::PhysicalInput::Keyboard { key_code: 0 },
            })
            .unwrap();
        let Response::Bindings(bindings) = reply(&worker, &signals).result.unwrap() else {
            panic!("missing bindings")
        };
        assert_eq!(
            bindings[0].physical_input,
            crate::input::PhysicalInput::Keyboard { key_code: 0 }
        );
        worker
            .submit(Request::ResetBindings {
                system: "openemu.system.gba".into(),
                player: 0,
                device: crate::default_bindings::KEYBOARD.into(),
            })
            .unwrap();
        let Response::Bindings(bindings) = reply(&worker, &signals).result.unwrap() else {
            panic!("missing bindings")
        };
        assert!(bindings.is_empty());
        assert!(
            crate::input::load(&paths.config.join("input-bindings.json"))
                .unwrap()
                .is_empty()
        );
        std::fs::write(&path, b"malformed original").unwrap();
        worker
            .submit(Request::SetPreference {
                kind: 0,
                value: true,
            })
            .unwrap();
        assert!(reply(&worker, &signals).result.is_err());
        assert_eq!(std::fs::read(path).unwrap(), b"malformed original");
    }
    #[test]
    fn large_state_admission_waits_until_reply_is_consumed() {
        let (_directory, _paths, worker, signals) = fixture();
        reply(&worker, &signals).result.unwrap();
        worker
            .submit(Request::LoadState {
                id: crate::new_id(),
                rom: crate::new_id(),
                core: "diagnostic".into(),
            })
            .unwrap();
        assert!(
            worker
                .submit(Request::LoadState {
                    id: crate::new_id(),
                    rom: crate::new_id(),
                    core: "diagnostic".into()
                })
                .is_err()
        );
        let response = reply(&worker, &signals);
        assert!(response.result.is_err());
        assert!(
            worker
                .submit(Request::LoadState {
                    id: crate::new_id(),
                    rom: crate::new_id(),
                    core: "diagnostic".into()
                })
                .is_err()
        );
        drop(response);
        worker
            .submit(Request::LoadState {
                id: crate::new_id(),
                rom: crate::new_id(),
                core: "diagnostic".into(),
            })
            .unwrap();
        assert!(reply(&worker, &signals).result.is_err());
    }
    #[cfg(feature = "native-ui")]
    fn synthetic_capture() -> crate::native::Capture {
        crate::native::Capture {
            pixels: vec![0x22; 4 * 3 * 4],
            width: 4,
            height: 3,
            aspect: 4.0 / 3.0,
        }
    }
    #[cfg(feature = "native-ui")]
    #[test]
    fn png_publication_and_database_failure_leave_no_partial_screenshot() {
        let (_directory, paths, worker, signals) = fixture();
        reply(&worker, &signals).result.unwrap();
        worker
            .submit(Request::Screenshot {
                rom: None,
                capture: Box::new(synthetic_capture()),
            })
            .unwrap();
        let Response::ScreenshotSaved(screenshot) = reply(&worker, &signals).result.unwrap() else {
            panic!("missing screenshot")
        };
        let png = std::fs::read(&screenshot.file_path).unwrap();
        assert_eq!(&png[..8], b"\x89PNG\r\n\x1a\n");
        let library = Library::open(&paths.database()).unwrap();
        assert_eq!(library.screenshots(None, 10, 0).unwrap().len(), 1);
        worker
            .submit(Request::Screenshot {
                rom: Some(crate::new_id()),
                capture: Box::new(synthetic_capture()),
            })
            .unwrap();
        assert!(reply(&worker, &signals).result.is_err());
        assert_eq!(std::fs::read_dir(paths.screenshots()).unwrap().count(), 1);
        let mut invalid = synthetic_capture();
        invalid.width = 0;
        assert!(invalid.write_png(&screenshot.file_path).is_err());
        assert_eq!(std::fs::read(screenshot.file_path).unwrap(), png);
    }
    #[cfg(feature = "native-ui")]
    #[test]
    fn quick_save_replaces_keeps_one_previous_and_removes_the_older_bundle() {
        let (_directory, paths, worker, signals) = fixture();
        reply(&worker, &signals).result.unwrap();
        let (_fixture, _database, game, rom) = crate::repository::tests::fixture();
        let mut library = Library::open(&paths.database()).unwrap();
        library.insert_game(&game, &rom, None).unwrap();
        let mut made = Vec::new();
        for byte in 1..=3u8 {
            worker
                .submit(Request::SaveState(Box::new(SaveJob {
                    rom: rom.clone(),
                    core: "test.core".into(),
                    version: None,
                    bytes: vec![byte],
                    name: Some("Quick Save".into()),
                    preview: None,
                    quick: true,
                })))
                .unwrap();
            let Response::StateSaved { state, replaced } = reply(&worker, &signals).result.unwrap()
            else {
                panic!("missing state")
            };
            assert_eq!(replaced, byte > 1);
            made.push(state);
        }
        assert!(
            !made[0].file_path.exists(),
            "third quick save drops the first"
        );
        assert!(made[1].file_path.exists() && made[2].file_path.exists());
        worker.submit(Request::SwapQuick(rom.id.clone())).unwrap();
        assert!(matches!(
            reply(&worker, &signals).result.unwrap(),
            Response::Swapped(true)
        ));
        assert_eq!(library.quick_save(&rom.id).unwrap().unwrap().id, made[1].id);
    }
    #[cfg(feature = "native-ui")]
    #[test]
    fn saved_state_has_encoded_preview_and_load_checks_rom_and_core() {
        let (_directory, paths, worker, signals) = fixture();
        reply(&worker, &signals).result.unwrap();
        let (_fixture, _database, game, rom) = crate::repository::tests::fixture();
        let mut library = Library::open(&paths.database()).unwrap();
        library.insert_game(&game, &rom, None).unwrap();
        worker
            .submit(Request::SaveState(Box::new(SaveJob {
                rom: rom.clone(),
                core: "test.core".into(),
                version: Some("1".into()),
                bytes: vec![1, 2, 3],
                name: Some("Diagnostic".into()),
                preview: Some(synthetic_capture()),
                quick: false,
            })))
            .unwrap();
        let Response::StateSaved { state, .. } = reply(&worker, &signals).result.unwrap() else {
            panic!("missing state")
        };
        assert!(state.preview_path.as_ref().unwrap().is_file());
        assert_eq!(
            library.save(&state.id).unwrap().unwrap().name,
            Some("Diagnostic".into())
        );
        for (rom_id, core) in [
            (crate::new_id(), "test.core"),
            (rom.id.clone(), "wrong.core"),
        ] {
            worker
                .submit(Request::LoadState {
                    id: state.id.clone(),
                    rom: rom_id,
                    core: core.into(),
                })
                .unwrap();
            assert!(reply(&worker, &signals).result.is_err());
        }
        worker
            .submit(Request::LoadState {
                id: state.id,
                rom: rom.id,
                core: "test.core".into(),
            })
            .unwrap();
        let Response::StateLoaded(bytes) = reply(&worker, &signals).result.unwrap() else {
            panic!("missing payload")
        };
        assert_eq!(bytes, vec![1, 2, 3]);
    }
    #[test]
    fn admission_includes_unread_results_and_releases_after_drain() {
        let (_directory, _paths, worker, signals) = fixture();
        // Initial inventory itself occupies one slot until the UI consumes it.
        for generation in 0..LIMIT - 1 {
            worker
                .submit(Request::Refresh {
                    generation: generation as u64,
                    filter: Filter::default(),
                    offset: 0,
                    limit: 512,
                })
                .unwrap();
        }
        assert!(worker.submit(Request::Organize).is_err());
        for _ in 0..LIMIT {
            reply(&worker, &signals).result.unwrap();
        }
        worker
            .submit(Request::NewCollection("After drain".into()))
            .unwrap();
        assert!(matches!(
            reply(&worker, &signals).result.unwrap(),
            Response::Collection(_)
        ));
    }
    #[test]
    fn failed_action_does_not_poison_following_snapshot() {
        let (_directory, _paths, worker, signals) = fixture();
        assert!(matches!(
            reply(&worker, &signals).result.unwrap(),
            Response::Ready(_)
        ));
        worker
            .submit(Request::PreparePlay(crate::new_id()))
            .unwrap();
        assert!(reply(&worker, &signals).result.is_err());
        worker
            .submit(Request::NewCollection("Test collection".into()))
            .unwrap();
        reply(&worker, &signals).result.unwrap();
        worker
            .submit(Request::Refresh {
                generation: 99,
                filter: Filter::default(),
                offset: 0,
                limit: 512,
            })
            .unwrap();
        let Response::Snapshot(snapshot) = reply(&worker, &signals).result.unwrap() else {
            panic!("missing snapshot")
        };
        assert_eq!(snapshot.generation, 99);
        assert_eq!(snapshot.total, 0);
        assert_eq!(snapshot.collections[0].name, "Test collection");
    }
    #[cfg(feature = "native-ui")]
    #[test]
    fn artwork_cursor_advances_past_failed_games_without_loading_library() {
        let (directory, mut library, mut game, mut rom) = crate::repository::tests::fixture();
        game.id = "A".into();
        rom.game_id = game.id.clone();
        library.insert_game(&game, &rom, None).unwrap();
        // A missing ROM is a deterministic per-game failure with no HTTP request.
        library.connection.execute("DELETE FROM roms", []).unwrap();
        let paths = Paths::from_environment(&Default::default(), &directory.0);
        let Response::ArtworkProgress { game, issue } = execute(
            &mut library,
            &paths,
            Request::NextArtwork(String::new()),
            &Cancellation::default(),
        )
        .unwrap() else {
            panic!()
        };
        assert_eq!(game.as_deref(), Some("A"));
        assert!(issue.is_some());
        let Response::ArtworkProgress { game, issue } = execute(
            &mut library,
            &paths,
            Request::NextArtwork("A".into()),
            &Cancellation::default(),
        )
        .unwrap() else {
            panic!()
        };
        assert!(game.is_none());
        assert!(issue.is_none());
    }
    #[test]
    fn secondary_import_owner_does_not_reset_live_jobs() {
        let (_directory, paths, worker, signals) = fixture();
        reply(&worker, &signals).result.unwrap();
        let library = Library::open(&paths.database()).unwrap();
        let job = ImportJob::new(paths.data.join("synthetic.gba"), None, None);
        library.enqueue(&job).unwrap();
        library
            .update_import(&job.id, "processing", 0.25, None)
            .unwrap();
        let (wake, other_signals) = mpsc::channel();
        let importer = Worker::spawn_importer(paths, move || {
            let _ = wake.send(());
        })
        .unwrap();
        reply(&importer, &other_signals).result.unwrap();
        let jobs = library.import_jobs(false).unwrap();
        assert_eq!(jobs[0].state, "processing");
        assert_eq!(jobs[0].progress, 0.25);
    }
}
