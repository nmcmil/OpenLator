// SPDX-License-Identifier: BSD-3-Clause
//! GTK-thread controller. Callbacks enqueue owned intents; SQLite, files,
//! downloads and emulator instances remain with their dedicated owners.
use crate::{
    Result,
    assets::SystemAssets,
    controllers::{Chord, Game, Slots},
    default_bindings::{self, Controls, DIAGNOSTIC_SYSTEM, KEYBOARD},
    domain::{Rom, SaveState, SystemDefinition},
    gamepads::{self, Device, Gamepads},
    hardware_save::HardwareSave,
    input::{Binding, Direction, Mapper, PhysicalInput},
    invalid,
    library_worker::{
        BiosEntry, Inventory, PreparedGame, Reply, Request, Response, SaveJob, Snapshot, Worker,
    },
    media::{NativeOutput, Playback},
    native::{
        BiosRow, ControlRow, CoreRow, Delegate, DeviceRow, Event, GameRow, SaveRow,
        SavedSessionRow, ScreenshotRow, SidebarRow, Ui,
    },
    paths::Paths,
    preferences::Preferences,
    repository::{Filter, Slot, Sort},
    session::{Phase, Session, Source, StateReply},
};
use std::{
    cell::{Cell, RefCell},
    collections::{BTreeMap, VecDeque},
    ffi::OsString,
    path::PathBuf,
    rc::{Rc, Weak},
    sync::{Arc, mpsc},
    time::{Duration, Instant},
};
const PAGE: u32 = 256;
const EVENT_LIMIT: usize = 4096;
const TOUCH_DEVICE: &str = "native-touch";
pub const APPLICATION_ID: &str = "io.github.nmcmil.OpenLator";
#[derive(Clone)]
pub struct Config {
    pub paths: Paths,
    pub application_id: String,
    pub audio: bool,
}
impl Config {
    pub fn current() -> Result<Self> {
        Ok(Self {
            paths: Paths::current()?,
            application_id: APPLICATION_ID.into(),
            audio: true,
        })
    }
}
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
enum Owner {
    Library,
    Import,
    Artwork,
}
enum Action {
    Silent,
    Export,
    FinishClose,
    Refresh,
    Play(u64),
    Queue,
    Import,
    FindGames,
    /// A save state for this game generation; true for the quick save.
    Save(u64, bool),
    Load(u64),
    UndoQuick(u64),
    Screenshot,
    Preference,
    /// An unknown controller's one-time setup offer was recorded.
    ControllerOffered,
    Binding,
    Artwork,
    AutoArtwork,
    SavedPage {
        generation: u64,
        offset: u64,
    },
    ScreenshotPage {
        generation: u64,
        offset: u64,
    },
    /// The fix a launch prompt offered (a BIOS, a track, the moved game file).
    PromptFix,
}
#[derive(Clone)]
enum Plan {
    Game(String),
    /// The game with a chosen core (a prompt's alternative).
    GameWithCore(String, String),
    Diagnostic,
    Saved(String),
}
#[derive(Clone)]
enum Close {
    Library,
    Quit,
    Next(Plan),
}
struct Active {
    session: Session,
    rom: Option<Rom>,
    system: String,
    title: String,
    generation: u64,
    phase: Phase,
    registered: bool,
    played: Duration,
    running_since: Option<Instant>,
    stopping: bool,
    /// The installed core playing it (id, name), to explain a failed start.
    core: Option<(String, String)>,
}
struct Serialize {
    reply: StateReply<Vec<u8>>,
    rom: Rom,
    core: String,
    version: Option<String>,
    preview: Option<crate::native::Capture>,
    name: Option<String>,
    quick: bool,
    generation: u64,
}
struct Loading {
    reply: StateReply<()>,
    generation: u64,
}
struct CaptureTarget {
    system: String,
    player: u32,
    device: String,
    control: String,
}
struct ImportBatch {
    paths: Vec<PathBuf>,
    system: Option<String>,
    collection: Option<String>,
}
#[derive(Default)]
struct State {
    library: Option<Worker>,
    importer: Option<Worker>,
    artwork: Option<Worker>,
    ready: bool,
    pending: BTreeMap<(Owner, u64), Action>,
    deferred_imports: VecDeque<ImportBatch>,
    import_ready: bool,
    /// The games folder is checked once the importer is ready.
    find_games: bool,
    importing: bool,
    systems: Vec<SystemDefinition>,
    assets: BTreeMap<String, SystemAssets>,
    preferences: Preferences,
    persisted: Vec<Binding>,
    effective: Vec<Binding>,
    mapper: Mapper,
    held: BTreeMap<(String, PhysicalInput), f32>,
    gamepads: Option<Gamepads>,
    pad_events: Vec<gamepads::Event>,
    devices: BTreeMap<u32, Device>,
    /// Which pad is which player; held slots while a game waits for a pad.
    pad_slots: Slots,
    chord: Chord,
    /// Per player port: the rumble last sent to its pad and when.
    rumbling: BTreeMap<u32, (u16, u16, Instant)>,
    /// Unknown pads (device id, name, GUID) waiting to be offered setup.
    setup_offers: VecDeque<(String, String, String)>,
    capture: Option<CaptureTarget>,
    navigation: crate::navigation::Navigation,
    routing: Option<(i32, bool)>,
    filter: Filter,
    generation: u64,
    loaded: u64,
    total: u64,
    page_pending: bool,
    play_sequence: u64,
    active: Option<Active>,
    close: Option<Close>,
    close_finishing: bool,
    /// The answer to "Quick save before closing?" for the close in progress.
    close_decision: Option<bool>,
    /// The question is up; true when the game was running and resumes on Cancel.
    asking_close: Option<bool>,
    /// A game whose quick save is newer than its own save, waiting for the answer.
    choosing: Option<(Box<PreparedGame>, SaveState)>,
    /// Continuing from a quick save needs that save's core; if it cannot start,
    /// the game opens normally instead.
    fallback_game: Option<String>,
    skip_quick: bool,
    slots: BTreeMap<String, Slot>,
    hardware_saved: Option<f64>,
    paths: Option<Paths>,
    last_import_refresh: Option<Instant>,
    artwork_started: bool,
    artwork_restart: bool,
    serializing: Option<Serialize>,
    loading: Option<Loading>,
    state_io: bool,
    playback: Arc<Playback>,
    audio: bool,
    saves: Vec<SaveState>,
    saved_generation: u64,
    saved_loaded: u64,
    saved_total: u64,
    saved_pending: bool,
    saved_targets: BTreeMap<String, (String, String)>,
    shots_generation: u64,
    shots_loaded: u64,
    shots_total: u64,
    shots_pending: bool,
    restore_on_start: Option<String>,
    notice: String,
    notice_pending: bool,
    /// Console skins for the phone player (created on the first event, with the paths).
    skins: Option<crate::skins::Skins>,
    /// The running game's skin id and what its parts send.
    skin: Option<String>,
    skin_controls: Option<crate::native_skin::Controls>,
    /// When the touch being handled reached the application (input latency).
    input_since: Option<Instant>,
    last_status: Option<(String, bool)>,
    imported: u64,
    /// Title and system of each game added in the current import batch.
    placed: Vec<(String, String)>,
    /// Systems some installed core can play.
    playable: std::collections::BTreeSet<String>,
    duplicates: u64,
    failed: u64,
    /// The game the open launch prompt is about.
    prompt: Option<PromptGame>,
    last_prompt: Option<crate::launch::Prompt>,
}

/// The game a launch prompt is about (owned crate::launch::Subject).
#[derive(Clone)]
struct PromptGame {
    game_id: String,
    rom_id: Option<String>,
    title: String,
    file_name: String,
    folder: String,
    system_name: String,
}
impl PromptGame {
    fn subject(&self) -> crate::launch::Subject<'_> {
        crate::launch::Subject {
            game_id: &self.game_id,
            rom_id: self.rom_id.as_deref(),
            title: &self.title,
            file_name: &self.file_name,
            folder: &self.folder,
            system_name: &self.system_name,
        }
    }
}
pub struct Application {
    config: Config,
    ui: RefCell<Weak<Ui>>,
    state: RefCell<State>,
    events: RefCell<VecDeque<Event>>,
    /// When the oldest queued touch arrived from the skin view.
    touch_since: Cell<Option<Instant>>,
    overflow: Cell<bool>,
}
impl Application {
    pub fn create(config: Config) -> Result<(Rc<Self>, Rc<Ui>)> {
        let state = State {
            audio: config.audio,
            paths: Some(config.paths.clone()),
            ..Default::default()
        };
        let application = Rc::new(Self {
            config,
            ui: RefCell::new(Weak::new()),
            state: RefCell::new(state),
            events: RefCell::new(VecDeque::new()),
            touch_since: Cell::new(None),
            overflow: Cell::new(false),
        });
        let ui = Rc::new(Ui::new(
            &application.config.application_id,
            application.clone(),
        )?);
        application.ui.replace(Rc::downgrade(&ui));
        Ok((application, ui))
    }
    pub fn run(&self, ui: &Ui, arguments: &[OsString]) -> Result<i32> {
        // Hold the recovered filesystem lock as well as the D-Bus identity:
        // separate login buses may share a profile and its persistent queue.
        let mut lock = crate::profile_lock::ProfileLock::acquire(&self.config.paths)?;
        if lock.is_none() {
            if Ui::forward_to_existing(&self.config.application_id, arguments)? {
                return Ok(0);
            }
            // The primary may have exited during forwarding. A short bounded
            // retry preserves the invocation without reopening a live profile.
            for _ in 0..40 {
                lock = crate::profile_lock::ProfileLock::acquire(&self.config.paths)?;
                if lock.is_some() {
                    break;
                }
                std::thread::sleep(Duration::from_millis(25));
            }
        }
        let _profile_lock = lock
            .ok_or_else(|| invalid("This library is already open in another desktop session."))?;
        // Only the primary starts migrations or queue recovery.
        if !ui.register() {
            return ui.run_os(arguments);
        }
        self.start(ui)?;
        let result = ui.run_os(arguments);
        self.stop_services();
        result
    }
    fn start(&self, ui: &Ui) -> Result<()> {
        let sink = ui.sink();
        let wake = sink.clone();
        let mut state = self.state.borrow_mut();
        state.library = Some(Worker::spawn(self.config.paths.clone(), move || {
            wake.wake()
        })?);
        let database = crate::assets::controller_database(&self.config.paths);
        match Gamepads::new(database.as_deref()) {
            Ok(gamepads) => state.gamepads = Some(gamepads),
            Err(error) => {
                let _ = sink.error(&format!("Game controllers are unavailable: {error}"));
            }
        }
        ui.set_poll_interval(if state.gamepads.is_some() { 100 } else { 0 });
        state.page_pending = true;
        state.status(ui)?;
        Ok(())
    }
    pub fn post(&self, event: Event) {
        self.event(event);
    }
    pub fn is_ready(&self) -> bool {
        self.state.borrow().ready && !self.state.borrow().page_pending
    }
    pub fn loaded_games(&self) -> u64 {
        self.state.borrow().loaded
    }
    pub fn session_phase(&self) -> Option<Phase> {
        self.state
            .borrow()
            .active
            .as_ref()
            .map(|active| active.session.control.status().phase)
    }
    fn stop_services(&self) {
        let mut state = self.state.borrow_mut();
        if let Some(active) = state.active.take() {
            active.session.stop();
        }
        for worker in [&state.library, &state.importer, &state.artwork]
            .into_iter()
            .flatten()
        {
            worker.cancel();
        }
        state.serializing = None;
        state.loading = None;
        state.importer.take();
        state.artwork.take();
        state.library.take();
        state.gamepads.take();
    }
    fn error(&self, ui: &Ui, error: crate::Error) {
        eprintln!("OpenLator: {error}");
        let mut state = self.state.borrow_mut();
        state.page_pending = false;
        for (kind, value) in [
            (0, state.preferences.automatic_save_on_close),
            (1, state.preferences.pause_when_inactive),
            (2, state.preferences.hud_auto_hide),
            (3, state.preferences.free_window_shape),
        ] {
            ui.set_preference(kind, value);
        }
        if let Some(active) = &state.active {
            ui.set_paused(active.session.control.status().phase == Phase::Paused);
        }
        let _ = ui.sink().error(&error.to_string());
        let _ = state.status(ui);
    }
}
impl Delegate for Application {
    fn event(&self, event: Event) {
        let mut events = self.events.borrow_mut();
        if events.len() >= EVENT_LIMIT {
            // Releases have priority even after an extreme input/action burst.
            if matches!(event, Event::Key { .. } | Event::ReleaseInputs) {
                events.retain(|event| !matches!(event, Event::Key { .. } | Event::ReleaseInputs));
                events.push_front(Event::ReleaseInputs);
            }
            drop(events);
            if !self.overflow.replace(true) {
                if let Some(ui) = self.ui.borrow().upgrade() {
                    let _ = ui
                        .sink()
                        .error("Too many pending actions. Select a folder for large imports.");
                }
            }
        } else {
            if matches!(event, Event::Touch { .. } | Event::SkinStick { .. })
                && self.touch_since.get().is_none()
            {
                self.touch_since.set(Some(Instant::now()));
            }
            events.push_back(event);
        }
        if let Some(ui) = self.ui.borrow().upgrade() {
            ui.sink().wake();
        }
    }
    fn dispatch(&self) {
        let Some(ui) = self.ui.borrow().upgrade() else {
            return;
        };
        for _ in 0..256 {
            let event = self.events.borrow_mut().pop_front();
            let Some(event) = event else {
                break;
            };
            let result = if let Event::Import { path, .. } = event {
                let mut paths = vec![path];
                while matches!(self.events.borrow().front(), Some(Event::Import { .. })) {
                    if let Some(Event::Import { path, .. }) = self.events.borrow_mut().pop_front() {
                        paths.push(path);
                    }
                }
                self.state
                    .borrow_mut()
                    .queue_import(paths, &ui, &self.config.paths)
            } else {
                let mut state = self.state.borrow_mut();
                if matches!(event, Event::Touch { .. } | Event::SkinStick { .. }) {
                    state.input_since = self.touch_since.take();
                }
                let result = state.event(event, &ui, &self.config.paths);
                state.input_since = None;
                result
            };
            if let Err(error) = result {
                self.error(&ui, error);
            }
        }
        if self.events.borrow().is_empty() {
            self.overflow.set(false);
        } else {
            ui.sink().wake();
        }
        for owner in [Owner::Library, Owner::Import, Owner::Artwork] {
            for _ in 0..32 {
                let reply = {
                    self.state
                        .borrow()
                        .worker_optional(owner)
                        .and_then(Worker::try_reply)
                };
                let Some(reply) = reply else {
                    break;
                };
                let result = self
                    .state
                    .borrow_mut()
                    .reply(owner, reply, &ui, &self.config.paths);
                if let Err(error) = result {
                    self.error(&ui, error);
                }
            }
        }
        let result = self
            .state
            .borrow_mut()
            .core_updates(&ui, &self.config.paths);
        if let Err(error) = result {
            self.error(&ui, error);
        }
        let finish = {
            let state = self.state.borrow();
            state.close_finishing
                && !state
                    .pending
                    .keys()
                    .any(|(owner, _)| *owner == Owner::Library)
        };
        if finish {
            let result = self.state.borrow_mut().complete_close(&ui);
            if let Err(error) = result {
                self.error(&ui, error);
            }
        }
        let result = self.state.borrow_mut().status(&ui);
        if let Err(error) = result {
            self.error(&ui, error);
        }
    }
    fn poll(&self, _monotonic: f64) {
        let Some(ui) = self.ui.borrow().upgrade() else {
            return;
        };
        let result = self.state.borrow_mut().poll(&ui);
        if let Err(error) = result {
            self.error(&ui, error);
        }
    }
    fn key_is_bound(&self, key: u32) -> bool {
        let Ok(state) = self.state.try_borrow() else {
            return false;
        };
        let Some(active) = &state.active else {
            return false;
        };
        !active.stopping
            && active.phase == Phase::Running
            && state.effective.iter().any(|binding| {
                binding.system_id == active.system
                    && binding.device_id == KEYBOARD
                    && binding.physical_input
                        == PhysicalInput::Keyboard {
                            key_code: default_bindings::normalize_key(key),
                        }
            })
    }
}
fn skins_editor_open(state: &State) -> bool {
    state.skins.as_ref().is_some_and(|s| s.editor.is_some())
}
impl State {
    /// Re-sends the running game's skin after a change on disk.
    fn refresh_skin(&mut self, ui: &Ui) {
        let Some(active) = &self.active else { return };
        let Some(skins) = &self.skins else { return };
        self.skin = skins.for_game(
            &active.system,
            active.rom.as_ref().map(|r| r.file_path.as_path()),
        );
        let definition = self.systems.iter().find(|s| s.id == active.system);
        let handle = self
            .skin
            .as_ref()
            .and_then(|id| skins.game_skin(id, definition));
        let generation = active.generation;
        self.skin_controls = handle.as_ref().map(|h| h.controls.clone());
        ui.set_skin(handle.as_ref(), generation);
    }
    fn editor_view(&mut self, ui: &Ui, with_skin: Option<Option<crate::skins::Moved>>) {
        let Some(skins) = self.skins.as_mut() else {
            return;
        };
        let handle = match &with_skin {
            Some(moved) => skins.editor_skin(moved.as_ref()),
            None => None,
        };
        let Some(session) = skins.editor.as_ref() else {
            ui.set_skin_editor(&crate::native::EditorView {
                open: false,
                landscape: false,
                skin_name: String::new(),
                selected: None,
                fields: Vec::new(),
                guides: Vec::new(),
                can_undo: false,
                can_redo: false,
                skin: None,
            });
            return;
        };
        let fields = skins
            .editor_resolved()
            .map(|r| crate::skins::editor_fields(&r, session))
            .unwrap_or_default();
        let name = skins
            .editor_resolved()
            .map(|r| r.skin.name)
            .unwrap_or_default();
        ui.set_skin_editor(&crate::native::EditorView {
            open: true,
            landscape: session.landscape,
            skin_name: name,
            selected: session.selected.clone(),
            fields,
            guides: session.guides.iter().map(|g| (g.vertical, g.at)).collect(),
            can_undo: session.editor.can_undo(),
            can_redo: session.editor.can_redo(),
            skin: handle.as_ref(),
        });
    }
    #[allow(clippy::too_many_arguments)]
    fn skin_command(
        &mut self,
        command: u32,
        target: Option<String>,
        key: Option<String>,
        text: Option<String>,
        x: f64,
        y: f64,
        ui: &Ui,
    ) -> std::result::Result<(), String> {
        use crate::native_raw as raw;
        let path = || {
            text.clone()
                .map(std::path::PathBuf::from)
                .ok_or_else(|| "No file was chosen.".to_owned())
        };
        let current = self
            .skins
            .as_ref()
            .and_then(|s| s.editor.as_ref().map(|e| e.editor.id.clone()))
            .or_else(|| self.skin.clone());
        let skins = self.skins.as_mut().ok_or("Skins are not ready.")?;
        let editing = skins.editor.is_some();
        let orientation = skins.editor_orientation();
        let mut message = None;
        // None: no preview change; Some(None): full re-render; Some(Some(..)): only the moved part's windows.
        let mut preview: Option<Option<crate::skins::Moved>> = None;
        let mut changed = false;
        match command as i32 {
            raw::OE_LINUX_UI_SKIN_IMPORT => {
                let id = skins.import(&path()?)?;
                message = Some(format!("Imported the {id} skin"));
                changed = true;
            }
            raw::OE_LINUX_UI_SKIN_EXPORT => {
                skins.export(current.as_deref().ok_or("No skin is showing.")?, &path()?)?;
                message = Some("Skin exported".into());
            }
            raw::OE_LINUX_UI_SKIN_RESET => {
                skins.reset(current.as_deref().ok_or("No skin is showing.")?)?;
                message = Some("Skin reset to its default".into());
                changed = true;
            }
            raw::OE_LINUX_UI_SKIN_EXPORT_CSS => {
                let css = skins.css(current.as_deref().ok_or("No skin is showing.")?)?;
                std::fs::write(path()?, &css).map_err(|e| e.to_string())?;
                ui.copy_text(&css).map_err(|e| e.to_string())?;
                message = Some("Skin tokens exported and copied".into());
            }
            raw::OE_LINUX_UI_SKIN_COPY_CSS => {
                let css = skins.css(current.as_deref().ok_or("No skin is showing.")?)?;
                ui.copy_text(&css).map_err(|e| e.to_string())?;
                message = Some("Skin tokens copied".into());
            }
            raw::OE_LINUX_UI_SKIN_IMPORT_CSS => {
                let count =
                    skins.import_css(current.as_deref().ok_or("No skin is showing.")?, &path()?)?;
                message = Some(format!("Applied {count} skin tokens"));
                changed = true;
            }
            raw::OE_LINUX_UI_SKIN_EDIT => {
                let id = target.or(current).ok_or("No skin to edit.")?;
                let system = self
                    .active
                    .as_ref()
                    .and_then(|a| self.systems.iter().find(|s| s.id == a.system).cloned());
                let skins = self.skins.as_mut().ok_or("Skins are not ready.")?;
                skins.open_editor(&id, system);
                preview = Some(None);
            }
            raw::OE_LINUX_UI_SKIN_EDIT_CLOSE => {
                skins.editor = None;
                changed = true;
            }
            _ if !editing => return Ok(()),
            raw::OE_LINUX_UI_SKIN_EDIT_ORIENTATION => {
                if let Some(session) = skins.editor.as_mut() {
                    session.landscape = x != 0.0;
                    session.guides.clear();
                }
                preview = Some(None);
            }
            raw::OE_LINUX_UI_SKIN_EDIT_SELECT => {
                if let Some(session) = skins.editor.as_mut() {
                    session.selected = target;
                    session.guides.clear();
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_DRAG => {
                let id = target.ok_or("No part.")?;
                skins.drag(&id, x, y);
            }
            raw::OE_LINUX_UI_SKIN_EDIT_DROP => {
                let id = target.ok_or("No part.")?;
                let old = skins.owner_box(orientation, &id);
                let (ax, ay) = skins
                    .drag(&id, x, y)
                    .ok_or("That part is not in this skin.")?;
                if let Some(session) = skins.editor.as_mut() {
                    session.guides.clear();
                    if session.editor.move_part(orientation, &id, ax, ay) {
                        preview = Some(old.map(|before| crate::skins::Moved {
                            orientation,
                            part: id.clone(),
                            before,
                        }));
                    }
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_FIELD => {
                let (id, field) = (target.ok_or("No part.")?, key.ok_or("No field.")?);
                if skins
                    .editor
                    .as_mut()
                    .is_some_and(|s| s.editor.set_field(orientation, &id, &field, x))
                {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_PART_MATERIAL => {
                let (id, material) = (target.ok_or("No part.")?, text.ok_or("No material.")?);
                if skins
                    .editor
                    .as_mut()
                    .is_some_and(|s| s.editor.set_part_material(orientation, &id, &material))
                {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_MATERIAL => {
                let (name, value) = (key.ok_or("No material.")?, text.ok_or("No value.")?);
                let colour = value.starts_with('#');
                if skins.editor.as_mut().is_some_and(|s| {
                    s.editor.set_material(
                        &name,
                        colour.then_some(value.as_str()),
                        (!colour).then_some(value.as_str()),
                    )
                }) {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_PRINT => {
                if skins
                    .editor
                    .as_mut()
                    .is_some_and(|s| s.editor.set_print(text.as_deref().unwrap_or("")))
                {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_HOUSE => {
                let (profile, field) = (target.ok_or("No profile.")?, key.ok_or("No field.")?);
                if skins
                    .editor
                    .as_mut()
                    .is_some_and(|s| s.editor.set_profile(&profile, &field, x))
                {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_RESET_PART => {
                let id = target
                    .or_else(|| skins.editor.as_ref().and_then(|s| s.selected.clone()))
                    .ok_or("No part.")?;
                if skins
                    .editor
                    .as_mut()
                    .is_some_and(|s| s.editor.reset_part(orientation, &id))
                {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_RESET_SKIN => {
                if skins.editor.as_mut().is_some_and(|s| s.editor.reset_skin()) {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_RESET_HOUSE => {
                if skins
                    .editor
                    .as_mut()
                    .is_some_and(|s| s.editor.reset_house_style())
                {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_UNDO => {
                if skins.editor.as_mut().is_some_and(|s| s.editor.undo()) {
                    preview = Some(None);
                }
            }
            raw::OE_LINUX_UI_SKIN_EDIT_REDO => {
                if skins.editor.as_mut().is_some_and(|s| s.editor.redo()) {
                    preview = Some(None);
                }
            }
            _ => return Ok(()),
        }
        let _ = y;
        let skins = self.skins.as_mut().ok_or("Skins are not ready.")?;
        if preview.is_some()
            && command != raw::OE_LINUX_UI_SKIN_EDIT as u32
            && command != raw::OE_LINUX_UI_SKIN_EDIT_ORIENTATION as u32
        {
            skins.save_editor()?;
            changed = true;
        }
        if changed {
            skins.catalog.reload();
            self.refresh_skin(ui);
        }
        if skins_editor_open(self) || command == raw::OE_LINUX_UI_SKIN_EDIT_CLOSE as u32 {
            self.editor_view(ui, preview);
        }
        if let Some(message) = message {
            ui.sink()
                .status(&message, false)
                .map_err(|e| e.to_string())?;
        }
        Ok(())
    }
    fn notify(&mut self, message: String) {
        // Retain the operation result; delivering it to the UI is one-shot.
        self.notice = message;
        self.notice_pending = true;
    }

    fn saved_page(&mut self, reset: bool) -> Result<()> {
        if reset {
            self.saved_generation = self.saved_generation.wrapping_add(1);
            self.saved_loaded = 0;
        } else if self.saved_pending || self.saved_loaded >= self.saved_total {
            return Ok(());
        }
        self.saved_pending = true;
        self.submit(
            Owner::Library,
            Request::SavedSessions {
                offset: self.saved_loaded,
                limit: PAGE,
            },
            Action::SavedPage {
                generation: self.saved_generation,
                offset: self.saved_loaded,
            },
        )?;
        Ok(())
    }
    /// The Screenshots view's next page; `reset` starts over from the newest (and
    /// reconciles the records with the folder).
    fn screenshot_page(&mut self, reset: bool) -> Result<()> {
        if reset {
            self.shots_generation = self.shots_generation.wrapping_add(1);
            self.shots_loaded = 0;
        } else if self.shots_pending || self.shots_loaded >= self.shots_total {
            return Ok(());
        }
        self.shots_pending = true;
        self.submit(
            Owner::Library,
            Request::Screenshots {
                offset: self.shots_loaded,
                limit: PAGE,
            },
            Action::ScreenshotPage {
                generation: self.shots_generation,
                offset: self.shots_loaded,
            },
        )?;
        Ok(())
    }
    fn worker_optional(&self, owner: Owner) -> Option<&Worker> {
        match owner {
            Owner::Library => self.library.as_ref(),
            Owner::Import => self.importer.as_ref(),
            Owner::Artwork => self.artwork.as_ref(),
        }
    }
    fn submit(&mut self, owner: Owner, request: Request, action: Action) -> Result<u64> {
        let worker = self
            .worker_optional(owner)
            .ok_or_else(|| invalid("Library is still opening."))?;
        let id = worker.submit(request)?;
        self.pending.insert((owner, id), action);
        Ok(id)
    }
    fn status(&mut self, ui: &Ui) -> Result<()> {
        let (text, busy) = if self.close.is_some() {
            ("Closing game…".into(), true)
        } else if self.serializing.is_some() || self.state_io {
            ("Saving game…".into(), true)
        } else if self.loading.is_some() {
            ("Loading saved game…".into(), true)
        } else if self
            .pending
            .values()
            .any(|action| matches!(action, Action::Artwork | Action::AutoArtwork))
        {
            ("Finding cover art…".into(), true)
        } else if self
            .pending
            .values()
            .any(|action| matches!(action, Action::FindGames))
        {
            ("Checking the games folder…".into(), true)
        } else if self.importing
            || self
                .pending
                .values()
                .any(|action| matches!(action, Action::Queue))
        {
            ("Importing games…".into(), true)
        } else if self.page_pending {
            ("Opening library…".into(), true)
        } else {
            (
                if std::mem::take(&mut self.notice_pending) {
                    self.notice.clone()
                } else {
                    String::new()
                },
                false,
            )
        };
        if self.last_status.as_ref() != Some(&(text.clone(), busy)) {
            ui.sink().status(&text, busy)?;
            self.last_status = Some((text, busy));
        }
        Ok(())
    }
    fn refresh(&mut self, ui: &Ui) -> Result<()> {
        if !self.ready || matches!(self.close, Some(Close::Quit)) {
            return Ok(());
        }
        self.generation = self.generation.wrapping_add(1);
        self.page_pending = true;
        ui.set_paging(self.total, false);
        let mode = match self.filter.sort {
            Sort::Rating => 1,
            Sort::Recent => 2,
            Sort::System => 3,
            Sort::Automatic if self.filter.recent => 2,
            _ => 0,
        };
        ui.set_sort(mode);
        self.submit(
            Owner::Library,
            Request::Refresh {
                generation: self.generation,
                filter: self.filter.clone(),
                offset: 0,
                limit: PAGE,
            },
            Action::Silent,
        )?;
        Ok(())
    }
    fn ensure_importer(&mut self, ui: &Ui, paths: &Paths) -> Result<()> {
        if self.importer.is_none() {
            let wake = ui.sink();
            self.importer = Some(Worker::spawn_importer(paths.clone(), move || wake.wake())?);
        }
        Ok(())
    }
    fn queue_import(&mut self, paths: Vec<PathBuf>, ui: &Ui, profile: &Paths) -> Result<()> {
        let batch = ImportBatch {
            paths,
            system: self.filter.system.clone(),
            collection: self.filter.collection.clone(),
        };
        if !self.ready {
            if self.deferred_imports.len() >= 16 {
                return Err(invalid(
                    "Library is still opening. Please try importing again shortly.",
                ));
            }
            self.deferred_imports.push_back(batch);
            return Ok(());
        }
        self.ensure_importer(ui, profile)?;
        self.submit(
            Owner::Import,
            Request::QueueImports {
                paths: batch.paths,
                system: batch.system,
                collection: batch.collection,
            },
            Action::Queue,
        )?;
        Ok(())
    }
    fn ensure_artwork(&mut self, ui: &Ui, paths: &Paths) -> Result<()> {
        if self.artwork.is_none() {
            let wake = ui.sink();
            self.artwork = Some(Worker::spawn_artwork(paths.clone(), move || wake.wake())?);
        }
        Ok(())
    }
    fn start_artwork(&mut self, ui: &Ui, paths: &Paths) -> Result<()> {
        if matches!(self.close, Some(Close::Quit)) {
            return Ok(());
        }
        if self
            .pending
            .values()
            .any(|action| matches!(action, Action::Artwork | Action::AutoArtwork))
        {
            self.artwork_restart = true;
        } else {
            self.ensure_artwork(ui, paths)?;
            self.submit(
                Owner::Artwork,
                Request::NextArtwork(String::new()),
                Action::AutoArtwork,
            )?;
        }
        Ok(())
    }
    fn next_import(&mut self) -> Result<()> {
        if self.import_ready && !self.importing && !matches!(self.close, Some(Close::Quit)) {
            self.importing = true;
            if let Err(error) = self.submit(
                Owner::Import,
                Request::RunNextImport {
                    policy: crate::importer::StoragePolicy::Copy,
                },
                Action::Import,
            ) {
                self.importing = false;
                return Err(error);
            }
        }
        Ok(())
    }
    fn event(&mut self, event: Event, ui: &Ui, paths: &Paths) -> Result<()> {
        // Quitting: only the answer to "quick save before quitting?" still counts.
        if matches!(self.close, Some(Close::Quit))
            && !matches!(
                event,
                Event::Quit | Event::ReleaseInputs | Event::GameAction { kind: 5..=7, .. }
            )
        {
            return Ok(());
        }
        if self.skins.is_none() {
            self.skins = Some(crate::skins::Skins::new(&paths.data, &paths.cache));
        }
        match event {
            // No bundled core takes screen touches yet (the DS bottom screen).
            Event::SkinPointer { .. } => {}
            Event::SkinStick {
                generation,
                part,
                x,
                y,
                active,
            } => {
                let axes = self
                    .skin_controls
                    .as_ref()
                    .filter(|_| {
                        self.active
                            .as_ref()
                            .is_some_and(|a| a.generation == generation)
                    })
                    .and_then(|c| c.pads.get(&part).map(|pad| (pad.clone(), c.dead_zone)));
                if let Some((pad, dead_zone)) = axes {
                    let values = if active {
                        openlator_skins::overlay::stick_axes(x, y, dead_zone)
                    } else {
                        [0.0; 4]
                    };
                    for (control, value) in pad.iter().zip(values) {
                        if let Some(control) = control {
                            self.input(
                                TOUCH_DEVICE,
                                &PhysicalInput::GamepadButton {
                                    name: control.clone(),
                                },
                                value as f32,
                            );
                        }
                    }
                }
            }
            Event::SkinCommand {
                command,
                target,
                key,
                text,
                x,
                y,
            } => {
                if let Err(message) = self.skin_command(command, target, key, text, x, y, ui) {
                    ui.sink().error(&message)?;
                }
            }
            Event::Library { kind, id } => {
                self.filter.system = None;
                self.filter.collection = None;
                self.filter.favorites = kind == 4;
                self.filter.recent = kind == 3;
                self.filter.sort = Sort::Automatic;
                if kind == 1 {
                    self.filter.system = id;
                } else if kind == 2 {
                    self.filter.collection = id;
                }
                self.refresh(ui)?;
            }
            Event::Selected(_) => {}
            Event::Touch {
                generation,
                control,
                pressed,
            } => {
                if self
                    .active
                    .as_ref()
                    .is_some_and(|active| active.generation == generation)
                {
                    self.input(
                        TOUCH_DEVICE,
                        &PhysicalInput::GamepadButton { name: control },
                        if pressed { 1.0 } else { 0.0 },
                    );
                }
            }
            Event::Search(value) => {
                self.filter.search = value;
                self.refresh(ui)?;
            }
            Event::Sort(mode) => {
                self.filter.sort = match mode {
                    1 => Sort::Rating,
                    2 => Sort::Recent,
                    3 => Sort::System,
                    _ => Sort::Title,
                };
                self.refresh(ui)?;
            }
            Event::LoadMore => {
                if !self.page_pending && self.loaded < self.total {
                    self.page_pending = true;
                    self.submit(
                        Owner::Library,
                        Request::Refresh {
                            generation: self.generation,
                            filter: self.filter.clone(),
                            offset: self.loaded,
                            limit: PAGE,
                        },
                        Action::Silent,
                    )?;
                }
            }
            Event::LoadMoreSaves => self.saved_page(false)?,
            Event::LoadMoreScreenshots => self.screenshot_page(false)?,
            Event::Import { path, .. } => self.queue_import(vec![path], ui, paths)?,
            Event::NewCollection(name) => {
                self.submit(
                    Owner::Library,
                    Request::NewCollection(name),
                    Action::Refresh,
                )?;
            }
            Event::Organize => {
                self.submit(Owner::Library, Request::Organize, Action::Refresh)?;
            }
            Event::Export(path) => {
                self.submit(Owner::Library, Request::Export(path), Action::Export)?;
            }
            Event::Play(id) => match id.strip_prefix(crate::launch::CORE_PREFIX) {
                Some(rest) => {
                    let (core, game) = rest.split_once('\n').unwrap_or((rest, ""));
                    self.plan(Plan::GameWithCore(game.into(), core.into()), ui)?
                }
                None => self.plan(Plan::Game(id), ui)?,
            },
            Event::GameAction { id, kind, value } => match kind {
                0 => self.plan(Plan::Game(id), ui)?,
                1 => {
                    self.submit(Owner::Library, Request::ToggleFavorite(id), Action::Refresh)?;
                }
                2 => {
                    self.submit(
                        Owner::Library,
                        Request::Rating {
                            game: id,
                            rating: value,
                        },
                        Action::Refresh,
                    )?;
                }
                3 => {
                    self.submit(Owner::Library, Request::Remove(id), Action::Refresh)?;
                }
                5 | 6 => {
                    self.asking_close = None;
                    self.close_decision = Some(kind == 6);
                    let intent = self.close.clone().unwrap_or(Close::Library);
                    self.request_close(intent, ui)?;
                }
                7 => {
                    // Keep playing: nothing closes, and a game that was running resumes.
                    self.close = None;
                    self.close_decision = None;
                    if self.asking_close.take() == Some(true) {
                        if let Some(active) = &self.active {
                            active.session.control.pause(false)?;
                        }
                    }
                }
                8 | 9 => {
                    if let Some((prepared, quick)) = self.choosing.take() {
                        if prepared.game.id == id {
                            if kind == 8 {
                                self.continue_from(*prepared, quick, ui)?;
                            } else {
                                self.start_game(*prepared, ui)?;
                            }
                        }
                    }
                }
                10 => {
                    if let Some(active) = &self.active {
                        if let Some(rom) = &active.rom {
                            let generation = active.generation;
                            self.submit(
                                Owner::Library,
                                Request::SwapQuick(rom.id.clone()),
                                Action::UndoQuick(generation),
                            )?;
                        }
                    }
                }
                // The Continue sheet was dismissed: nothing starts.
                12 => self.choosing = None,
                // A new snapshot beside the others (the quick save stays as it is).
                11 => {
                    let number = self
                        .saves
                        .iter()
                        .filter(|save| !self.slots.contains_key(&save.id))
                        .count()
                        + 1;
                    self.save(ui, Some(format!("Snapshot {number}")), false)?;
                }
                4 => {
                    if self
                        .pending
                        .values()
                        .any(|action| matches!(action, Action::Artwork | Action::AutoArtwork))
                    {
                        self.notify("Cover art retrieval is already in progress".into());
                    } else {
                        self.ensure_artwork(ui, paths)?;
                        self.submit(Owner::Artwork, Request::Artwork(id), Action::Artwork)?;
                    }
                }
                _ => {}
            },
            Event::CloseGame => self.request_close(Close::Library, ui)?,
            Event::Quit => self.request_close(Close::Quit, ui)?,
            Event::Pause(paused) => {
                if paused {
                    self.release_inputs();
                } else {
                    // Playing on without the missing pad: its slot is free again.
                    self.pad_slots.release_waiting();
                }
                if let Some(active) = &self.active {
                    active.session.control.pause(paused)?;
                }
            }
            Event::Reset => {
                if let Some(active) = &self.active {
                    active.session.control.reset()?;
                }
            }
            Event::Save => self.save(ui, Some("Quick Save".into()), true)?,
            Event::Screenshot => {
                let capture = ui.capture()?;
                let rom = self
                    .active
                    .as_ref()
                    .and_then(|active| active.rom.as_ref().map(|rom| rom.id.clone()));
                self.submit(
                    Owner::Library,
                    Request::Screenshot {
                        rom,
                        capture: Box::new(capture),
                    },
                    Action::Screenshot,
                )?;
            }
            Event::Load(id) => {
                if let Some((rom, core)) = self.saved_targets.get(&id).cloned() {
                    let same_session = self.active.as_ref().is_some_and(|active| {
                        active
                            .rom
                            .as_ref()
                            .is_some_and(|active_rom| active_rom.id == rom)
                            && active.session.control.status().identifier.as_deref()
                                == Some(core.as_str())
                    });
                    if !same_session {
                        return self.plan(Plan::Saved(id), ui);
                    }
                }
                let active = self
                    .active
                    .as_ref()
                    .ok_or_else(|| invalid("Open a game before loading a save state."))?;
                let rom = active
                    .rom
                    .as_ref()
                    .ok_or_else(|| invalid("This session has no saved game."))?;
                let core = active
                    .session
                    .control
                    .status()
                    .identifier
                    .ok_or_else(|| invalid("The game is still starting."))?;
                let generation = active.generation;
                self.submit(
                    Owner::Library,
                    Request::LoadState {
                        id,
                        rom: rom.id.clone(),
                        core,
                    },
                    Action::Load(generation),
                )?;
                self.state_io = true;
            }
            Event::Preference { kind, active } => {
                self.submit(
                    Owner::Library,
                    Request::SetPreference {
                        kind,
                        value: active,
                    },
                    Action::Preference,
                )?;
            }
            Event::InstallBios { id, path } => {
                let (request, action) = match id.strip_prefix(crate::launch::FIX_PREFIX) {
                    None => (Request::InstallBios { id, path }, Action::Refresh),
                    Some(fix) => {
                        let (kind, rest) = fix.split_once('\n').unwrap_or((fix, ""));
                        let request = match kind {
                            "bios" => Request::InstallBios {
                                id: rest.into(),
                                path,
                            },
                            "track" => {
                                let (rom, name) = rest.split_once('\n').unwrap_or((rest, ""));
                                Request::PlaceTrack {
                                    rom: rom.into(),
                                    name: name.into(),
                                    path,
                                }
                            }
                            "locate" => Request::LocateRom {
                                rom: rest.into(),
                                path,
                            },
                            _ => return Err(invalid("Unknown launch fix.")),
                        };
                        (request, Action::PromptFix)
                    }
                };
                self.submit(Owner::Library, request, action)?;
            }
            Event::Bind {
                system,
                player,
                device,
                control,
                key,
            } => {
                self.submit(
                    Owner::Library,
                    Request::Bind {
                        system,
                        player,
                        device,
                        control,
                        input: PhysicalInput::Keyboard {
                            key_code: default_bindings::normalize_key(key),
                        },
                    },
                    Action::Binding,
                )?;
            }
            Event::Capture {
                system,
                player,
                device,
                control,
            } => {
                self.release_inputs();
                self.capture = Some(CaptureTarget {
                    system,
                    player,
                    device,
                    control,
                });
            }
            Event::CancelCapture => self.capture = None,
            Event::ResetBindings {
                system,
                player,
                device,
            } => {
                self.submit(
                    Owner::Library,
                    Request::ResetBindings {
                        system,
                        player,
                        device,
                    },
                    Action::Binding,
                )?;
            }
            Event::ControllerPlayer { device, player } => {
                self.move_controller(&device, player, ui)?
            }
            Event::Volume(volume) => self.playback.set_volume(volume)?,
            Event::ReleaseInputs => self.release_inputs(),
            Event::Diagnostic => self.plan(Plan::Diagnostic, ui)?,
            Event::Key { key, pressed, .. } => self.input(
                KEYBOARD,
                &PhysicalInput::Keyboard {
                    key_code: default_bindings::normalize_key(key),
                },
                if pressed { 1.0 } else { 0.0 },
            ),
        }
        Ok(())
    }
    fn reply(&mut self, owner: Owner, reply: Reply, ui: &Ui, paths: &Paths) -> Result<()> {
        let action = self
            .pending
            .remove(&(owner, reply.id))
            .unwrap_or(Action::Silent);
        let response = match reply.result {
            Ok(response) => response,
            Err(error) => {
                if let Action::ScreenshotPage { generation, .. } = action {
                    if generation == self.shots_generation {
                        self.shots_pending = false;
                        if self.shots_loaded > 0 {
                            ui.set_screenshots(&[], self.shots_loaded, self.shots_total)?;
                        }
                    }
                }
                if let Action::SavedPage { generation, .. } = action {
                    if generation == self.saved_generation {
                        self.saved_pending = false;
                        if self.saved_loaded > 0 {
                            ui.set_saved_sessions(&[], self.saved_loaded, self.saved_total)?;
                        }
                    }
                }
                if matches!(action, Action::Play(_)) {
                    self.restore_on_start = None;
                }
                if matches!(action, Action::PromptFix) {
                    // The fix did not take (wrong file): say why on the prompt itself.
                    if let Some(game) = &self.prompt {
                        let mut prompt = self.last_prompt.clone().unwrap_or_else(|| {
                            crate::launch::ready_prompt(&game.subject(), "", "")
                        });
                        prompt.problem = Some(error.to_string());
                        ui.launch_prompt(&prompt, false)?;
                        self.last_prompt = Some(prompt);
                        return Ok(());
                    }
                }
                if owner == Owner::Import {
                    self.importing = false;
                    if matches!(self.close, Some(Close::Quit)) {
                        return Ok(());
                    }
                }
                if owner == Owner::Library && matches!(self.close, Some(Close::Quit)) {
                    self.close = None;
                    self.close_finishing = false;
                }
                if matches!(action, Action::FinishClose) {
                    self.close = None;
                    self.close_finishing = false;
                    ui.show_library();
                }
                if let Action::Play(_) = action {
                    // A quick save whose core cannot start: open the game itself.
                    if let Some(game) = self.fallback_game.take() {
                        self.skip_quick = true;
                        self.notify(
                            "The quick save could not be opened, so the game started normally"
                                .into(),
                        );
                        eprintln!("OpenLator: {error}");
                        return self.prepare_plan(Plan::Game(game), ui);
                    }
                }
                if matches!(action, Action::Save(..) | Action::Load(_)) {
                    self.state_io = false;
                    self.close = None;
                    self.importer.take();
                    self.import_ready = false;
                    self.importing = false;
                    self.artwork.take();
                    if let Some(active) = &self.active {
                        let _ = active.session.control.pause(true);
                        ui.show_game(&active.title, active.rom.is_some())?;
                    }
                }
                return Err(error);
            }
        };
        match response {
            Response::Ready(inventory) => match owner {
                Owner::Library => {
                    let resume = inventory.pending_imports > 0;
                    self.find_games = inventory.loose;
                    if let Some(message) = inventory.found.message() {
                        self.notify(message);
                    }
                    self.inventory(inventory, ui)?;
                    ui.set_locations(paths)?;
                    self.refresh(ui)?;
                    if resume || self.find_games {
                        self.ensure_importer(ui, paths)?;
                    }
                    while let Some(batch) = self.deferred_imports.pop_front() {
                        self.ensure_importer(ui, paths)?;
                        self.submit(
                            Owner::Import,
                            Request::QueueImports {
                                paths: batch.paths,
                                system: batch.system,
                                collection: batch.collection,
                            },
                            Action::Queue,
                        )?;
                    }
                }
                Owner::Import => {
                    self.import_ready = true;
                    if std::mem::take(&mut self.find_games) {
                        self.submit(Owner::Import, Request::FindGames, Action::FindGames)?;
                    }
                    if inventory.pending_imports > 0 {
                        self.next_import()?;
                    }
                }
                Owner::Artwork => {}
            },
            Response::Snapshot(snapshot) => {
                self.snapshot(*snapshot, ui, paths)?;
                if !self.artwork_started && self.total > 0 {
                    self.artwork_started = true;
                    self.start_artwork(ui, paths)?;
                }
            }
            Response::Found(found) => {
                if let Some(message) = found.message() {
                    self.notify(message);
                    self.refresh(ui)?;
                    self.start_artwork(ui, paths)?;
                }
            }
            Response::ArtworkProgress { game, issue } => {
                if let Some(game) = game {
                    // Missing optional art is represented by the placeholder.
                    // Explicit retry still reports its error to the user.
                    if issue.is_none() {
                        // An earlier notice that is not shown yet matters more.
                        if !self.notice_pending {
                            self.notify("Cover art updated".into());
                        }
                        self.refresh(ui)?;
                    }
                    if !matches!(self.close, Some(Close::Quit)) {
                        self.submit(
                            Owner::Artwork,
                            Request::NextArtwork(game),
                            Action::AutoArtwork,
                        )?;
                    }
                } else if self.artwork_restart {
                    self.artwork_restart = false;
                    self.start_artwork(ui, paths)?;
                }
            }
            Response::Prepared(prepared) => {
                if matches!(action,Action::Play(sequence) if sequence==self.play_sequence) {
                    self.fallback_game = None;
                    self.open_game(*prepared, ui)?;
                }
            }
            Response::Swapped(swapped) => {
                if matches!(action, Action::UndoQuick(generation) if swapped && self.active.as_ref().is_some_and(|a| a.generation == generation))
                {
                    for slot in self.slots.values_mut() {
                        *slot = match slot {
                            Slot::Quick => Slot::Previous,
                            Slot::Previous => Slot::Quick,
                        };
                    }
                    self.show_saves(ui)?;
                    self.saved_page(true)?;
                    self.notify("Previous quick save restored".into());
                }
            }
            Response::LaunchProblem(report) => {
                if matches!(action,Action::Play(sequence) if sequence==self.play_sequence) {
                    self.restore_on_start = None;
                    let rom = report.rom.as_ref();
                    let game = PromptGame {
                        game_id: report.game.id.clone(),
                        rom_id: rom.map(|r| r.id.clone()),
                        title: label(report.game.display_title()),
                        file_name: rom.map(|r| r.file_name.clone()).unwrap_or_default(),
                        folder: rom
                            .and_then(|r| r.file_path.parent())
                            .map(|p| p.display().to_string())
                            .unwrap_or_default(),
                        system_name: self.system_name(&report.game.system_id),
                    };
                    let prompt = crate::launch::prompt(&report.problem, &game.subject(), |id| {
                        self.system_name(id)
                    });
                    ui.launch_prompt(&prompt, true)?;
                    self.prompt = Some(game);
                    self.last_prompt = Some(prompt);
                }
            }
            Response::Fixed(game) => {
                if let Some(subject) = self.prompt.as_ref().filter(|p| p.game_id == game) {
                    let prompt = crate::launch::ready_prompt(
                        &subject.subject(),
                        "Found it",
                        "The file is in place.",
                    );
                    ui.launch_prompt(&prompt, false)?;
                    self.last_prompt = Some(prompt);
                }
            }
            Response::Queued(_) => self.next_import()?,
            Response::ImportProgress(progress) => {
                self.importing = false;
                if progress.issue.is_some() {
                    self.failed += 1;
                } else if progress.game.is_some() {
                    if progress.duplicate {
                        self.duplicates += 1;
                    } else {
                        self.imported += 1;
                        if let Some(placed) = progress.placed.clone() {
                            self.placed.push(placed);
                        }
                    }
                }
                if let Some(issue) = progress.issue {
                    ui.sink().error(&issue)?;
                }
                // Keep large batches from resetting the browse model per file.
                if progress.remaining == 0
                    || (!self.page_pending
                        && self
                            .last_import_refresh
                            .is_none_or(|time| time.elapsed() >= Duration::from_millis(250)))
                {
                    self.refresh(ui)?;
                    self.last_import_refresh = Some(Instant::now());
                }
                if progress.remaining > 0 {
                    self.next_import()?;
                } else {
                    let message = self.import_summary(ui)?;
                    self.notify(message);
                    self.start_artwork(ui, paths)?;
                }
            }
            Response::Preferences(preferences) => {
                self.preferences = preferences;
                self.apply_preferences(ui);
                if !matches!(action, Action::ControllerOffered) {
                    self.notify("Settings saved".into());
                }
            }
            Response::Bindings(bindings) => {
                self.persisted = bindings;
                self.rebuild_bindings(ui)?;
                self.notify("Controls saved".into());
            }
            Response::Bios(bios) => {
                self.bios(bios, ui)?;
                match (&action, &self.prompt) {
                    (Action::PromptFix, Some(game)) => {
                        let prompt = crate::launch::ready_prompt(
                            &game.subject(),
                            "BIOS file added",
                            "OpenLator checked the file and installed it.",
                        );
                        ui.launch_prompt(&prompt, false)?;
                        self.last_prompt = Some(prompt);
                    }
                    _ => self.notify("System file installed".into()),
                }
            }
            Response::StateSaved {
                state: saved,
                replaced,
            } => {
                self.state_io = false;
                if let Action::Save(generation, quick) = action {
                    if self
                        .active
                        .as_ref()
                        .is_some_and(|active| active.generation == generation)
                    {
                        if quick {
                            self.place_quick(&saved.id, replaced);
                        }
                        self.saves.insert(0, saved);
                        self.show_saves(ui)?;
                        self.saved_page(true)?;
                        if self.close.is_some() {
                            self.notify(if quick { "Quick saved" } else { "Game saved" }.into());
                            self.stop_game()?;
                        } else if quick && replaced {
                            // The overwrite is visible and one tap from undone; the
                            // replaced quick save also stays as the previous one.
                            ui.show_undo_toast("Quick save replaced")?;
                        } else {
                            self.notify(if quick { "Quick saved" } else { "Game saved" }.into());
                        }
                    }
                }
            }
            Response::StateLoaded(bytes) => {
                self.state_io = false;
                if let Action::Load(generation) = action {
                    if let Some(active) = &self.active {
                        if active.generation == generation {
                            self.loading = Some(Loading {
                                reply: active.session.control.load(bytes)?,
                                generation,
                            });
                        }
                    }
                }
            }
            Response::SavedSessions { total, rows } => {
                if let Action::SavedPage { generation, offset } = action {
                    if generation == self.saved_generation {
                        self.saved_pending = false;
                        self.saved_total = total;
                        let views = rows
                            .iter()
                            .map(|entry| SavedSessionRow {
                                id: entry.state.id.clone(),
                                title: label(&entry.title),
                                description: label(&format!(
                                    "{} · {} · {}",
                                    save_name(&entry.state, entry.slot),
                                    self.system_name(&entry.system_id),
                                    date(entry.state.timestamp)
                                )),
                                preview: entry
                                    .state
                                    .preview_path
                                    .as_ref()
                                    .map(|p| p.to_string_lossy().into_owned()),
                            })
                            .collect::<Vec<_>>();
                        ui.set_saved_sessions(&views, offset, total)?;
                        self.saved_loaded = offset + rows.len() as u64;
                        if offset == 0 {
                            self.saved_targets.clear();
                        }
                        for entry in rows {
                            self.saved_targets.insert(
                                entry.state.id,
                                (entry.state.rom_id, entry.state.core_identifier),
                            );
                        }
                    }
                }
            }
            Response::ScreenshotSaved(_) => {
                self.notify("Screenshot saved".into());
                self.screenshot_page(true)?;
            }
            Response::Screenshots { total, rows } => {
                if let Action::ScreenshotPage { generation, offset } = action {
                    if generation == self.shots_generation {
                        self.shots_pending = false;
                        self.shots_total = total;
                        let views = rows
                            .iter()
                            .map(|entry| ScreenshotRow {
                                id: entry.shot.id.clone(),
                                path: entry.shot.file_path.to_string_lossy().into_owned(),
                                title: label(entry.title.as_deref().unwrap_or("Screenshot")),
                                description: label(&match &entry.system_id {
                                    Some(system) => format!(
                                        "{} · {}",
                                        self.system_name(system),
                                        date(entry.shot.timestamp)
                                    ),
                                    None => date(entry.shot.timestamp),
                                }),
                            })
                            .collect::<Vec<_>>();
                        ui.set_screenshots(&views, offset, total)?;
                        self.shots_loaded = offset + rows.len() as u64;
                    }
                }
            }
            Response::Collection(_) => {
                self.notify("Collection created".into());
                self.refresh(ui)?;
            }
            Response::Complete => match action {
                Action::Export => self.notify("Library exported".into()),
                Action::FinishClose => self.complete_close(ui)?,
                Action::Refresh => self.refresh(ui)?,
                Action::Artwork => {
                    self.notify("Cover art updated".into());
                    self.refresh(ui)?;
                    if self.artwork_restart {
                        self.artwork_restart = false;
                        self.start_artwork(ui, paths)?;
                    }
                }
                _ => {}
            },
        }
        Ok(())
    }
    /// What an import really did, and where: one system is opened in the sidebar;
    /// a system no installed core plays is named, so "added" never implies playable.
    fn import_summary(&mut self, ui: &Ui) -> Result<String> {
        let placed = std::mem::take(&mut self.placed);
        let systems: std::collections::BTreeSet<String> =
            placed.iter().map(|(_, system)| system.clone()).collect();
        let mut message = match (placed.as_slice(), systems.len()) {
            ([], _) => String::from("No games were added"),
            ([(title, system)], _) => format!("Added {title} to {}", self.system_name(system)),
            (_, 1) => format!(
                "Added {} games to {}",
                placed.len(),
                self.system_name(&placed[0].1)
            ),
            (_, count) => format!("Added {} games to {count} systems", placed.len()),
        };
        if self.duplicates > 0 {
            message.push_str(&format!(" · {} already in library", self.duplicates));
        }
        if self.failed > 0 {
            message.push_str(&format!(" · {} could not be added", self.failed));
        }
        let (blocked, unplayable): (Vec<&String>, Vec<&String>) = systems
            .iter()
            .filter(|system| !self.playable.contains(*system))
            .partition(|system| crate::launch::licence_blocked(system));
        let blocked: Vec<String> = blocked.iter().map(|s| self.system_name(s)).collect();
        let unplayable: Vec<String> = unplayable.iter().map(|s| self.system_name(s)).collect();
        if !blocked.is_empty() {
            message.push_str(&format!(
                " · {}: emulator licences forbid including one",
                blocked.join(", ")
            ));
        }
        match unplayable.as_slice() {
            [] => {}
            [one] => message.push_str(&format!(" · {one} isn't playable on this device yet")),
            many => message.push_str(&format!(
                " · Not playable on this device yet: {}",
                many.join(", ")
            )),
        }
        if let [system] = systems.iter().collect::<Vec<_>>().as_slice() {
            ui.select_system(system)?;
        }
        // Each batch reports itself; these counts used to run for the whole session.
        self.imported = 0;
        self.duplicates = 0;
        self.failed = 0;
        Ok(message)
    }
    fn inventory(&mut self, inventory: Inventory, ui: &Ui) -> Result<()> {
        self.ready = true;
        self.playable = inventory
            .cores
            .iter()
            .flat_map(|core| core.manifest.supported_systems.iter().cloned())
            .collect();
        self.systems = inventory.systems;
        self.assets = inventory.assets;
        let cores: Vec<CoreRow> = inventory
            .cores
            .into_iter()
            .map(|core| CoreRow {
                id: core.manifest.id,
                name: label(&core.manifest.display_name),
                version: core.manifest.version,
                systems: core
                    .manifest
                    .supported_systems
                    .iter()
                    .map(|id| self.system_name(id))
                    .collect::<Vec<_>>()
                    .join(", "),
            })
            .collect();
        ui.set_cores(&cores)?;
        self.preferences = inventory.settings.preferences;
        self.persisted = inventory.settings.bindings;
        self.apply_preferences(ui);
        self.saved_page(true)?;
        self.screenshot_page(true)?;
        self.bios(inventory.settings.bios, ui)?;
        self.rebuild_bindings(ui)?;
        if !inventory.settings.issues.is_empty() {
            ui.sink().error(&inventory.settings.issues.join("\n"))?;
        }
        // Recovery work is lazy; the primary connection never hashes game files.
        Ok(())
    }
    fn system_name(&self, id: &str) -> String {
        self.systems
            .iter()
            .find(|system| system.id == id)
            .map(|system| system.name.clone())
            .unwrap_or_else(|| id.into())
    }
    fn apply_preferences(&self, ui: &Ui) {
        for (kind, value) in [
            (0, self.preferences.automatic_save_on_close),
            (1, self.preferences.pause_when_inactive),
            (2, self.preferences.hud_auto_hide),
            (3, self.preferences.free_window_shape),
        ] {
            ui.set_preference(kind, value);
        }
    }
    fn bios(&self, entries: Vec<BiosEntry>, ui: &Ui) -> Result<()> {
        let rows = entries
            .into_iter()
            .map(|entry| {
                let (status, installed) = match entry.status {
                    crate::state::BiosStatus::Installed => ("Installed".into(), true),
                    crate::state::BiosStatus::Missing => ("Missing".into(), false),
                    crate::state::BiosStatus::Invalid(reason) => {
                        let wrong = if reason.len() == 32
                            && reason.chars().all(|c| c.is_ascii_hexdigit())
                        {
                            format!("Wrong checksum (MD5 {})", reason.to_ascii_uppercase())
                        } else if reason == "Incorrect file size." {
                            "Wrong size".into()
                        } else {
                            reason.trim_end_matches('.').to_string()
                        };
                        (wrong, false)
                    }
                };
                BiosRow {
                    id: entry.requirement.id(),
                    description: entry.requirement.description,
                    system: self.system_name(&entry.requirement.system_id),
                    filename: entry.requirement.file_name,
                    status,
                    installed,
                }
            })
            .collect::<Vec<_>>();
        ui.set_bios(&rows)
    }
    fn snapshot(&mut self, snapshot: Snapshot, ui: &Ui, paths: &Paths) -> Result<()> {
        if snapshot.generation != self.generation {
            return Ok(());
        }
        if snapshot.offset > 0 && snapshot.offset != self.loaded {
            return self.refresh(ui);
        }
        let rows = snapshot
            .games
            .into_iter()
            .map(|summary| GameRow {
                id: summary.game.id.clone(),
                title: label(summary.game.display_title()),
                system: self.system_name(&summary.game.system_id),
                artwork: summary
                    .game
                    .artwork_path
                    .as_ref()
                    .and_then(|path| paths.artwork().join(path).to_str().map(str::to_owned)),
                rating: summary.game.rating,
                favorite: summary.favorite,
                last_played: summary.last_played.map(date),
                last_played_timestamp: summary.last_played.unwrap_or(0.0),
            })
            .collect::<Vec<_>>();
        if snapshot.offset == 0 {
            ui.set_games(&rows)?;
            self.loaded = rows.len() as u64;
        } else {
            ui.append_games(&rows, usize::try_from(self.loaded)?)?;
            self.loaded += rows.len() as u64;
        }
        self.total = snapshot.total;
        self.page_pending = false;
        ui.set_paging(self.total, self.loaded < self.total);
        ui.set_counts(snapshot.counts.0, snapshot.counts.1, snapshot.counts.2);
        ui.set_systems(
            &self
                .systems
                .iter()
                .map(|system| SidebarRow {
                    id: system.id.clone(),
                    title: system.name.clone(),
                    icon: self
                        .assets
                        .get(&system.id)
                        .and_then(|assets| assets.icon.clone()),
                    count: *snapshot.system_counts.get(&system.id).unwrap_or(&0),
                })
                .collect::<Vec<_>>(),
        )?;
        ui.set_collections(
            &snapshot
                .collections
                .into_iter()
                .map(|collection| SidebarRow {
                    count: *snapshot.collection_counts.get(&collection.id).unwrap_or(&0),
                    id: collection.id,
                    title: label(&collection.name),
                    icon: Some("folder".into()),
                })
                .collect::<Vec<_>>(),
        )?;
        Ok(())
    }
    fn plan(&mut self, plan: Plan, ui: &Ui) -> Result<()> {
        self.play_sequence = self.play_sequence.wrapping_add(1);
        if self.active.is_some() || self.close.is_some() {
            return self.request_close(Close::Next(plan), ui);
        }
        self.prepare_plan(plan, ui)
    }
    fn prepare_plan(&mut self, plan: Plan, ui: &Ui) -> Result<()> {
        match plan {
            Plan::Saved(save) => {
                self.restore_on_start = Some(save.clone());
                self.submit(
                    Owner::Library,
                    Request::PrepareSaved(save),
                    Action::Play(self.play_sequence),
                )?;
            }
            Plan::GameWithCore(game, core) => {
                self.restore_on_start = None;
                self.submit(
                    Owner::Library,
                    Request::PreparePlayWith { game, core },
                    Action::Play(self.play_sequence),
                )?;
            }
            Plan::Game(id) => {
                self.restore_on_start = None;
                self.submit(
                    Owner::Library,
                    Request::PreparePlay(id),
                    Action::Play(self.play_sequence),
                )?;
            }
            Plan::Diagnostic => {
                self.restore_on_start = None;
                self.start_session(
                    Source::Diagnostic,
                    None,
                    None,
                    DIAGNOSTIC_SYSTEM.into(),
                    "Test pattern".into(),
                    Vec::new(),
                    ui,
                )?;
            }
        }
        Ok(())
    }
    /// Opens where the person left off: their quick save when it is the newest
    /// place, the game itself when its own save is newer, and asks when the quick
    /// save is newer than an in-game save. Opening a chosen save never asks.
    fn open_game(&mut self, prepared: PreparedGame, ui: &Ui) -> Result<()> {
        let quick = if self.restore_on_start.is_some() || std::mem::take(&mut self.skip_quick) {
            None
        } else {
            prepared
                .saves
                .iter()
                .find(|save| prepared.slots.get(&save.id) == Some(&Slot::Quick))
                .cloned()
        };
        match (
            opening(quick.as_ref().map(|q| q.timestamp), prepared.hardware_saved),
            quick,
        ) {
            (Opening::QuickSave, Some(quick)) => self.continue_from(prepared, quick, ui),
            (Opening::Ask, Some(quick)) => {
                let detail = format!(
                    "Your quick save from {} is newer than the game's own save.",
                    when(quick.timestamp)
                );
                ui.ask_continue(
                    &prepared.game.id,
                    &label(prepared.game.display_title()),
                    &detail,
                    quick.preview_path.as_deref(),
                )?;
                self.choosing = Some((Box::new(prepared), quick));
                Ok(())
            }
            _ => self.start_game(prepared, ui),
        }
    }
    fn continue_from(&mut self, prepared: PreparedGame, quick: SaveState, ui: &Ui) -> Result<()> {
        if quick.core_identifier == prepared.core.manifest.id {
            self.restore_on_start = Some(quick.id);
            return self.start_game(prepared, ui);
        }
        // Made with another installed core: open the save with that one.
        self.fallback_game = Some(prepared.game.id.clone());
        self.plan(Plan::Saved(quick.id), ui)
    }
    /// A new quick save takes the slot; the one it replaced becomes the previous,
    /// and the previous one before that is gone.
    fn place_quick(&mut self, id: &str, replaced: bool) {
        if replaced {
            if let Some(previous) = self
                .slots
                .iter()
                .find(|(_, slot)| **slot == Slot::Previous)
                .map(|(id, _)| id.clone())
            {
                self.slots.remove(&previous);
                self.saves.retain(|save| save.id != previous);
            }
            for slot in self.slots.values_mut() {
                *slot = Slot::Previous;
            }
        } else {
            self.slots.retain(|_, slot| *slot != Slot::Quick);
        }
        self.slots.insert(id.into(), Slot::Quick);
    }
    fn start_game(&mut self, prepared: PreparedGame, ui: &Ui) -> Result<()> {
        let title = label(prepared.game.display_title());
        let system = prepared.game.system_id;
        let subtitle = format!(
            "{} · {} {}",
            self.system_name(&system),
            prepared.core.manifest.display_name,
            prepared.core.manifest.version
        );
        ui.set_subtitle(&label(&subtitle))?;
        let hardware = self
            .paths
            .as_ref()
            .map(|paths| HardwareSave::for_rom(paths, &prepared.rom));
        self.slots = prepared.slots;
        self.hardware_saved = prepared.hardware_saved;
        self.start_session(
            Source::Installed(Box::new(prepared.core)),
            hardware,
            Some(prepared.rom),
            system,
            title,
            prepared.saves,
            ui,
        )
    }
    #[allow(clippy::too_many_arguments)]
    fn start_session(
        &mut self,
        source: Source,
        hardware: Option<HardwareSave>,
        rom: Option<Rom>,
        system: String,
        title: String,
        saves: Vec<SaveState>,
        ui: &Ui,
    ) -> Result<()> {
        let core = match &source {
            Source::Installed(core) => {
                Some((core.manifest.id.clone(), core.manifest.display_name.clone()))
            }
            _ => None,
        };
        ui.dismiss_launch_prompt();
        self.prompt = None;
        ui.sink().clear_frame();
        // The phone player plays a skinned game in the library window, so the
        // skin goes first: show_game morphs the cover into its screen.
        self.skin = self
            .skins
            .as_ref()
            .and_then(|skins| skins.for_game(&system, rom.as_ref().map(|r| r.file_path.as_path())));
        let handle = self.skin.as_ref().and_then(|id| {
            let definition = self.systems.iter().find(|s| s.id == system);
            self.skins.as_ref()?.game_skin(id, definition)
        });
        self.skin_controls = handle.as_ref().map(|h| h.controls.clone());
        ui.set_skin(handle.as_ref(), self.play_sequence.wrapping_add(1));
        ui.show_game(&title, rom.is_some())?;
        let sink = ui.sink();
        let wake = sink.clone();
        let playback = self.playback.clone();
        let audio = self.audio;
        let session = Session::spawn_with_save(
            source,
            rom.as_ref().map(|rom| rom.file_path.clone()),
            hardware,
            move || Ok(Box::new(NativeOutput::new(sink, playback, audio))),
            move || wake.wake(),
        )?;
        self.play_sequence = self.play_sequence.wrapping_add(1);
        self.active = Some(Active {
            session,
            rom,
            system,
            title,
            generation: self.play_sequence,
            phase: Phase::Starting,
            registered: false,
            played: Duration::ZERO,
            running_since: None,
            stopping: false,
            core,
        });
        self.saves = saves;
        self.show_saves(ui)?;
        self.rebuild_bindings(ui)?;
        if let Some(active) = &self.active {
            ui.set_touch_system(Some(&active.system), active.generation)?;
        }
        Ok(())
    }
    fn save(&mut self, ui: &Ui, name: Option<String>, quick: bool) -> Result<()> {
        if self.serializing.is_some() || self.loading.is_some() || self.state_io {
            return Err(invalid("Wait for the current save or load to finish."));
        }
        let active = self
            .active
            .as_ref()
            .ok_or_else(|| invalid("Open a game before saving."))?;
        let rom = active
            .rom
            .clone()
            .ok_or_else(|| invalid("This session has no library save state."))?;
        let status = active.session.control.status();
        let core = status
            .identifier
            .ok_or_else(|| invalid("The game is still starting."))?;
        let reply = active.session.control.save()?;
        self.serializing = Some(Serialize {
            reply,
            rom,
            core,
            version: status.version,
            preview: ui.capture().ok(),
            name,
            quick,
            generation: active.generation,
        });
        Ok(())
    }
    fn request_close(&mut self, intent: Close, ui: &Ui) -> Result<()> {
        self.play_sequence = self.play_sequence.wrapping_add(1);
        self.capture = None;
        self.release_inputs();
        self.close = Some(intent);
        if self.close_finishing {
            return Ok(());
        }
        if self.active.is_none() {
            return self.finish_close(ui);
        }
        if self.serializing.is_some() || self.loading.is_some() || self.state_io {
            return Ok(());
        }
        let active = self.active.as_ref().unwrap();
        let can_save = active.rom.is_some()
            && !active.stopping
            && matches!(active.phase, Phase::Running | Phase::Paused);
        let running = active.phase == Phase::Running;
        let control = active.session.control.clone();
        let title = active.title.clone();
        match self.close_decision.take() {
            // Ask once; the answer comes back as a game action (5, 6 or 7).
            None if can_save => {
                if self.asking_close.is_some() {
                    return Ok(());
                }
                if running {
                    control.pause(true)?;
                }
                let detail = self.close_detail();
                let quitting = matches!(self.close, Some(Close::Quit));
                self.asking_close = Some(running);
                if let Err(error) = ui.ask_quick_save(&title, &detail, quitting) {
                    self.asking_close = None;
                    self.close = None;
                    return Err(error);
                }
            }
            Some(true) if can_save => {
                if let Err(error) = control
                    .pause(true)
                    .and_then(|_| self.save(ui, Some("Quick Save".into()), true))
                {
                    self.close = None;
                    return Err(error);
                }
            }
            // Don't save, or nothing to save: the game's own save is written as it stops.
            _ => self.stop_game()?,
        }
        Ok(())
    }
    fn close_detail(&self) -> String {
        let quick = self
            .saves
            .iter()
            .find(|save| self.slots.get(&save.id) == Some(&Slot::Quick));
        let mut detail = match quick {
            Some(quick) => format!(
                "This replaces your quick save from {}. That one is kept as your previous quick save.",
                when(quick.timestamp)
            ),
            None => "Next time, you can continue right from here.".into(),
        };
        if self.hardware_saved.is_some() {
            detail.push_str(" Your in-game save is kept either way.");
        }
        detail
    }
    fn stop_game(&mut self) -> Result<()> {
        if let Some(active) = &mut self.active {
            active.stopping = true;
            active.session.control.stop();
        }
        Ok(())
    }
    fn finish_close(&mut self, ui: &Ui) -> Result<()> {
        if self.close.is_none() {
            self.close = Some(Close::Library);
        }
        if let Some(mut active) = self.active.take() {
            if let Some(start) = active.running_since.take() {
                active.played += start.elapsed();
            }
            active.session.stop();
            if let Some(rom) = active.rom {
                self.close_finishing = true;
                self.submit(
                    Owner::Library,
                    Request::AddPlayTime {
                        rom: rom.id,
                        seconds: active.played.as_secs_f64(),
                    },
                    Action::FinishClose,
                )?;
                return Ok(());
            }
        }
        self.complete_close(ui)
    }
    fn complete_close(&mut self, ui: &Ui) -> Result<()> {
        if matches!(self.close, Some(Close::Quit))
            && self
                .pending
                .keys()
                .any(|(owner, _)| *owner == Owner::Library)
        {
            self.close_finishing = true;
            return Ok(());
        }
        self.close_finishing = false;
        self.saves.clear();
        ui.set_touch_system(None, 0)?;
        ui.set_save_states(&[])?;
        ui.sink().clear_frame();
        match self.close.take().unwrap_or(Close::Library) {
            Close::Quit => {
                for worker in [&self.importer, &self.artwork].into_iter().flatten() {
                    worker.cancel();
                }
                ui.quit();
            }
            Close::Next(plan) => {
                ui.show_library();
                self.prepare_plan(plan, ui)?;
            }
            Close::Library => ui.show_library(),
        }
        Ok(())
    }
    fn core_updates(&mut self, ui: &Ui, _paths: &Paths) -> Result<()> {
        if let Some(pending) = &self.serializing {
            match pending.reply.try_recv() {
                Ok(result) => {
                    let pending = self.serializing.take().unwrap();
                    let bytes = match result {
                        Ok(bytes) => bytes,
                        Err(error) => {
                            self.close = None;
                            return Err(error);
                        }
                    };
                    let job = SaveJob {
                        rom: pending.rom,
                        core: pending.core,
                        version: pending.version,
                        bytes,
                        name: pending.name,
                        preview: pending.preview,
                        quick: pending.quick,
                    };
                    if let Err(error) = self.submit(
                        Owner::Library,
                        Request::SaveState(Box::new(job)),
                        Action::Save(pending.generation, pending.quick),
                    ) {
                        self.close = None;
                        return Err(error);
                    }
                    self.state_io = true;
                }
                Err(mpsc::TryRecvError::Disconnected) => {
                    self.serializing = None;
                    self.close = None;
                    return Err(invalid("The game stopped before its state could be saved."));
                }
                Err(mpsc::TryRecvError::Empty) => {}
            }
        }
        if let Some(pending) = &self.loading {
            match pending.reply.try_recv() {
                Ok(result) => {
                    let pending = self.loading.take().unwrap();
                    if let Err(error) = result {
                        self.close = None;
                        return Err(error);
                    }
                    if self
                        .active
                        .as_ref()
                        .is_some_and(|active| active.generation == pending.generation)
                    {
                        self.notify("Saved game loaded".into());
                    }
                    if self.close.is_some() {
                        self.request_close(self.close.clone().unwrap(), ui)?;
                    }
                }
                Err(mpsc::TryRecvError::Disconnected) => {
                    self.loading = None;
                    self.close = None;
                    return Err(invalid(
                        "The game stopped before its save state could be loaded.",
                    ));
                }
                Err(mpsc::TryRecvError::Empty) => {}
            }
        }
        let mut record = None;
        let mut ended = false;
        let mut failure = None;
        let mut start_failure = None;
        if let Some(active) = &mut self.active {
            let status = active.session.control.status();
            if active.phase != status.phase {
                if let Some(start) = active.running_since.take() {
                    active.played += start.elapsed();
                }
                if status.phase == Phase::Running {
                    active.running_since = Some(Instant::now());
                    if !active.registered {
                        active.registered = true;
                        record = active.rom.as_ref().map(|rom| rom.id.clone());
                    }
                }
                active.phase = status.phase.clone();
                ui.set_paused(status.phase == Phase::Paused);
            }
            match status.phase {
                Phase::Stopped => ended = true,
                Phase::Failed(error) => {
                    // A core that refused the game at load gets a prompt, not a banner.
                    if let (false, Some(core), Some(rom)) =
                        (active.registered, &active.core, &active.rom)
                    {
                        start_failure = Some((
                            core.clone(),
                            rom.clone(),
                            active.system.clone(),
                            active.title.clone(),
                        ));
                    }
                    failure = Some(error);
                    ended = true;
                }
                _ => {}
            }
        }
        if let Some(rom) = record {
            self.submit(Owner::Library, Request::RecordPlay(rom), Action::Refresh)?;
        }
        if !ended
            && self
                .active
                .as_ref()
                .is_some_and(|a| a.phase == Phase::Running)
        {
            if let Some(id) = self.restore_on_start.take() {
                self.event(Event::Load(id), ui, _paths)?;
            }
        }
        if ended {
            self.restore_on_start = None;
            self.finish_close(ui)?;
        }
        if let (Some(error), Some(((core_id, core_name), rom, system, title))) =
            (&failure, start_failure)
        {
            return self.start_failed(
                ui, _paths, error, &core_id, &core_name, &rom, &system, &title,
            );
        }
        if let Some(error) = failure {
            return Err(invalid(error));
        }
        Ok(())
    }
    /// The core refused the game: name it, in its words, and offer another installed
    /// core for the system, or the original of a free stand-in the core used.
    #[allow(clippy::too_many_arguments)]
    fn start_failed(
        &mut self,
        ui: &Ui,
        paths: &Paths,
        error: &str,
        core_id: &str,
        core_name: &str,
        rom: &Rom,
        system: &str,
        title: &str,
    ) -> Result<()> {
        let cores = crate::core_registry::scan(paths).unwrap_or_default();
        let alternative = cores.iter().find(|c| {
            c.manifest.id != core_id && c.manifest.supported_systems.iter().any(|s| s == system)
        });
        let requirements = crate::domain::BiosRequirement::bundled()?;
        let stand_ins: Vec<&crate::domain::BiosRequirement> = cores
            .iter()
            .find(|c| c.manifest.id == core_id)
            .map(|core| {
                requirements
                    .iter()
                    .filter(|r| {
                        r.system_id == system
                            && core.ships_system_file(&r.file_name)
                            && crate::state::bios_status(paths, r).ok()
                                != Some(crate::state::BiosStatus::Installed)
                    })
                    .collect()
            })
            .unwrap_or_default();
        let game = PromptGame {
            game_id: rom.game_id.clone(),
            rom_id: Some(rom.id.clone()),
            title: title.into(),
            file_name: rom.file_name.clone(),
            folder: rom
                .file_path
                .parent()
                .map(|p| p.display().to_string())
                .unwrap_or_default(),
            system_name: self.system_name(system),
        };
        let prompt = crate::launch::failure_prompt(
            &game.subject(),
            core_name,
            error,
            alternative.map(|c| (c.manifest.id.as_str(), c.manifest.display_name.as_str())),
            &stand_ins,
        );
        eprintln!("OpenLator: {error}");
        ui.launch_prompt(&prompt, true)?;
        self.prompt = Some(game);
        self.last_prompt = Some(prompt);
        Ok(())
    }
    fn show_saves(&self, ui: &Ui) -> Result<()> {
        // The quick save first, then the one it replaced, then older saves by time.
        let mut saves: Vec<_> = self.saves.iter().collect();
        let rank = |save: &SaveState| match self.slots.get(&save.id) {
            Some(Slot::Quick) => 0,
            Some(Slot::Previous) => 1,
            None => 2,
        };
        saves.sort_by(|a, b| {
            rank(a)
                .cmp(&rank(b))
                .then(b.timestamp.total_cmp(&a.timestamp))
        });
        ui.set_save_states(
            &saves
                .into_iter()
                .map(|state| SaveRow {
                    id: state.id.clone(),
                    name: save_name(state, self.slots.get(&state.id).copied()),
                    timestamp: date(state.timestamp),
                })
                .collect::<Vec<_>>(),
        )
    }
    fn input(&mut self, device: &str, input: &PhysicalInput, value: f32) {
        let Some(active) = &self.active else {
            return;
        };
        if active.stopping {
            return;
        }
        let key = (device.to_owned(), input.clone());
        if value.is_finite() && value != 0.0 {
            if self.held.len() < 1024 || self.held.contains_key(&key) {
                self.held.insert(key, value);
            }
        } else {
            self.held.remove(&key);
        }
        for event in self
            .mapper
            .map(&active.system, device, input, value, active.generation)
        {
            let _ = active.session.control.input_since(
                event.player,
                &event.control,
                event.value,
                self.input_since.unwrap_or_else(Instant::now),
            );
        }
    }
    fn release_inputs(&mut self) {
        self.held.clear();
        if let Some(active) = &self.active {
            for event in self.mapper.release_all(&active.system, active.generation) {
                let _ = active
                    .session
                    .control
                    .input(event.player, &event.control, 0.0);
            }
        }
    }
    fn rebuild_bindings(&mut self, ui: &Ui) -> Result<()> {
        let held = std::mem::take(&mut self.held);
        self.release_inputs();
        let mut devices = vec![DeviceRow {
            id: KEYBOARD.into(),
            name: "Keyboard".into(),
            kind: 0,
            player: 0,
            detail: String::new(),
        }];
        let mut pads = self
            .devices
            .values()
            .filter(|device| device.player >= 0)
            .collect::<Vec<_>>();
        pads.sort_by_key(|device| device.player);
        for device in pads {
            devices.push(DeviceRow {
                id: device.persistent_id(),
                name: label(&device.name),
                kind: 1,
                player: device.player as u32,
                detail: match device.mapping {
                    gamepads::Mapping::Generated => "OpenEmu doesn't know this controller, so it guessed a standard layout. Press each button below to check it.".into(),
                    _ => String::new(),
                },
            });
        }
        let mut defaults = Vec::new();
        for system in &self.systems {
            let controls = Controls::system(system);
            defaults.extend(controls.keyboard(&system.id));
            for device in &devices {
                if device.kind == 1 && device.player < system.player_count {
                    defaults.extend(controls.gamepad(&system.id, &device.id, device.player));
                }
            }
        }
        if self
            .active
            .as_ref()
            .is_some_and(|active| active.system == DIAGNOSTIC_SYSTEM)
        {
            let controls = Controls::diagnostic();
            defaults.extend(controls.keyboard(DIAGNOSTIC_SYSTEM));
            for device in &devices {
                if device.kind == 1 && device.player == 0 {
                    defaults.extend(controls.gamepad(DIAGNOSTIC_SYSTEM, &device.id, 0));
                }
            }
        }
        // Preserve the stored file, but never send obsolete/invalid logical names
        // or out-of-range players from it to a running core.
        let persisted = self
            .persisted
            .iter()
            .filter(|binding| {
                self.systems.iter().any(|system| {
                    system.id == binding.system_id
                        && binding.player < system.player_count
                        && system
                            .controls
                            .iter()
                            .any(|control| control.name == binding.logical_control)
                })
            })
            .cloned()
            .collect::<Vec<_>>();
        self.effective = default_bindings::resolve(defaults.clone(), &persisted);
        if let Some(active) = &self.active {
            if let Some(system) = self
                .systems
                .iter()
                .find(|system| system.id == active.system)
            {
                // Skins can press controls only the controller layout names.
                self.effective
                    .extend(crate::skins::control_names(system).iter().map(|name| {
                        Binding::new(
                            &system.id,
                            0,
                            TOUCH_DEVICE,
                            name,
                            PhysicalInput::GamepadButton { name: name.clone() },
                        )
                    }));
            }
        }
        self.mapper.replace(
            self.effective.clone(),
            self.active
                .as_ref()
                .map_or(self.play_sequence, |active| active.generation),
        );
        for ((device, input), value) in held {
            self.input(&device, &input, value);
        }
        let mut rows = Vec::new();
        for system in &self.systems {
            for device in &devices {
                if device.player >= system.player_count {
                    continue;
                }
                for control in &system.controls {
                    let slot = |binding: &&Binding| {
                        binding.system_id == system.id
                            && binding.device_id == device.id
                            && binding.player == device.player
                            && binding.logical_control == control.name
                    };
                    let current = self.effective.iter().filter(slot).collect::<Vec<_>>();
                    let standard = defaults.iter().filter(slot).collect::<Vec<_>>();
                    let key = |bindings: &[&Binding]| {
                        bindings
                            .iter()
                            .find_map(|binding| match binding.physical_input {
                                PhysicalInput::Keyboard { key_code } => Some(key_code),
                                _ => None,
                            })
                            .unwrap_or(0)
                    };
                    let position = system
                        .controller
                        .as_ref()
                        .and_then(|controller| controller.control_positions.get(&control.name));
                    rows.push(ControlRow {
                        system: system.id.clone(),
                        system_name: label(&system.name),
                        control: control.name.clone(),
                        label: label(&control.label),
                        image: self
                            .assets
                            .get(&system.id)
                            .and_then(|assets| assets.controller.clone()),
                        device: device.id.clone(),
                        device_kind: device.kind,
                        binding_label: binding_labels(&current, ui),
                        default_label: binding_labels(&standard, ui),
                        player_count: system.player_count,
                        player: device.player,
                        key: key(&current),
                        default_key: key(&standard),
                        x: position.map_or(-1.0, |point| point.x),
                        y: position.map_or(-1.0, |point| point.y),
                    });
                }
            }
        }
        ui.set_devices(&devices)?;
        ui.set_controls(&rows)
    }
    fn poll(&mut self, ui: &Ui) -> Result<()> {
        use crate::navigation::Command;
        let route = ui.controller_route();
        let navigating = route == 1
            || (route == 2
                && self
                    .active
                    .as_ref()
                    .is_some_and(|active| active.phase == Phase::Paused));
        if self.routing != Some((route, navigating)) {
            self.release_inputs();
            self.navigation.clear();
            self.routing = Some((route, navigating));
        }
        let Some(gamepads) = &mut self.gamepads else {
            return Ok(());
        };
        let mut events = std::mem::take(&mut self.pad_events);
        if let Err(error) = gamepads.poll(&mut events) {
            let devices = gamepads.devices()?;
            self.release_inputs();
            self.navigation.clear();
            self.capture = None;
            self.pad_slots = Slots::default();
            self.devices = devices
                .into_iter()
                .map(|mut device| {
                    device.player = self
                        .pad_slots
                        .connect(device.instance, &device.identity())
                        .slot
                        .map_or(-1, |slot| slot as i32);
                    (device.instance, device)
                })
                .collect();
            if let Some(gamepads) = &mut self.gamepads {
                for device in self.devices.values() {
                    let _ = gamepads.assign_player(device.instance, -1);
                }
                for device in self.devices.values() {
                    let _ = gamepads.assign_player(device.instance, device.player);
                }
            }
            events.clear();
            self.pad_events = events;
            self.rebuild_bindings(ui)?;
            return Err(error);
        }
        let mut changed = false;
        let mut assignments = Vec::new();
        for event in events.drain(..) {
            match event {
                gamepads::Event::Device { kind, mut device } => {
                    if let Some(previous) = self.devices.get(&device.instance) {
                        let previous = previous.persistent_id();
                        self.held.retain(|(id, _), _| *id != previous);
                    }
                    self.navigation.clear();
                    self.capture = None;
                    if kind == raw_device::DISCONNECTED {
                        self.devices.remove(&device.instance);
                        self.chord.forget(device.instance);
                        self.pad_left(&device)?;
                    } else if kind == raw_device::CONNECTED {
                        let joined = self.pad_slots.connect(device.instance, &device.identity());
                        let player = joined.slot.map_or(-1, |slot| slot as i32);
                        if player != device.player {
                            assignments.push((device.instance, player));
                            device.player = player;
                        }
                        self.pad_joined(&device, joined.resume)?;
                        self.devices.insert(device.instance, device);
                    } else if let Some(known) = self.devices.get_mut(&device.instance) {
                        // Remapped, or our own player change echoed back: the
                        // slot table stays the authority for the player.
                        device.player = self
                            .pad_slots
                            .slot_of(device.instance)
                            .map_or(-1, |slot| slot as i32);
                        *known = device;
                    }
                    if self.devices.values().any(|device| device.player == 0) {
                        self.held.retain(|(id, _), _| id != TOUCH_DEVICE);
                    }
                    changed = true;
                }
                gamepads::Event::Button {
                    instance,
                    button,
                    pressed,
                    ..
                } => {
                    let Some(device) = self.devices.get(&instance) else {
                        continue;
                    };
                    let Some(name) = gamepads::button_name(button) else {
                        continue;
                    };
                    let id = device.persistent_id();
                    let input = PhysicalInput::GamepadButton { name: name.into() };
                    if route == 0 {
                        continue;
                    }
                    if pressed
                        && self
                            .capture
                            .as_ref()
                            .is_some_and(|target| target.device == id)
                    {
                        self.bind_capture(input)?;
                        continue;
                    }
                    if self.capture.is_some() {
                        continue;
                    }
                    if navigating {
                        let direction = match name {
                            "dpad_up" => Some(Command::Up),
                            "dpad_down" => Some(Command::Down),
                            "dpad_left" => Some(Command::Left),
                            "dpad_right" => Some(Command::Right),
                            _ => None,
                        };
                        if let Some(command) = direction {
                            if pressed {
                                if let Some(command) = self.navigation.press(
                                    &id,
                                    button as u8,
                                    command,
                                    Instant::now(),
                                ) {
                                    ui.navigate(command);
                                }
                            } else {
                                self.navigation.release(&id, button as u8);
                            }
                        } else if pressed {
                            match name {
                                "south" => {
                                    ui.navigate(Command::Activate);
                                }
                                "east" | "back" => {
                                    ui.navigate(Command::Back);
                                }
                                "guide" | "start" => {
                                    ui.navigate(Command::Menu);
                                }
                                "left_shoulder" => {
                                    ui.navigate(Command::Previous);
                                }
                                "right_shoulder" => {
                                    ui.navigate(Command::Next);
                                }
                                _ => {}
                            }
                        }
                    } else if name == "guide" && pressed {
                        self.release_inputs();
                        if let Some(active) = &self.active {
                            active.session.control.pause(true)?;
                        }
                    } else {
                        // Pads without Guide: Select+Start together opens the
                        // menu; Start alone stays a game button.
                        let chord = device.capabilities & gamepads::HAS_GUIDE == 0
                            && self.chord.press(instance, name, pressed);
                        if chord {
                            self.release_inputs();
                            if let Some(active) = &self.active {
                                active.session.control.pause(true)?;
                            }
                        } else {
                            self.input(&id, &input, if pressed { 1.0 } else { 0.0 });
                        }
                    }
                }
                gamepads::Event::Axis {
                    instance,
                    axis,
                    value,
                    ..
                } => {
                    let Some(device) = self.devices.get(&instance) else {
                        continue;
                    };
                    let Some(name) = gamepads::axis_name(axis) else {
                        continue;
                    };
                    let id = device.persistent_id();
                    let value = gamepads::axis_value(value);
                    if route == 0 {
                        continue;
                    }
                    if value.abs() > 0.55
                        && self
                            .capture
                            .as_ref()
                            .is_some_and(|target| target.device == id)
                    {
                        self.bind_capture(PhysicalInput::GamepadAxis {
                            name: name.into(),
                            direction: if value > 0.0 {
                                Direction::Positive
                            } else {
                                Direction::Negative
                            },
                        })?;
                        continue;
                    }
                    if self.capture.is_some() {
                        continue;
                    }
                    if navigating {
                        if name == "left_x" || name == "left_y" {
                            let source = 32 + axis as u8;
                            if value.abs() < 0.4 {
                                self.navigation.release(&id, source);
                            } else if value.abs() >= 0.65 {
                                let command = match (name, value > 0.0) {
                                    ("left_x", true) => Command::Right,
                                    ("left_x", false) => Command::Left,
                                    (_, true) => Command::Down,
                                    (_, false) => Command::Up,
                                };
                                if let Some(command) =
                                    self.navigation.press(&id, source, command, Instant::now())
                                {
                                    ui.navigate(command);
                                }
                            }
                        }
                    } else {
                        for direction in [Direction::Positive, Direction::Negative] {
                            self.input(
                                &id,
                                &PhysicalInput::GamepadAxis {
                                    name: name.into(),
                                    direction,
                                },
                                value,
                            );
                        }
                    }
                }
            }
        }
        self.pad_events = events;
        if let Some(gamepads) = &mut self.gamepads {
            // Clear first so two pads trading places never share a player.
            for (instance, _) in &assignments {
                gamepads.assign_player(*instance, -1)?;
            }
            for (instance, player) in assignments {
                // SDL also lights the player number on pads that have one.
                gamepads.assign_player(instance, player)?;
            }
        }
        if self.active.is_none() && self.pad_slots.waiting() {
            self.pad_slots.release_waiting();
        }
        self.drive_rumble();
        self.offer_setup(ui)?;
        if navigating && route != 0 {
            if let Some(command) = self.navigation.repeat(Instant::now()) {
                ui.navigate(command);
            }
        }
        if changed {
            self.rebuild_bindings(ui)?;
            ui.set_poll_interval(if self.devices.is_empty() { 100 } else { 16 });
            self.status(ui)?;
        }
        Ok(())
    }
    /// What the running game is doing, for the slot table.
    fn slot_game(&self) -> Game {
        let Some(active) = &self.active else {
            return Game::None;
        };
        match active.phase {
            Phase::Running if !active.stopping => Game::Running(
                self.systems
                    .iter()
                    .find(|system| system.id == active.system)
                    .map_or(1, |system| system.player_count),
            ),
            Phase::Paused => Game::Paused,
            _ => Game::None,
        }
    }
    fn pad_joined(&mut self, device: &Device, resume: bool) -> Result<()> {
        let name = label(&device.name);
        let message = match u32::try_from(device.player) {
            Ok(slot) => format!("{name} connected · Player {}", slot + 1),
            Err(_) => format!("{name} connected"),
        };
        if resume {
            if let Some(active) = &self.active {
                active.session.control.pause(false)?;
            }
        }
        self.notify(message);
        if device.mapping == gamepads::Mapping::Generated
            && !device.guid.is_empty()
            && !self
                .preferences
                .controller_setup_offered
                .contains(&device.guid)
            && !self
                .setup_offers
                .iter()
                .any(|(_, _, guid)| *guid == device.guid)
        {
            self.setup_offers
                .push_back((device.persistent_id(), name, device.guid.clone()));
        }
        Ok(())
    }
    fn pad_left(&mut self, device: &Device) -> Result<()> {
        let game = self.slot_game();
        let Some(gone) = self.pad_slots.disconnect(device.instance, game) else {
            return Ok(());
        };
        self.rumbling.remove(&gone.slot);
        if gone.pause {
            self.release_inputs();
            if let Some(active) = &self.active {
                active.session.control.pause(true)?;
            }
            self.notify("Controller disconnected".into());
        } else {
            self.notify(format!("{} disconnected", label(&device.name)));
        }
        Ok(())
    }
    /// Settings → Controls moved a pad to another player; it swaps with the pad there.
    fn move_controller(&mut self, id: &str, player: u32, ui: &Ui) -> Result<()> {
        let Some(instance) = self
            .devices
            .values()
            .find(|device| device.persistent_id() == id)
            .map(|device| device.instance)
        else {
            return Ok(());
        };
        let changes = self.pad_slots.assign(instance, player);
        if changes.is_empty() {
            return Ok(());
        }
        self.release_inputs();
        self.capture = None;
        if let Some(gamepads) = &mut self.gamepads {
            for (instance, slot) in &changes {
                gamepads.assign_player(*instance, slot.map_or(-1, |slot| slot as i32))?;
            }
        }
        for (instance, _) in changes {
            if let Some(device) = self.devices.get_mut(&instance) {
                device.player = self
                    .pad_slots
                    .slot_of(instance)
                    .map_or(-1, |slot| slot as i32);
            }
        }
        self.rumbling.clear();
        self.rebuild_bindings(ui)
    }
    /// Sends each player port's rumble to the pad in that slot, renewing a
    /// lasting effect; motors stop whenever the game is not running.
    fn drive_rumble(&mut self) {
        const LENGTH: u32 = 2000;
        const RENEW: Duration = Duration::from_millis(1000);
        let running = self
            .active
            .as_ref()
            .is_some_and(|active| active.phase == Phase::Running && !active.stopping);
        if self.active.is_none() {
            self.playback.clear_rumble();
        }
        let Some(gamepads) = &mut self.gamepads else {
            return;
        };
        let now = Instant::now();
        for port in 0..crate::media::RUMBLE_PORTS as u32 {
            let wanted = if running {
                self.playback.rumble(port)
            } else {
                (0, 0)
            };
            let sent = self.rumbling.get(&port).copied();
            let renew = sent.is_some_and(|(strong, weak, at)| {
                (strong, weak) == wanted && wanted != (0, 0) && now.duration_since(at) >= RENEW
            });
            if sent.map(|(strong, weak, _)| (strong, weak)) == Some(wanted) && !renew {
                continue;
            }
            if sent.is_none() && wanted == (0, 0) {
                continue;
            }
            if let Some(instance) = self.pad_slots.instance_in(port) {
                // SDL's low-frequency motor is the strong one.
                let _ = gamepads.rumble(instance, wanted.0, wanted.1, LENGTH);
            }
            if wanted == (0, 0) {
                self.rumbling.remove(&port);
            } else {
                self.rumbling.insert(port, (wanted.0, wanted.1, now));
            }
        }
    }
    /// One "Set Up Buttons" offer per unknown pad, over the library, never mid-game.
    fn offer_setup(&mut self, ui: &Ui) -> Result<()> {
        if self.active.is_some() || self.prompt.is_some() {
            return Ok(());
        }
        let Some((id, name, guid)) = self.setup_offers.pop_front() else {
            return Ok(());
        };
        if !self.devices.values().any(|device| device.guid == guid) {
            return Ok(());
        }
        let id = self
            .devices
            .values()
            .find(|device| device.guid == guid)
            .map_or(id, |device| device.persistent_id());
        ui.launch_prompt(
            &crate::launch::Prompt {
                title: "Set up this controller?".into(),
                message: format!(
                    "OpenEmu doesn't know {name} yet, so it guessed a standard layout. Check its buttons once so every game gets them right."
                ),
                problem: None,
                action_label: "Set Up Buttons".into(),
                action: crate::launch::PromptAction::Controls,
                identifier: id,
            },
            true,
        )?;
        self.submit(
            Owner::Library,
            Request::ControllerOffered(guid),
            Action::ControllerOffered,
        )?;
        Ok(())
    }
    fn bind_capture(&mut self, input: PhysicalInput) -> Result<()> {
        let Some(target) = self.capture.take() else {
            return Ok(());
        };
        self.submit(
            Owner::Library,
            Request::Bind {
                system: target.system,
                player: target.player,
                device: target.device,
                control: target.control,
                input,
            },
            Action::Binding,
        )?;
        Ok(())
    }
}
/// oe_sdl_gamepad_device_event values.
mod raw_device {
    pub const CONNECTED: i32 = crate::native_raw::OE_SDL_GAMEPAD_DEVICE_CONNECTED;
    pub const DISCONNECTED: i32 = crate::native_raw::OE_SDL_GAMEPAD_DEVICE_DISCONNECTED;
}
fn label(value: &str) -> String {
    value.replace('\0', "�")
}
#[derive(Debug, PartialEq, Eq)]
enum Opening {
    /// Boot the game; it reads its own save, if it has one.
    Boot,
    QuickSave,
    /// The quick save is newer than an in-game save: let the person choose.
    Ask,
}
/// A quick save made within this long of the game's own save is the same place.
const SAME_PLACE: f64 = 60.0;
fn opening(quick: Option<f64>, hardware: Option<f64>) -> Opening {
    match (quick, hardware) {
        (None, _) => Opening::Boot,
        (Some(_), None) => Opening::QuickSave,
        (Some(quick), Some(hardware)) if quick > hardware + SAME_PLACE => Opening::Ask,
        (Some(quick), Some(hardware)) if quick >= hardware => Opening::QuickSave,
        _ => Opening::Boot,
    }
}
fn save_name(state: &SaveState, slot: Option<Slot>) -> String {
    match slot {
        Some(Slot::Quick) => "Quick save".into(),
        Some(Slot::Previous) => "Previous quick save".into(),
        None => label(state.name.as_deref().unwrap_or("Saved game")),
    }
}
/// "today at 10:30 AM", "yesterday at 9:05 PM", "Nov 3 at 4:00 PM".
fn when(value: f64) -> String {
    use chrono::{Datelike, Local};
    let Some(date) = chrono::DateTime::from_timestamp(value as i64, 0) else {
        return String::new();
    };
    let date = date.with_timezone(&Local);
    let today = Local::now().date_naive();
    // A no-break space keeps "10:30 AM" on one line in the sheets.
    let time = date.format("%-I:%M\u{a0}%p");
    if date.date_naive() == today {
        format!("today at {time}")
    } else if today.pred_opt() == Some(date.date_naive()) {
        format!("yesterday at {time}")
    } else if date.year() == today.year() {
        format!("{} at {time}", date.format("%b %-d"))
    } else {
        format!("{} at {time}", date.format("%b %-d, %Y"))
    }
}
fn date(value: f64) -> String {
    if !value.is_finite() {
        return String::new();
    }
    chrono::DateTime::from_timestamp(value as i64, 0)
        .map(|date| {
            date.with_timezone(&chrono::Local)
                .format("%b %-d, %Y · %-I:%M %p")
                .to_string()
        })
        .unwrap_or_default()
}
fn binding_labels(bindings: &[&Binding], ui: &Ui) -> String {
    let mut labels = Vec::new();
    for binding in bindings {
        let label = match &binding.physical_input {
            PhysicalInput::Keyboard { key_code: 0 } => "Not Assigned".into(),
            PhysicalInput::Keyboard { key_code } => ui.key_label(*key_code),
            PhysicalInput::GamepadButton { name } | PhysicalInput::GamepadHat { name } => {
                name.replace('_', " ")
            }
            PhysicalInput::GamepadAxis { name, direction } => format!(
                "{} {}",
                name.replace('_', " "),
                if *direction == Direction::Positive {
                    "+"
                } else {
                    "−"
                }
            ),
        };
        if !labels.contains(&label) {
            labels.push(label);
        }
    }
    if labels.is_empty() {
        "Not Assigned".into()
    } else {
        labels.join(" / ")
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn opening_continues_from_the_newest_place_and_asks_only_when_they_differ() {
        assert_eq!(opening(None, None), Opening::Boot);
        assert_eq!(opening(None, Some(100.0)), Opening::Boot);
        // No in-game save (or none on this system): the quick save is where you left off.
        assert_eq!(opening(Some(100.0), None), Opening::QuickSave);
        // The game's own save is newer: boot; the game loads it.
        assert_eq!(opening(Some(100.0), Some(500.0)), Opening::Boot);
        // Quick saved right after saving in the game: the same place, no question.
        assert_eq!(opening(Some(130.0), Some(100.0)), Opening::QuickSave);
        // Quick saved well after the last in-game save: ask.
        assert_eq!(opening(Some(1000.0), Some(100.0)), Opening::Ask);
    }
    // This driver forwards real GTK callbacks to the production controller.
    // Its only special behavior is issuing a bounded sequence of user intents.
    struct Driver {
        application: Rc<Application>,
        ui: RefCell<Weak<Ui>>,
        step: Cell<u32>,
        game: RefCell<Option<String>>,
        hotplug_checked: Cell<bool>,
        touch_checked: Cell<bool>,
        started: Cell<Option<Instant>>,
    }
    impl Driver {
        fn advance(&self) {
            let ui = self.ui.borrow().upgrade().unwrap();
            // Portal discovery during GTK initialization is outside this
            // controller deadline. Stop cleanly if an action fails to progress.
            let started = self.started.get().unwrap_or_else(|| {
                let now = Instant::now();
                self.started.set(Some(now));
                now
            });
            if started.elapsed() >= Duration::from_secs(20) {
                eprintln!("controller timed out at step {}", self.step.get());
                ui.quit();
                return;
            }
            let application = &self.application;
            if self.step.get() == 1
                && application.session_phase() == Some(Phase::Running)
                && ui.capture().is_ok()
                && !self.hotplug_checked.replace(true)
            {
                let mut state = application.state.borrow_mut();
                let key = PhysicalInput::Keyboard { key_code: 0xff52 };
                state.input(KEYBOARD, &key, 1.0);
                let device = Device {
                    instance: u32::MAX,
                    player: 0,
                    vendor: 0,
                    product: 0,
                    version: 0,
                    name: "Synthetic hotplug probe".into(),
                    ..Default::default()
                };
                let id = device.persistent_id();
                state.devices.insert(device.instance, device);
                state.rebuild_bindings(&ui).unwrap();
                let generation = state.active.as_ref().unwrap().generation;
                let events = state.mapper.map(
                    DIAGNOSTIC_SYSTEM,
                    &id,
                    &PhysicalInput::GamepadButton {
                        name: "dpad_up".into(),
                    },
                    0.0,
                    generation,
                );
                assert!(
                    events
                        .iter()
                        .any(|event| event.control == "TestUp" && event.value == 1.0),
                    "hotplug released a keyboard-held direction"
                );
                state.input(KEYBOARD, &key, 0.0);
                state.devices.remove(&u32::MAX);
                state.rebuild_bindings(&ui).unwrap();
            }
            if self.step.get() == 10
                && application.session_phase() == Some(Phase::Running)
                && !self.touch_checked.replace(true)
            {
                let mut state = application.state.borrow_mut();
                let active = state.active.as_ref().unwrap();
                let generation = active.generation;
                let system = active.system.clone();
                let control = state
                    .systems
                    .iter()
                    .find(|definition| definition.id == system)
                    .unwrap()
                    .controls
                    .iter()
                    .find(|control| control.label == "Up")
                    .unwrap()
                    .name
                    .clone();
                let key = PhysicalInput::Keyboard { key_code: 0xff52 };
                let touch = PhysicalInput::GamepadButton {
                    name: control.clone(),
                };
                state.input(KEYBOARD, &key, 1.0);
                state
                    .event(
                        Event::Touch {
                            generation,
                            control: control.clone(),
                            pressed: true,
                        },
                        &ui,
                        &application.config.paths,
                    )
                    .unwrap();
                state
                    .event(
                        Event::Touch {
                            generation,
                            control: control.clone(),
                            pressed: false,
                        },
                        &ui,
                        &application.config.paths,
                    )
                    .unwrap();
                assert!(
                    state
                        .mapper
                        .map(&system, TOUCH_DEVICE, &touch, 0.0, generation)
                        .iter()
                        .any(|event| event.control == control && event.value == 1.0),
                    "touch release cleared a keyboard-held control"
                );
                state.input(KEYBOARD, &key, 0.0);
                state
                    .event(
                        Event::Touch {
                            generation: generation.wrapping_sub(1),
                            control: control.clone(),
                            pressed: true,
                        },
                        &ui,
                        &application.config.paths,
                    )
                    .unwrap();
                assert!(
                    state
                        .mapper
                        .map(&system, KEYBOARD, &key, 0.0, generation)
                        .iter()
                        .all(|event| event.value == 0.0),
                    "stale touch session altered current input"
                );
                state.release_inputs();
            }
            let state = application.state.borrow();
            let phase = state.active.as_ref().map(|active| active.phase.clone());
            let event = match self.step.get() {
                0 if state.ready && !state.page_pending => Some(Event::Diagnostic),
                1 if phase == Some(Phase::Running) && ui.capture().is_ok() => {
                    Some(Event::Pause(true))
                }
                2 if phase == Some(Phase::Paused) => Some(Event::Reset),
                3 if phase == Some(Phase::Paused) => Some(Event::Pause(false)),
                // The earlier capture was picked up at launch.
                4 if phase == Some(Phase::Running)
                    && ui.capture().is_ok()
                    && ui.screenshot_count() == 1 =>
                {
                    Some(Event::Screenshot)
                }
                // The capture is in the Screenshots view straight away, and is a frame.
                5 if state.notice == "Screenshot saved"
                    && !state.shots_pending
                    && ui.screenshot_count() == 2 =>
                {
                    let library =
                        crate::repository::Library::open(&application.config.paths.database())
                            .unwrap();
                    let (_, shots) = library.screenshot_page(1, 0).unwrap();
                    let png = std::ffi::CString::new(
                        shots[0].shot.file_path.to_string_lossy().into_owned(),
                    )
                    .unwrap();
                    // SAFETY: plain C query; the path outlives the call.
                    let flat = unsafe { crate::native_raw::oe_linux_ui_png_is_flat(png.as_ptr()) };
                    assert_eq!(flat, 0, "the screenshot is one flat colour");
                    Some(Event::CloseGame)
                }
                6 if state.active.is_none() => Some(Event::Export(
                    application
                        .config
                        .paths
                        .data
                        .join("integration-export.json"),
                )),
                7 if state.notice == "Library exported" => Some(Event::Preference {
                    kind: 2,
                    active: false,
                }),
                8 if !state.preferences.hud_auto_hide => Some(Event::Import {
                    path: application.config.paths.data.join("synthetic-input.nes"),
                    origin: 0,
                }),
                9 if state.loaded == 1 && !state.importing && !state.page_pending => {
                    let library =
                        crate::repository::Library::open(&application.config.paths.database())
                            .unwrap();
                    let game = library
                        .game_summaries(&Filter::default(), 1, 0)
                        .unwrap()
                        .remove(0)
                        .game
                        .id;
                    self.game.replace(Some(game.clone()));
                    Some(Event::Play(game))
                }
                10 if phase == Some(Phase::Running) && ui.capture().is_ok() => Some(Event::Save),
                11 if state.saves.len() == 1 && !state.state_io => Some(Event::Pause(true)),
                12 if phase == Some(Phase::Paused) => Some(Event::Load(state.saves[0].id.clone())),
                13 if state.notice == "Saved game loaded" && state.loading.is_none() => {
                    Some(Event::CloseGame)
                }
                // A running game with a library file asks before it closes.
                14 if state.asking_close.is_some() && phase == Some(Phase::Paused) => {
                    Some(Event::GameAction {
                        id: String::new(),
                        kind: 6,
                        value: 0,
                    })
                }
                // Queue a durable write immediately before quit. The quit path
                // must await it instead of cancelling the connection owner.
                15 if state.active.is_none() && !state.saved_pending && state.saved_loaded == 2 => {
                    assert_eq!(state.saved_targets.len(), 2);
                    assert_eq!(
                        state
                            .slots
                            .values()
                            .filter(|slot| **slot == Slot::Quick)
                            .count(),
                        1
                    );
                    Some(Event::Load(
                        state.saved_targets.keys().next().unwrap().clone(),
                    ))
                }
                16 if phase == Some(Phase::Running)
                    && state.restore_on_start.is_none()
                    && !state.state_io
                    && state.loading.is_none()
                    && state.notice == "Saved game loaded" =>
                {
                    Some(Event::CloseGame)
                }
                // Cancel keeps playing; then close without a quick save.
                17 if state.asking_close.is_some() => Some(Event::GameAction {
                    id: String::new(),
                    kind: 7,
                    value: 0,
                }),
                18 if state.asking_close.is_none() && phase == Some(Phase::Running) => {
                    assert!(state.close.is_none());
                    Some(Event::CloseGame)
                }
                19 if state.asking_close.is_some() => Some(Event::GameAction {
                    id: String::new(),
                    kind: 5,
                    value: 0,
                }),
                20 if state.active.is_none() => Some(Event::Diagnostic),
                21 if phase == Some(Phase::Running)
                    && state
                        .active
                        .as_ref()
                        .is_some_and(|active| active.system == DIAGNOSTIC_SYSTEM) =>
                {
                    Some(Event::NewCollection("Quit persistence fixture".into()))
                }
                22 => Some(Event::Quit),
                _ => None,
            };
            drop(state);
            if let Some(event) = event {
                eprintln!("controller integration step {}", self.step.get());
                self.step.set(self.step.get() + 1);
                application.post(event);
            }
        }
    }
    impl Delegate for Driver {
        fn event(&self, event: Event) {
            self.application.event(event);
        }
        fn dispatch(&self) {
            self.application.dispatch();
            self.advance();
        }
        fn poll(&self, time: f64) {
            self.application.poll(time);
            self.advance();
        }
        fn key_is_bound(&self, key: u32) -> bool {
            self.application.key_is_bound(key)
        }
    }
    #[test]
    #[ignore = "requires isolated XDG, Xvfb and a session bus; Scripts/test-rust-application.sh"]
    fn controller_runs_real_ui_core_workers_and_durable_quit() -> Result<()> {
        let config = Config {
            application_id: "io.github.nmcmil.OpenLator.RustControllerDiagnostic".into(),
            audio: false,
            ..Config::current()?
        };
        std::fs::create_dir_all(&config.paths.data)?;
        std::fs::write(
            config.paths.data.join("synthetic-input.nes"),
            b"OpenEmu synthetic controller fixture; no game code.",
        )?;
        // A capture already in the folder with no library record: launch picks it up.
        std::fs::create_dir_all(config.paths.screenshots())?;
        std::fs::write(
            config.paths.screenshots().join("Earlier capture.png"),
            b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x00\x02\x00\x00\x00\x02\x08\x02\x00\x00\x00\xfd\xd4\x9a\x73\x00\x00\x00\x0fIDAT\x78\x9c\x63\xf8\xcf\x00\x04\x10\x02\x08\x00\x20\xee\x05\xfb\xf5\x2b\xe9\xca\x00\x00\x00\x00IEND\xae\x42\x60\x82",
        )?;
        let application = Rc::new(Application {
            config,
            ui: RefCell::new(Weak::new()),
            state: RefCell::new(State::default()),
            events: RefCell::new(VecDeque::new()),
            touch_since: Cell::new(None),
            overflow: Cell::new(false),
        });
        let driver = Rc::new(Driver {
            application: application.clone(),
            ui: RefCell::new(Weak::new()),
            step: Cell::new(0),
            game: RefCell::new(None),
            hotplug_checked: Cell::new(false),
            touch_checked: Cell::new(false),
            started: Cell::new(None),
        });
        let ui = Rc::new(Ui::new(&application.config.application_id, driver.clone())?);
        driver.ui.replace(Rc::downgrade(&ui));
        application.ui.replace(Rc::downgrade(&ui));
        assert_eq!(application.run(&ui, &["controller-integration".into()])?, 0);
        assert_eq!(driver.step.get(), 23);
        assert!(driver.hotplug_checked.get());
        assert!(driver.touch_checked.get());
        let paths = &application.config.paths;
        let library = crate::repository::Library::open(&paths.database())?;
        assert!(
            library
                .collections()?
                .iter()
                .any(|collection| collection.name == "Quit persistence fixture")
        );
        assert_eq!(std::fs::read_dir(paths.screenshots())?.count(), 2);
        assert_eq!(library.screenshot_page(10, 0)?.0, 2);
        // Quick save, then "Save" on close replaced it (the first is the previous);
        // the second close chose Don't save.
        assert_eq!(library.saves(None)?.len(), 2);
        let game = driver.game.borrow();
        let rom = library.rom_for_game(game.as_ref().unwrap())?.unwrap();
        assert_eq!(rom.play_count, 2);
        assert!(rom.play_time > 0.0);
        assert_eq!(
            std::fs::read(paths.data.join("synthetic-input.nes"))?,
            b"OpenEmu synthetic controller fixture; no game code."
        );
        let export: serde_json::Value =
            serde_json::from_slice(&std::fs::read(paths.data.join("integration-export.json"))?)?;
        assert!(export.is_object());
        assert!(
            !crate::preferences::Store::load(&paths.config.join("preferences.json"))?
                .snapshot()
                .hud_auto_hide
        );
        eprintln!(
            "Rust app: saved-library close/reopen/restore, real controller startup, diagnostic core, pause/reset/resume, screenshot shown in its view, export, preferences, import, installed-core play, save/load, autosave, play-time and durable quit passed"
        );
        Ok(())
    }

    /// Drives the production controller with SDL virtual pads: plug in, play,
    /// rumble, unplug mid-game (pause), replug (resume), an unknown pad's
    /// one-time setup offer, then quit.
    struct PadDriver {
        application: Rc<Application>,
        ui: RefCell<Weak<Ui>>,
        step: Cell<u32>,
        pad: Cell<u32>,
        unknown: Cell<u32>,
        started: Cell<Option<Instant>>,
    }
    impl PadDriver {
        fn advance(&self) {
            let ui = self.ui.borrow().upgrade().unwrap();
            let started = self.started.get().unwrap_or_else(Instant::now);
            self.started.set(Some(started));
            if started.elapsed() >= Duration::from_secs(30) {
                eprintln!("pad driver timed out at step {}", self.step.get());
                ui.quit();
                return;
            }
            let application = &self.application;
            let mut state = application.state.borrow_mut();
            let phase = state.active.as_ref().map(|active| active.phase.clone());
            let pad = self.pad.get();
            let advanced = match self.step.get() {
                0 if state.ready && !state.page_pending && state.gamepads.is_some() => {
                    drop(state);
                    application.post(Event::Diagnostic);
                    true
                }
                1 if phase == Some(Phase::Running) => {
                    let gamepads = state.gamepads.as_mut().unwrap();
                    self.pad.set(
                        gamepads
                            .attach_virtual("Xbox Wireless Controller", 0x045e, 0x0b13, true)
                            .unwrap(),
                    );
                    true
                }
                2 if state
                    .devices
                    .get(&pad)
                    .is_some_and(|device| device.player == 0) =>
                {
                    assert_eq!(
                        state.notice,
                        "Xbox Wireless Controller connected · Player 1"
                    );
                    assert_eq!(state.pad_slots.slot_of(pad), Some(0));
                    let id = state.devices[&pad].persistent_id();
                    let generation = state.active.as_ref().unwrap().generation;
                    let up = PhysicalInput::GamepadButton {
                        name: "dpad_up".into(),
                    };
                    assert!(
                        !state
                            .mapper
                            .map(DIAGNOSTIC_SYSTEM, &id, &up, 1.0, generation)
                            .is_empty(),
                        "the new pad drives Player 1"
                    );
                    let gamepads = state.gamepads.as_mut().unwrap();
                    assert!(gamepads.press_virtual(pad, 11, true));
                    // A core asking Player 1's motors to run.
                    state.playback.set_rumble(0, 0x8000, 0x4000);
                    true
                }
                3 => {
                    let rumble = state.gamepads.as_mut().unwrap().virtual_rumble(pad);
                    if rumble != Some((0x8000, 0x4000)) {
                        false
                    } else {
                        if ui.controller_route() == 2 {
                            let id = state.devices[&pad].persistent_id();
                            assert!(state.held.keys().any(|(device, input)| *device == id
                                && *input
                                    == PhysicalInput::GamepadButton {
                                        name: "dpad_up".into()
                                    }));
                        } else {
                            eprintln!(
                                "player window not focused under Xvfb; button routing checked via the mapper"
                            );
                        }
                        let gamepads = state.gamepads.as_mut().unwrap();
                        gamepads.press_virtual(pad, 11, false);
                        assert!(gamepads.detach_virtual(pad));
                        true
                    }
                }
                4 if phase == Some(Phase::Paused) && state.devices.is_empty() => {
                    assert_eq!(state.notice, "Controller disconnected");
                    assert!(state.pad_slots.waiting() && state.pad_slots.paused_for_pad());
                    let gamepads = state.gamepads.as_mut().unwrap();
                    assert_eq!(gamepads.virtual_rumble(pad), None);
                    self.pad.set(
                        gamepads
                            .attach_virtual("Xbox Wireless Controller", 0x045e, 0x0b13, true)
                            .unwrap(),
                    );
                    true
                }
                5 if phase == Some(Phase::Running) && state.devices.contains_key(&pad) => {
                    assert_eq!(state.devices[&pad].player, 0);
                    assert!(!state.pad_slots.waiting());
                    let gamepads = state.gamepads.as_mut().unwrap();
                    self.unknown.set(
                        gamepads
                            .attach_virtual("Generic USB Joystick", 0x0079, 0x0011, false)
                            .unwrap(),
                    );
                    true
                }
                6 if state
                    .devices
                    .get(&self.unknown.get())
                    .is_some_and(|device| device.player == 1) =>
                {
                    let unknown = &state.devices[&self.unknown.get()];
                    assert_eq!(unknown.mapping, gamepads::Mapping::Generated);
                    assert_eq!(state.notice, "Generic USB Joystick connected · Player 2");
                    // Offered only once back in the library.
                    assert_eq!(state.setup_offers.len(), 1);
                    drop(state);
                    application.post(Event::CloseGame);
                    true
                }
                7 if state.active.is_none() && state.setup_offers.is_empty() => true,
                8 if !state
                    .pending
                    .values()
                    .any(|action| matches!(action, Action::ControllerOffered)) =>
                {
                    let guid = state.devices[&self.unknown.get()].guid.clone();
                    assert!(state.preferences.controller_setup_offered.contains(&guid));
                    // Unplugging in the library never pauses anything.
                    let gamepads = state.gamepads.as_mut().unwrap();
                    assert!(gamepads.detach_virtual(self.unknown.get()));
                    true
                }
                9 if state.devices.len() == 1 => {
                    assert!(!state.pad_slots.waiting());
                    drop(state);
                    application.post(Event::Quit);
                    true
                }
                _ => false,
            };
            if advanced {
                eprintln!("pad integration step {}", self.step.get());
                self.step.set(self.step.get() + 1);
            }
        }
    }
    impl Delegate for PadDriver {
        fn event(&self, event: Event) {
            self.application.event(event);
        }
        fn dispatch(&self) {
            self.application.dispatch();
            self.advance();
        }
        fn poll(&self, time: f64) {
            self.application.poll(time);
            self.advance();
        }
        fn key_is_bound(&self, key: u32) -> bool {
            self.application.key_is_bound(key)
        }
    }
    #[test]
    #[ignore = "requires isolated XDG, Xvfb and a session bus; Scripts/test-rust-application.sh"]
    fn controllers_hot_plug_mid_game_with_virtual_pads() -> Result<()> {
        let config = Config {
            application_id: "io.github.nmcmil.OpenLator.RustPadDiagnostic".into(),
            audio: false,
            ..Config::current()?
        };
        std::fs::create_dir_all(&config.paths.data)?;
        let application = Rc::new(Application {
            config,
            ui: RefCell::new(Weak::new()),
            state: RefCell::new(State::default()),
            events: RefCell::new(VecDeque::new()),
            touch_since: Cell::new(None),
            overflow: Cell::new(false),
        });
        let driver = Rc::new(PadDriver {
            application: application.clone(),
            ui: RefCell::new(Weak::new()),
            step: Cell::new(0),
            pad: Cell::new(0),
            unknown: Cell::new(0),
            started: Cell::new(None),
        });
        let ui = Rc::new(Ui::new(&application.config.application_id, driver.clone())?);
        driver.ui.replace(Rc::downgrade(&ui));
        application.ui.replace(Rc::downgrade(&ui));
        assert_eq!(application.run(&ui, &["pad-integration".into()])?, 0);
        assert_eq!(driver.step.get(), 10);
        eprintln!(
            "Rust app: virtual pad plug-in as Player 1, input mapping, rumble, unplug pause, replug resume, unknown pad as Player 2 with one-time setup offer and quiet library unplug passed"
        );
        Ok(())
    }

    /// The phone player with console skins, through the production controller:
    /// the library-to-player morph and back, every skin in both orientations
    /// (screenshots and render times), a held D-pad diagonal plus A reaching the
    /// core, rotation, and the skin editor's drag, undo, redo and reset.
    struct PhoneDriver {
        application: Rc<Application>,
        ui: RefCell<Weak<Ui>>,
        step: Cell<u32>,
        index: Cell<usize>,
        waiting: Cell<bool>,
        lowest: Cell<f64>,
        morph_in: Cell<bool>,
        morph_out: Cell<bool>,
        reached: Cell<bool>,
        released: Cell<bool>,
        rotated: Cell<bool>,
        edited: Cell<u32>,
        report: RefCell<String>,
        ticks: Cell<u32>,
        /// The window frame around the content, learned once (Xvfb draws a frame).
        frame: Cell<Option<(i32, i32)>>,
        started: Cell<Option<(Instant, (u32, usize))>>,
        out: PathBuf,
        scale: u32,
    }
    const PHONE_SKINS: [&str; 12] = [
        "nes", "pocket", "gbc", "snes", "genesis", "gbasp", "ds", "n64", "ps", "dc", "gg", "atari",
    ];
    fn held(capture: &crate::native::Capture, bit: usize) -> bool {
        // The fixture core paints its held buttons as 4 px cells along the top row.
        let x = bit * 4 + 1;
        let i = (x + capture.width as usize) * 4;
        capture
            .pixels
            .get(i..i + 3)
            .is_some_and(|p| p.iter().all(|v| *v == 255))
    }
    impl PhoneDriver {
        /// Sizes the window so the skin (the phone screen) is exactly width x height points.
        fn resize(&self, ui: &Ui, width: i32, height: i32) {
            let (fw, fh) = self.frame.get().unwrap_or((0, 0));
            assert!(ui.resize_for_test(width + fw, height + fh));
        }
        fn window_point(
            state: &crate::native_raw::OELinuxUISkinState,
            lcd: (f64, f64, f64),
            x: f64,
            y: f64,
        ) -> (f64, f64) {
            // The first LCD's design rect against where it is on screen gives the fit.
            let s = state.lcd_width / lcd.2;
            (state.lcd_x + (x - lcd.0) * s, state.lcd_y + (y - lcd.1) * s)
        }
        fn advance(&self) {
            let ui = self.ui.borrow().upgrade().unwrap();
            // Each step (and each skin) gets a minute; the clock restarts when it advances.
            let mark = (self.step.get(), self.index.get());
            let started = match self.started.get() {
                Some((at, seen)) if seen == mark => at,
                _ => Instant::now(),
            };
            self.started.set(Some((started, mark)));
            if started.elapsed() >= Duration::from_secs(60) {
                let state = self.application.state.borrow();
                eprintln!(
                    "phone driver timed out at step {} index {}: phase {:?}, skin {:?}, skin state {:?}",
                    self.step.get(),
                    self.index.get(),
                    state.active.as_ref().map(|a| a.phase.clone()),
                    state.skin,
                    ui.skin_state().map(|s| (
                        s.active,
                        s.landscape,
                        s.rendered,
                        s.progress,
                        s.renders,
                        s.width,
                        s.height,
                        s.lcd_x,
                        s.lcd_y,
                        s.lcd_width
                    )),
                );
                drop(state);
                ui.quit();
                return;
            }
            let application = &self.application;
            let skin = ui.skin_state();
            if let Some(skin) = &skin {
                if skin.progress < 1.0 && skin.progress > 0.0 {
                    self.lowest.set(self.lowest.get().min(skin.progress));
                }
            }
            let state = application.state.borrow();
            let phase = state.active.as_ref().map(|active| active.phase.clone());
            // The built-in NES layout (the editor only patches it after these steps read it).
            let nes = || {
                let resolved = openlator_skins::Catalog::new(None).resolve("nes").unwrap();
                openlator_skins::overlay::overlay(&resolved, openlator_skins::Orientation::Portrait)
            };
            let step = self.step.get();
            let next = || {
                eprintln!("phone step {}", step + 1);
                self.step.set(step + 1);
                self.waiting.set(false);
            };
            // Resizing re-presents the window; "pause when inactive" may pause the game
            // meanwhile. The touch steps need it running.
            if (3..=5).contains(&step) && phase == Some(Phase::Paused) {
                drop(state);
                application.post(Event::Pause(false));
                return;
            }
            match step {
                0 if state.ready && !state.page_pending => {
                    drop(state);
                    self.resize(&ui, 390, 844);
                    application.post(Event::Import {
                        path: application.config.paths.data.join("synthetic-input.nes"),
                        origin: 0,
                    });
                    next();
                }
                // The library at phone widths: it must fit 360 and 390 pt with no clipping.
                1 if state.loaded == 1
                    && !state.importing
                    && !state.page_pending
                    && self.index.get() < 2 =>
                {
                    drop(state);
                    let (w, h) = [(360, 780), (390, 844)][self.index.get()];
                    if !self.waiting.get() {
                        self.resize(&ui, w, h);
                        self.waiting.set(true);
                        self.ticks.set(0);
                        return;
                    }
                    // Let the drawer fold and the width watches settle.
                    self.ticks.set(self.ticks.get() + 1);
                    if self.ticks.get() < 12 {
                        return;
                    }
                    let (minimum, width, height) = ui.library_layout().unwrap();
                    if self.frame.get().is_none() && (width, height) != (w, h) {
                        self.frame.set(Some((w - width, h - height)));
                        self.waiting.set(false);
                        return;
                    }
                    if (width, height) != (w, h) {
                        return;
                    }
                    assert!(
                        minimum <= w,
                        "the library needs {minimum} pt at {w} pt wide"
                    );
                    let name = format!("library-{w}x{h}@{}.png", self.scale);
                    assert!(ui.save_window_png(&self.out.join(&name)).unwrap(), "{name}");
                    // The Luma phone bar: inset from both edges, nothing cut short,
                    // and one view control (the top-right island's button).
                    let bar = ui.phone_bar().unwrap();
                    assert!(
                        bar.bar_x >= 8.0 && bar.bar_x + bar.bar_width <= bar.window_width - 8.0,
                        "the bar touches an edge at {w} pt: x {} width {} of {}",
                        bar.bar_x,
                        bar.bar_width,
                        bar.window_width
                    );
                    assert!(
                        bar.labels >= 1 && bar.truncated_labels == 0,
                        "a bar label is cut short at {w} pt"
                    );
                    assert_eq!(bar.view_controls, 1, "one view control at {w} pt");
                    self.report.borrow_mut().push_str(&format!(
                        "library {w}x{h}@{}: bar {:.0}..{:.0} of {:.0} pt, {} labels, none cut short, 1 view control\n",
                        self.scale,
                        bar.bar_x,
                        bar.bar_x + bar.bar_width,
                        bar.window_width,
                        bar.labels
                    ));
                    self.report.borrow_mut().push_str(&format!(
                        "library {w}x{h}@{}: minimum width {minimum} pt\n",
                        self.scale
                    ));
                    self.index.set(self.index.get() + 1);
                    self.waiting.set(false);
                    if self.frame.get().is_none() {
                        self.frame.set(Some((0, 0)));
                    }
                }
                1 if state.loaded == 1 && !state.importing && !state.page_pending => {
                    self.index.set(0);
                    let library =
                        crate::repository::Library::open(&application.config.paths.database())
                            .unwrap();
                    let game = library
                        .game_summaries(&Filter::default(), 1, 0)
                        .unwrap()
                        .remove(0)
                        .game
                        .id;
                    drop(state);
                    self.lowest.set(1.0);
                    application.post(Event::Play(game));
                    next();
                }
                2 if phase == Some(Phase::Running)
                    && skin.as_ref().is_some_and(|s| {
                        s.active != 0 && s.progress >= 1.0 && s.rendered != 0 && s.landscape == 0
                    }) =>
                {
                    self.morph_in.set(self.lowest.get() < 1.0);
                    assert_eq!(state.skin.as_deref(), Some("nes"));
                    next();
                }
                3 => {
                    // Learn the window frame once, then size the screen exactly.
                    let skin_now = skin.as_ref().unwrap();
                    let (w, h) = (
                        skin_now.width / self.scale as i32,
                        skin_now.height / self.scale as i32,
                    );
                    if self.frame.get().is_none() {
                        self.frame.set(Some((390 - w, 844 - h)));
                        if (w, h) != (390, 844) {
                            drop(state);
                            self.resize(&ui, 390, 844);
                            return;
                        }
                    }
                    if (w, h) != (390, 844) {
                        return;
                    }
                    let skin = skin.unwrap();
                    let overlay = nes();
                    let lcd = &overlay.lcds[0];
                    let lcd = (lcd.x, lcd.y, lcd.w);
                    let dpad = overlay.hits.iter().find(|h| h.id == "dpad").unwrap();
                    let a = overlay.hits.iter().find(|h| h.id == "a").unwrap();
                    let r = dpad.w / 2.0 * 0.6;
                    let (dx, dy) = Self::window_point(&skin, lcd, dpad.x + r, dpad.y - r);
                    let (ax, ay) = Self::window_point(&skin, lcd, a.x, a.y);
                    drop(state);
                    // Two fingers at once: up-right on the D-pad, then A.
                    assert!(ui.skin_touch(1, dx, dy, 0));
                    assert!(ui.skin_touch(2, ax, ay, 0));
                    assert_eq!(
                        ui.skin_state().unwrap().pressed,
                        2,
                        "both parts are drawn pressed"
                    );
                    next();
                }
                4 => {
                    drop(state);
                    if let Ok(capture) = ui.capture() {
                        if held(&capture, 0) && held(&capture, 2) && held(&capture, 17) {
                            self.reached.set(true);
                            let overlay = nes();
                            let dpad = overlay.hits.iter().find(|h| h.id == "dpad").unwrap();
                            let a = overlay.hits.iter().find(|h| h.id == "a").unwrap();
                            let skin = ui.skin_state().unwrap();
                            let lcd = (overlay.lcds[0].x, overlay.lcds[0].y, overlay.lcds[0].w);
                            let (dx, dy) = Self::window_point(&skin, lcd, dpad.x, dpad.y);
                            let (ax, ay) = Self::window_point(&skin, lcd, a.x, a.y);
                            assert!(ui.skin_touch(1, dx, dy, 2));
                            assert!(ui.skin_touch(2, ax, ay, 2));
                            next();
                        }
                    }
                }
                5 => {
                    drop(state);
                    if let Ok(capture) = ui.capture() {
                        if !held(&capture, 0) && !held(&capture, 2) && !held(&capture, 17) {
                            self.released.set(true);
                            self.resize(&ui, 844, 390);
                            next();
                        }
                    }
                }
                6 if skin
                    .as_ref()
                    .is_some_and(|s| s.landscape != 0 && s.rendered != 0 && s.active != 0) =>
                {
                    self.rotated.set(true);
                    drop(state);
                    self.resize(&ui, 390, 844);
                    next();
                }
                // Every skin, both orientations: set it, wait for its render, keep a screenshot.
                7 if skin
                    .as_ref()
                    .is_some_and(|s| s.landscape == 0 && s.rendered != 0)
                    || self.index.get() > 0 =>
                {
                    let index = self.index.get();
                    if index >= PHONE_SKINS.len() * 2 {
                        let generation = state.active.as_ref().unwrap().generation;
                        let system = state
                            .systems
                            .iter()
                            .find(|s| s.id == "openemu.system.nes")
                            .cloned();
                        let handle = state
                            .skins
                            .as_ref()
                            .unwrap()
                            .game_skin("nes", system.as_ref());
                        drop(state);
                        ui.set_skin(handle.as_ref(), generation);
                        self.resize(&ui, 390, 844);
                        next();
                        return;
                    }
                    let (id, landscape) = (PHONE_SKINS[index / 2], index % 2 == 1);
                    if !self.waiting.get() {
                        let generation = state.active.as_ref().unwrap().generation;
                        let system = state
                            .systems
                            .iter()
                            .find(|s| s.id == "openemu.system.nes")
                            .cloned();
                        let handle = state.skins.as_ref().unwrap().game_skin(id, system.as_ref());
                        drop(state);
                        ui.set_skin(handle.as_ref(), generation);
                        let (w, h) = if landscape { (844, 390) } else { (390, 844) };
                        self.resize(&ui, w, h);
                        self.waiting.set(true);
                        return;
                    }
                    let skin = skin.unwrap();
                    let want = if landscape { 844 } else { 390 } * self.scale as i32;
                    if skin.rendered == 0
                        || (skin.landscape != 0) != landscape
                        || skin.width != want
                    {
                        return;
                    }
                    drop(state);
                    let name = format!(
                        "{id}-{}@{}",
                        if landscape { "landscape" } else { "portrait" },
                        self.scale
                    );
                    assert!(
                        ui.skin_save_png(&self.out.join(format!("{name}.png")))
                            .unwrap(),
                        "{name} screenshot"
                    );
                    self.report.borrow_mut().push_str(&format!(
                        "{name}: {} x {} px, render {:.0} ms\n",
                        skin.width, skin.height, skin.render_ms
                    ));
                    self.index.set(index + 1);
                    self.waiting.set(false);
                }
                8 if skin
                    .as_ref()
                    .is_some_and(|s| s.landscape == 0 && s.rendered != 0) =>
                {
                    drop(state);
                    application.post(Event::SkinCommand {
                        command: crate::native_raw::OE_LINUX_UI_SKIN_EDIT as u32,
                        target: Some("nes".into()),
                        key: None,
                        text: None,
                        x: 0.0,
                        y: 0.0,
                    });
                    next();
                }
                9 if skin.as_ref().is_some_and(|s| s.editor_open != 0) => {
                    let overlay = nes();
                    let a = overlay.hits.iter().find(|h| h.id == "a").unwrap();
                    let (x, y) = (a.x + 21.0, a.y - 1.0);
                    drop(state);
                    if ui.skin_editor_drag("a", x, y).unwrap() {
                        next();
                    }
                }
                10 => {
                    let path = application
                        .config
                        .paths
                        .data
                        .join("skins/overrides/nes.json");
                    let Ok(text) = std::fs::read_to_string(&path) else {
                        return;
                    };
                    let patch: serde_json::Value = serde_json::from_str(&text).unwrap();
                    let moved = &patch["layouts"]["portrait"]["parts"]["a"];
                    let original = nes().hits.into_iter().find(|h| h.id == "a").unwrap();
                    assert_eq!(
                        moved["x"].as_f64().unwrap() % 2.0,
                        0.0,
                        "x snaps to the 2 pt grid"
                    );
                    assert!(
                        (moved["x"].as_f64().unwrap() - (original.x + 21.0)).abs() <= 3.0,
                        "{patch}"
                    );
                    assert_eq!(
                        patch["layouts"].as_object().unwrap().len(),
                        1,
                        "only the dragged part is patched"
                    );
                    drop(state);
                    self.edited.set(1);
                    application.post(Event::SkinCommand {
                        command: crate::native_raw::OE_LINUX_UI_SKIN_EDIT_UNDO as u32,
                        target: None,
                        key: None,
                        text: None,
                        x: 0.0,
                        y: 0.0,
                    });
                    next();
                }
                11 if !application
                    .config
                    .paths
                    .data
                    .join("skins/overrides/nes.json")
                    .exists() =>
                {
                    drop(state);
                    self.edited.set(2);
                    application.post(Event::SkinCommand {
                        command: crate::native_raw::OE_LINUX_UI_SKIN_EDIT_REDO as u32,
                        target: None,
                        key: None,
                        text: None,
                        x: 0.0,
                        y: 0.0,
                    });
                    next();
                }
                12 if application
                    .config
                    .paths
                    .data
                    .join("skins/overrides/nes.json")
                    .exists() =>
                {
                    drop(state);
                    self.edited.set(3);
                    application.post(Event::SkinCommand {
                        command: crate::native_raw::OE_LINUX_UI_SKIN_EDIT_RESET_PART as u32,
                        target: Some("a".into()),
                        key: None,
                        text: None,
                        x: 0.0,
                        y: 0.0,
                    });
                    next();
                }
                13 if !application
                    .config
                    .paths
                    .data
                    .join("skins/overrides/nes.json")
                    .exists() =>
                {
                    drop(state);
                    self.edited.set(4);
                    application.post(Event::SkinCommand {
                        command: crate::native_raw::OE_LINUX_UI_SKIN_EDIT_CLOSE as u32,
                        target: None,
                        key: None,
                        text: None,
                        x: 0.0,
                        y: 0.0,
                    });
                    next();
                }
                14 if skin.as_ref().is_some_and(|s| s.editor_open == 0) => {
                    drop(state);
                    self.lowest.set(1.0);
                    application.post(Event::CloseGame);
                    next();
                }
                15 if state.asking_close.is_some() => {
                    drop(state);
                    application.post(Event::GameAction {
                        id: String::new(),
                        kind: 5,
                        value: 0,
                    });
                    next();
                }
                16 if state.active.is_none()
                    && skin
                        .as_ref()
                        .is_some_and(|s| s.active == 0 && s.progress <= 0.0) =>
                {
                    self.morph_out.set(self.lowest.get() < 1.0);
                    drop(state);
                    application.post(Event::Quit);
                    next();
                }
                _ => {}
            }
        }
    }
    impl Delegate for PhoneDriver {
        fn event(&self, event: Event) {
            self.application.event(event);
        }
        fn dispatch(&self) {
            self.application.dispatch();
            self.advance();
        }
        fn poll(&self, time: f64) {
            self.application.poll(time);
            self.advance();
        }
        fn key_is_bound(&self, key: u32) -> bool {
            self.application.key_is_bound(key)
        }
    }
    #[test]
    #[ignore = "requires isolated XDG, Xvfb, a session bus and the phone presentation; Scripts/test-native-phone-skins.sh"]
    fn phone_skins_morph_render_touch_rotate_and_edit() -> Result<()> {
        let config = Config {
            application_id: "io.github.nmcmil.OpenLator.PhoneSkinsDiagnostic".into(),
            audio: false,
            ..Config::current()?
        };
        std::fs::create_dir_all(&config.paths.data)?;
        std::fs::write(
            config.paths.data.join("synthetic-input.nes"),
            b"OpenEmu synthetic controller fixture; no game code.",
        )?;
        let out = std::env::var_os("DEV_ARTIFACT_DIR")
            .map_or_else(std::env::temp_dir, PathBuf::from)
            .join("skins");
        std::fs::create_dir_all(&out)?;
        let scale = std::env::var("GDK_SCALE")
            .ok()
            .and_then(|s| s.parse().ok())
            .unwrap_or(1);
        let application = Rc::new(Application {
            config,
            ui: RefCell::new(Weak::new()),
            state: RefCell::new(State::default()),
            events: RefCell::new(VecDeque::new()),
            touch_since: Cell::new(None),
            overflow: Cell::new(false),
        });
        let driver = Rc::new(PhoneDriver {
            application: application.clone(),
            ui: RefCell::new(Weak::new()),
            step: Cell::new(0),
            index: Cell::new(0),
            waiting: Cell::new(false),
            lowest: Cell::new(1.0),
            morph_in: Cell::new(false),
            morph_out: Cell::new(false),
            reached: Cell::new(false),
            released: Cell::new(false),
            rotated: Cell::new(false),
            edited: Cell::new(0),
            report: RefCell::new(String::new()),
            ticks: Cell::new(0),
            frame: Cell::new(None),
            started: Cell::new(None),
            out: out.clone(),
            scale,
        });
        let ui = Rc::new(Ui::new(&application.config.application_id, driver.clone())?);
        driver.ui.replace(Rc::downgrade(&ui));
        application.ui.replace(Rc::downgrade(&ui));
        // Frames and morph progress are sampled from polls as well as dispatches.
        ui.set_poll_interval(16);
        assert_eq!(application.run(&ui, &["phone-skins".into()])?, 0);
        let report = driver.report.borrow().clone();
        std::fs::write(out.join(format!("render-times@{scale}.txt")), &report)?;
        eprint!("{report}");
        assert_eq!(
            driver.step.get(),
            17,
            "the phone driver finished every step"
        );
        assert!(driver.morph_in.get(), "the cover morphed into the skin");
        assert!(
            driver.morph_out.get(),
            "the skin morphed back to the library"
        );
        assert!(
            driver.reached.get(),
            "D-pad up-right and A reached the core together"
        );
        assert!(
            driver.released.get(),
            "releasing both fingers released the core's buttons"
        );
        assert!(
            driver.rotated.get(),
            "rotation re-laid the skin out in landscape"
        );
        assert_eq!(driver.edited.get(), 4, "editor drag, undo, redo and reset");
        assert_eq!(report.lines().count(), 28);
        eprintln!(
            "Phone skins at {scale}x: morph in and out, 12 skins x 2 orientations rendered, diagonal + A held to the core, rotation, editor drag/undo/redo/reset passed"
        );
        Ok(())
    }

    /// Real touches from a compositor (Scripts/test-native-real-touch.sh): the app
    /// plays the fixture in the phone presentation and publishes where its parts
    /// are; an injector touches them through the compositor's virtual touchscreen
    /// and records when; every value the core receives is logged with its time.
    struct RealTouchDriver {
        application: Rc<Application>,
        ui: RefCell<Weak<Ui>>,
        step: Cell<u32>,
        dir: PathBuf,
        started: Instant,
        report: RefCell<String>,
        failures: RefCell<Vec<String>>,
        closed_at: Cell<Option<Instant>>,
        mark: Cell<Option<Instant>>,
        sent: Cell<u32>,
        menu: RefCell<(f64, f64)>,
        saves_before: Cell<usize>,
    }
    fn monotonic_ns() -> i128 {
        #[repr(C)]
        struct Timespec {
            seconds: i64,
            nanoseconds: i64,
        }
        unsafe extern "C" {
            fn clock_gettime(clock: i32, out: *mut Timespec) -> i32;
        }
        let mut now = Timespec {
            seconds: 0,
            nanoseconds: 0,
        };
        // SAFETY: CLOCK_MONOTONIC (1) into a valid timespec.
        assert_eq!(unsafe { clock_gettime(1, &mut now) }, 0);
        i128::from(now.seconds) * 1_000_000_000 + i128::from(now.nanoseconds)
    }
    impl RealTouchDriver {
        /// Hands the injector its next command (cmd-N.json); it writes cmd-N.done.
        fn send(&self, command: serde_json::Value) {
            let n = self.sent.get() + 1;
            self.sent.set(n);
            let path = self.dir.join(format!("cmd-{n}.json"));
            std::fs::write(path.with_extension("tmp"), command.to_string()).unwrap();
            std::fs::rename(path.with_extension("tmp"), path).unwrap();
        }
        fn injector_idle(&self) -> bool {
            let n = self.sent.get();
            n == 0 || self.dir.join(format!("cmd-{n}.done")).exists()
        }
        /// One real tap on the control with this tooltip or words.
        fn tap(&self, ui: &Ui, text: &str) -> bool {
            match ui.widget_point(text) {
                Some((x, y)) => {
                    self.send(serde_json::json!({ "tap": [x, y] }));
                    true
                }
                None => false,
            }
        }
        fn fail(&self, message: String) {
            self.failures.borrow_mut().push(message);
        }
        fn note(&self, line: String) {
            let mut report = self.report.borrow_mut();
            report.push_str(&line);
            report.push('\n');
        }
        /// Next stage, with its clock reset.
        fn go(&self, step: u32) {
            self.step.set(step);
            self.mark.set(Some(Instant::now()));
        }
        fn waited(&self) -> Duration {
            self.mark.get().map_or(Duration::ZERO, |at| at.elapsed())
        }
        /// A picture of the window now, named for the screen width.
        fn shot(
            &self,
            ui: &Ui,
            bar: Option<crate::native_raw::OELinuxUIPhoneBar>,
            name: &str,
        ) -> bool {
            let width = bar.map_or(0.0, |b| b.window_width);
            let path = self.dir.join(format!("{name}-{width:.0}pt.png"));
            // While a frame is pending the window has no picture to give: the caller
            // tries again on a later turn.
            matches!(ui.save_window_png(&path), Ok(true))
        }
        fn saves(&self) -> usize {
            crate::repository::Library::open(&self.application.config.paths.database())
                .and_then(|library| library.saves(None))
                .map_or(0, |saves| saves.len())
        }
        /// A stage that saw nothing in 10 s fails, and the run ends with the close.
        fn stage_timeout(&self, ui: &Ui, what: &str) {
            if self.waited() > Duration::from_secs(10) {
                self.fail(format!("{what} (stage {})", self.step.get()));
                self.closed_at.set(Some(Instant::now()));
                self.go(100);
                assert!(ui.close_for_test());
            }
        }
        fn analyze(&self, ui: &Ui, text: &str) {
            let anchor = (Instant::now(), monotonic_ns());
            let to_ns = |at: Instant| anchor.1 - anchor.0.duration_since(at).as_nanos() as i128;
            let events: serde_json::Value = serde_json::from_str(text).unwrap();
            // Core edges per control, in order.
            let mut last: BTreeMap<String, bool> = BTreeMap::new();
            let mut edges: BTreeMap<String, VecDeque<(bool, i128)>> = BTreeMap::new();
            let log = crate::session::input_log();
            let dump: Vec<_> = log
                .iter()
                .map(|(c, v, at)| serde_json::json!([c, v, to_ns(*at) as i64]))
                .collect();
            std::fs::write(
                self.dir.join("core.json"),
                serde_json::Value::from(dump).to_string(),
            )
            .unwrap();
            for (control, value, at) in log {
                // The fixture's controls are its system's (OENESButtonA): the
                // injector names the buttons.
                let control = control.trim_start_matches("OENESButton").to_owned();
                let on = value != 0.0;
                if last.get(&control).copied().unwrap_or(false) != on {
                    last.insert(control.clone(), on);
                    edges.entry(control).or_default().push_back((on, to_ns(at)));
                }
            }
            let mut report = self.report.borrow_mut();
            let mut failures = self.failures.borrow_mut();
            let mut by_scenario: BTreeMap<String, (u32, u32, Vec<f64>)> = BTreeMap::new();
            for event in events["expect"].as_array().unwrap() {
                let scenario = event["scenario"].as_str().unwrap().to_owned();
                let control = event["control"].as_str().unwrap();
                let pressed = event["pressed"].as_bool().unwrap();
                let at = event["t"].as_i64().unwrap() as i128;
                let entry = by_scenario.entry(scenario.clone()).or_default();
                entry.0 += 1;
                // The first edge of this kind from the touch on (a second at most);
                // anything before it that no touch asked for is spurious.
                let queue = edges.entry(control.to_owned()).or_default();
                let found = queue.iter().position(|(on, t)| {
                    *on == pressed && *t >= at - 2_000_000 && *t <= at + 1_000_000_000
                });
                match found {
                    Some(index) => {
                        for (on, t) in queue.drain(..index) {
                            failures.push(format!(
                                "{scenario}: unexpected {control} {} at {t}",
                                if on { "press" } else { "release" }
                            ));
                        }
                        let (_, t) = queue.pop_front().unwrap();
                        entry.2.push((t - at) as f64 / 1e6);
                    }
                    None => {
                        entry.1 += 1;
                        failures.push(format!(
                            "{scenario}: {control} {} sent at {at} never reached the core",
                            if pressed { "press" } else { "release" }
                        ));
                    }
                }
            }
            for (control, rest) in &edges {
                if !rest.is_empty() {
                    failures.push(format!(
                        "{} unexpected {control} edges: {rest:?}",
                        rest.len()
                    ));
                }
            }
            for (control, on) in &last {
                if *on {
                    failures.push(format!("{control} is still held at the end"));
                }
            }
            let mut all = Vec::new();
            for (scenario, (count, dropped, latencies)) in &by_scenario {
                let max = latencies.iter().copied().fold(0.0, f64::max);
                let mean = latencies.iter().sum::<f64>() / latencies.len().max(1) as f64;
                report.push_str(&format!(
                    "{scenario}: {count} edges, {dropped} dropped, latency mean {mean:.2} ms, max {max:.2} ms\n"
                ));
                all.extend(latencies.iter().copied());
            }
            all.sort_by(f64::total_cmp);
            let pct = |p: f64| {
                all.get(((all.len() as f64 - 1.0) * p).round() as usize)
                    .copied()
                    .unwrap_or(0.0)
            };
            report.push_str(&format!(
                "all: {} edges, median {:.2} ms, p95 {:.2} ms, max {:.2} ms\n",
                all.len(),
                pct(0.5),
                pct(0.95),
                pct(1.0)
            ));
            // Under a frame (16 ms) for 95% of edges, and at most one edge as late as
            // two frames (the measure includes the compositor, a software one in tests).
            let late = all.iter().filter(|ms| **ms >= 32.0).count();
            if pct(0.95) >= 16.0 || late > 1 {
                failures.push(format!(
                    "press-to-core latency p95 {:.2} ms, max {:.2} ms",
                    pct(0.95),
                    pct(1.0)
                ));
            }
            if let Some(skin) = ui.skin_state() {
                report.push_str(&format!("skin view: {} touch events\n", skin.touch_events));
            }
        }
        fn advance(&self) {
            let ui = self.ui.borrow().upgrade().unwrap();
            if self.started.elapsed() >= Duration::from_secs(300) {
                self.fail(format!("timed out at step {}", self.step.get()));
                ui.quit();
                return;
            }
            let step = self.step.get();
            // Every stage waits for the injector's last touch to be done.
            if !self.injector_idle() || step >= 100 {
                return;
            }
            let application = &self.application;
            let skin = ui.skin_state();
            let bar = ui.phone_bar();
            let state = application.state.borrow();
            let phase = state.active.as_ref().map(|active| active.phase.clone());
            let loaded =
                state.ready && state.loaded == 1 && !state.importing && !state.page_pending;
            let ready = state.ready && !state.page_pending;
            drop(state);
            match step {
                0 if ready => {
                    assert!(ui.resize_for_test(-1, -1));
                    application.post(Event::Import {
                        path: application.config.paths.data.join("synthetic-input.nes"),
                        origin: 0,
                    });
                    self.go(1);
                }
                1 if loaded => {
                    let Some(bar) = bar else { return };
                    if bar.bar_width < 1.0 || self.waited() < Duration::from_millis(500) {
                        return;
                    }
                    if bar.bar_x < 8.0 || bar.bar_x + bar.bar_width > bar.window_width - 8.0 {
                        self.fail(format!(
                            "library bar touches an edge: {} + {} of {}",
                            bar.bar_x, bar.bar_width, bar.window_width
                        ));
                    }
                    if bar.truncated_labels != 0 || bar.view_controls != 1 {
                        self.fail(format!(
                            "library bar: {} labels cut short, {} view controls",
                            bar.truncated_labels, bar.view_controls
                        ));
                    }
                    self.note(format!(
                        "library {:.0} pt wide: bar {:.0}..{:.0}, {} labels, none cut short, one view control",
                        bar.window_width,
                        bar.bar_x,
                        bar.bar_x + bar.bar_width,
                        bar.labels
                    ));
                    // The seat gains its touchscreen with the first touch: a warm-up
                    // tap on the page heading, where nothing reacts.
                    self.send(serde_json::json!({ "tap": [bar.window_width / 2.0, 6.0] }));
                    self.go(10);
                }
                // The Library picker opens (the bar grows) and switches to Save states.
                10 => {
                    if self.tap(&ui, "Browse") {
                        self.go(11);
                    } else {
                        self.stage_timeout(&ui, "no Browse picker in the library bar");
                    }
                }
                11 => {
                    if bar.is_some_and(|b| b.grown != 0) && ui.widget_point("Save states").is_some()
                    {
                        if !self.shot(&ui, bar, "library-picker")
                            && self.waited() < Duration::from_secs(2)
                        {
                            return;
                        }
                        self.tap(&ui, "Save states");
                        self.go(12);
                    } else {
                        self.stage_timeout(&ui, "a tap on Library did not open the picker");
                    }
                }
                12 => {
                    if bar.is_some_and(|b| b.section == 1 && b.grown == 0) {
                        if self.tap(&ui, "Browse") {
                            self.note(
                                "Library picker: opened by a tap, switched to Save states".into(),
                            );
                            self.go(13);
                        }
                    } else {
                        self.stage_timeout(&ui, "the picker did not switch to Save states");
                    }
                }
                13 => {
                    if bar.is_some_and(|b| b.grown != 0) && self.tap(&ui, "Library") {
                        self.go(14);
                    } else {
                        self.stage_timeout(&ui, "the picker did not open again");
                    }
                }
                // The View button grows the bar into the views: List, then Grid again.
                14 => {
                    if bar.is_some_and(|b| b.section == 0 && b.grown == 0)
                        && self.waited() > Duration::from_millis(300)
                        && self.tap(&ui, "View")
                    {
                        self.go(15);
                    } else {
                        self.stage_timeout(&ui, "back in the Library, no View button");
                    }
                }
                15 => {
                    if bar.is_some_and(|b| b.grown != 0) && ui.widget_point("List").is_some() {
                        if !self.shot(&ui, bar, "library-view")
                            && self.waited() < Duration::from_secs(2)
                        {
                            return;
                        }
                        self.tap(&ui, "List");
                        self.go(16);
                    } else {
                        self.stage_timeout(
                            &ui,
                            "a tap on View did not grow the bar into the views",
                        );
                    }
                }
                16 => {
                    if bar.is_some_and(|b| b.view == 2 && b.grown == 0) {
                        if self.waited() > Duration::from_millis(300) && self.tap(&ui, "View") {
                            self.go(17);
                        }
                    } else {
                        self.stage_timeout(&ui, "List did not switch the view");
                    }
                }
                17 => {
                    if bar.is_some_and(|b| b.grown != 0) && self.tap(&ui, "Grid") {
                        self.go(18);
                    } else {
                        self.stage_timeout(&ui, "View did not grow the bar the second time");
                    }
                }
                // One real tap on the cover opens the game (phones and touch input).
                18 => match (
                    bar.is_some_and(|b| b.view == 0 && b.grown == 0)
                        && self.waited() > Duration::from_millis(500),
                    ui.first_game_point(),
                ) {
                    (true, Some((x, y))) => {
                        self.note(
                            "View button: grew the bar, switched to List and back to Grid".into(),
                        );
                        self.send(serde_json::json!({ "tap": [x, y] }));
                        self.go(2);
                    }
                    _ => self.stage_timeout(&ui, "Grid did not come back"),
                },
                2 if phase == Some(Phase::Running)
                    && skin.as_ref().is_some_and(|s| {
                        s.active != 0 && s.progress >= 1.0 && s.rendered != 0 && s.landscape == 0
                    }) =>
                {
                    let skin = skin.unwrap();
                    let resolved = openlator_skins::Catalog::new(None).resolve("nes").unwrap();
                    let overlay = openlator_skins::overlay::overlay(
                        &resolved,
                        openlator_skins::Orientation::Portrait,
                    );
                    let lcd = &overlay.lcds[0];
                    let lcd = (lcd.x, lcd.y, lcd.w);
                    let point = |id: &str| {
                        let hit = overlay.hits.iter().find(|h| h.id == id).unwrap();
                        let (x, y) = PhoneDriver::window_point(&skin, lcd, hit.x, hit.y);
                        let (ex, _) =
                            PhoneDriver::window_point(&skin, lcd, hit.x + hit.w / 2.0, hit.y);
                        (x, y, ex - x)
                    };
                    let (dx, dy, dr) = point("dpad");
                    let (ax, ay, _) = point("a");
                    let (bx, by, _) = point("b");
                    let (mx, my, _) = point("menu");
                    crate::session::log_inputs(true);
                    *self.menu.borrow_mut() = (mx, my);
                    self.note("single tap on the cover opened the game".into());
                    self.send(serde_json::json!({ "scenarios": {
                        "dpad": [dx, dy, dr], "a": [ax, ay], "b": [bx, by],
                    }}));
                    self.go(3);
                }
                2 => self.stage_timeout(&ui, "a single tap on the cover did not open the game"),
                3 => {
                    let Ok(text) = std::fs::read_to_string(self.dir.join("events.json")) else {
                        return;
                    };
                    self.analyze(&ui, &text);
                    // Playing: the in-game bar is tucked into its handle, off the controls.
                    let bar = bar.unwrap();
                    if bar.hud_shown != 0 || bar.hud_handle == 0 {
                        self.fail(format!(
                            "while playing the in-game bar is not tucked away (shown {}, handle {})",
                            bar.hud_shown, bar.hud_handle
                        ));
                    }
                    let (mx, my) = *self.menu.borrow();
                    self.send(serde_json::json!({ "tap": [mx, my] }));
                    self.go(20);
                }
                // Menu brings the bar back; Volume's panel holds it past the tuck time.
                20 => {
                    if bar.is_some_and(|b| b.hud_shown != 0) {
                        if self.tap(&ui, "Volume") {
                            self.note(format!(
                                "in-game bar: back with Menu after {:.0} ms",
                                self.waited().as_secs_f64() * 1000.0
                            ));
                            self.go(21);
                        }
                    } else {
                        self.stage_timeout(&ui, "Menu did not bring the in-game bar back");
                    }
                }
                21 => {
                    let b = bar.unwrap();
                    if b.grown != 0
                        && self.waited() > Duration::from_millis(300)
                        && !self
                            .dir
                            .join(format!("game-volume-{:.0}pt.png", b.window_width))
                            .exists()
                    {
                        let _ = self.shot(&ui, bar, "game-volume");
                    }
                    if b.hud_shown == 0 {
                        self.fail("the in-game bar tucked away with its Volume panel open".into());
                        self.go(26);
                    } else if b.grown != 0 && self.waited() > Duration::from_secs(5) {
                        if self.tap(&ui, "Volume") {
                            self.note("in-game bar: stayed 5 s with the Volume panel open".into());
                            self.go(22);
                        }
                    } else if b.grown == 0 {
                        self.stage_timeout(&ui, "Volume did not open its panel");
                    }
                }
                // Then a tap inside the bar every 1.5 s, four times: it stays up throughout.
                22..=25 => {
                    let b = bar.unwrap();
                    if b.hud_shown == 0 {
                        self.fail(format!(
                            "the in-game bar tucked away while in use (after tap {})",
                            step - 22
                        ));
                        self.go(26);
                    } else if b.grown == 0
                        && self.waited() > Duration::from_millis(1500)
                        && self.tap(&ui, "Pause Game")
                    {
                        self.go(step + 1);
                    }
                }
                // Untouched, it tucks away again.
                26 => {
                    let b = bar.unwrap();
                    if b.hud_shown == 0 {
                        self.note(format!(
                            "in-game bar: stayed through 4 taps over 6 s, tucked {:.1} s after the last",
                            self.waited().as_secs_f64()
                        ));
                        let (mx, my) = *self.menu.borrow();
                        self.send(serde_json::json!({ "tap": [mx, my] }));
                        self.go(27);
                    } else if self.waited() > Duration::from_secs(8) {
                        self.fail("the in-game bar never tucked away after use".into());
                        let (mx, my) = *self.menu.borrow();
                        self.send(serde_json::json!({ "tap": [mx, my] }));
                        self.go(27);
                    }
                }
                // Save grows the bar; New snapshot writes a state and says "Saved".
                27 => {
                    if bar.is_some_and(|b| b.hud_shown != 0 && b.paused == 0)
                        && self.tap(&ui, "Save game")
                    {
                        self.saves_before.set(self.saves());
                        self.go(28);
                    } else {
                        self.stage_timeout(&ui, "Menu did not bring the bar back for Save");
                    }
                }
                28 => {
                    if bar.is_some_and(|b| b.grown != 0)
                        && ui.widget_point("New snapshot").is_some()
                    {
                        if !self.shot(&ui, bar, "game-save")
                            && self.waited() < Duration::from_secs(2)
                        {
                            return;
                        }
                        self.tap(&ui, "New snapshot");
                        self.go(29);
                    } else {
                        self.stage_timeout(&ui, "Save did not grow the bar");
                    }
                }
                29 => {
                    let saves = self.saves();
                    if saves > self.saves_before.get() && bar.is_some_and(|b| b.notice != 0) {
                        self.note(format!(
                            "Save > New snapshot: {saves} state(s), \"Saved\" in the bar after {:.0} ms",
                            self.waited().as_secs_f64() * 1000.0
                        ));
                        self.saves_before.set(saves);
                        self.go(30);
                    } else {
                        self.stage_timeout(
                            &ui,
                            "New snapshot made no state or no \"Saved\" notice",
                        );
                    }
                }
                // The notice, drawn (a moment after it came up); then the phone shell
                // closes the window mid-game: quick-saved and quit within a second.
                30 if self.waited() > Duration::from_millis(400) => {
                    if !self.shot(&ui, bar, "game-saved")
                        && self.waited() < Duration::from_millis(1800)
                    {
                        return;
                    }
                    self.closed_at.set(Some(Instant::now()));
                    self.go(100);
                    self.send(serde_json::json!({ "end": true }));
                    assert!(ui.close_for_test());
                }
                _ => {}
            }
        }
    }
    impl Delegate for RealTouchDriver {
        fn event(&self, event: Event) {
            self.application.event(event);
        }
        fn dispatch(&self) {
            self.application.dispatch();
            self.advance();
        }
        fn poll(&self, time: f64) {
            self.application.poll(time);
            self.advance();
        }
        fn key_is_bound(&self, key: u32) -> bool {
            self.application.key_is_bound(key)
        }
    }
    #[test]
    #[ignore = "requires a Wayland compositor with a virtual touchscreen and the injector; Scripts/test-native-real-touch.sh"]
    fn phone_real_touch_latency_and_drops() -> Result<()> {
        let dir = PathBuf::from(std::env::var_os("OE_TOUCH_DIR").expect("OE_TOUCH_DIR"));
        let config = Config {
            application_id: "io.github.nmcmil.OpenLator.RealTouchDiagnostic".into(),
            audio: false,
            ..Config::current()?
        };
        std::fs::create_dir_all(&config.paths.data)?;
        std::fs::write(
            config.paths.data.join("synthetic-input.nes"),
            b"OpenEmu synthetic controller fixture; no game code.",
        )?;
        let application = Rc::new(Application {
            config,
            ui: RefCell::new(Weak::new()),
            state: RefCell::new(State::default()),
            events: RefCell::new(VecDeque::new()),
            touch_since: Cell::new(None),
            overflow: Cell::new(false),
        });
        let driver = Rc::new(RealTouchDriver {
            application: application.clone(),
            ui: RefCell::new(Weak::new()),
            step: Cell::new(0),
            dir: dir.clone(),
            started: Instant::now(),
            report: RefCell::new(String::new()),
            failures: RefCell::new(Vec::new()),
            closed_at: Cell::new(None),
            mark: Cell::new(None),
            sent: Cell::new(0),
            menu: RefCell::new((0.0, 0.0)),
            saves_before: Cell::new(0),
        });
        let ui = Rc::new(Ui::new(&application.config.application_id, driver.clone())?);
        driver.ui.replace(Rc::downgrade(&ui));
        application.ui.replace(Rc::downgrade(&ui));
        ui.set_poll_interval(16);
        assert_eq!(application.run(&ui, &["real-touch".into()])?, 0);
        let closing = driver.closed_at.get().map(|at| at.elapsed());
        let saves = crate::repository::Library::open(&application.config.paths.database())?
            .saves(None)?
            .len();
        driver.report.borrow_mut().push_str(&format!(
            "close during play: quit after {:.0} ms, {} quick save\n",
            closing.unwrap_or_default().as_secs_f64() * 1000.0,
            saves.saturating_sub(driver.saves_before.get())
        ));
        let report = driver.report.borrow().clone();
        std::fs::write(dir.join("report.txt"), &report)?;
        eprint!("{report}");
        let failures = driver.failures.borrow();
        assert!(
            failures.is_empty(),
            "real touch failures:\n{}",
            failures.join("\n")
        );
        assert_eq!(driver.step.get(), 100, "the driver finished");
        assert!(
            closing.is_some_and(|c| c < Duration::from_secs(1)),
            "a close during play quits within a second ({closing:?})"
        );
        assert_eq!(
            saves,
            driver.saves_before.get() + 1,
            "the close quick-saved the game"
        );
        Ok(())
    }

    /// The Continue sheet on a phone: dismissing it starts nothing; Start Over and
    /// Continue each do what they say.
    struct ContinueDriver {
        application: Rc<Application>,
        ui: RefCell<Weak<Ui>>,
        step: Cell<u32>,
        mark: Cell<Instant>,
        report: RefCell<Vec<String>>,
    }
    impl ContinueDriver {
        fn age_hardware_save(&self, game: &str) {
            let paths = &self.application.config.paths;
            let rom = crate::repository::Library::open(&paths.database())
                .unwrap()
                .rom_for_game(game)
                .unwrap()
                .unwrap();
            let save = crate::hardware_save::HardwareSave::for_rom(paths, &rom);
            if !save.path().exists() {
                std::fs::create_dir_all(save.path().parent().unwrap()).unwrap();
                std::fs::write(save.path(), [0u8; 16]).unwrap();
            }
            let old = std::time::SystemTime::now() - Duration::from_secs(600);
            std::fs::File::options()
                .write(true)
                .open(save.path())
                .unwrap()
                .set_modified(old)
                .unwrap();
        }
        fn go(&self, step: u32) {
            self.step.set(step);
            self.mark.set(Instant::now());
        }
        fn advance(&self) {
            let ui = self.ui.borrow().upgrade().unwrap();
            let application = &self.application;
            let step = self.step.get();
            if self.mark.get().elapsed() > Duration::from_secs(30) {
                let state = application.state.borrow();
                self.report.borrow_mut().push(format!(
                    "timed out at step {step} (phase {:?}, notice {:?}, restore {:?})",
                    state.active.as_ref().map(|a| a.phase.clone()),
                    state.notice,
                    state.restore_on_start
                ));
                drop(state);
                ui.quit();
                return;
            }
            let state = application.state.borrow();
            let phase = state.active.as_ref().map(|active| active.phase.clone());
            let playing = phase == Some(Phase::Running);
            let idle = state.active.is_none() && !state.page_pending && state.close.is_none();
            let game = || {
                crate::repository::Library::open(&application.config.paths.database())
                    .unwrap()
                    .game_summaries(&Filter::default(), 1, 0)
                    .unwrap()
                    .remove(0)
                    .game
                    .id
            };
            let saves = || {
                crate::repository::Library::open(&application.config.paths.database())
                    .and_then(|library| library.saves(None))
                    .map_or(0, |saves| saves.len())
            };
            let notice = state.notice.clone();
            let waited = self.mark.get().elapsed();
            let ready = state.ready && !state.page_pending;
            let loaded = state.loaded == 1 && !state.importing && !state.page_pending;
            drop(state);
            match step {
                0 if ready => {
                    application.post(Event::Import {
                        path: application.config.paths.data.join("synthetic-input.nes"),
                        origin: 0,
                    });
                    self.go(1);
                }
                1 if loaded => {
                    application.post(Event::Play(game()));
                    self.go(2);
                }
                // A quick save, then close without another.
                2 if playing && waited > Duration::from_millis(500) => {
                    application.post(Event::Save);
                    self.go(3);
                }
                3 if saves() == 1 => {
                    application.post(Event::CloseGame);
                    self.go(4);
                }
                4 => {
                    // "Quick save before closing?": Don't Save, on the sheet itself.
                    if application.state.borrow().asking_close.is_some()
                        && ui.answer_sheet_for_test(3)
                    {
                        self.go(5);
                    }
                }
                // Play: the sheet asks (the quick save is well past the game's own
                // save, made ten minutes older here); dismissing it starts nothing.
                5 if idle => {
                    self.age_hardware_save(&game());
                    application.post(Event::Play(game()));
                    self.go(6);
                }
                6 if ui.answer_sheet_for_test(0) => self.go(7),
                7 if waited > Duration::from_millis(1500) => {
                    if phase.is_some() {
                        self.report
                            .borrow_mut()
                            .push("dismissing the sheet started the game".into());
                    }
                    application.post(Event::Play(game()));
                    self.go(8);
                }
                // Start Over: plays from the game's own save, not the quick save.
                8 if ui.answer_sheet_for_test(2) => self.go(9),
                9 if playing && waited > Duration::from_millis(800) => {
                    if notice == "Saved game loaded" {
                        self.report
                            .borrow_mut()
                            .push("Start Over loaded the quick save".into());
                    }
                    application.post(Event::CloseGame);
                    self.go(10);
                }
                10 => {
                    // "Quick save before closing?": Don't Save, on the sheet itself.
                    if application.state.borrow().asking_close.is_some()
                        && ui.answer_sheet_for_test(3)
                    {
                        self.go(11);
                    }
                }
                11 if idle => {
                    self.age_hardware_save(&game());
                    application.post(Event::Play(game()));
                    self.go(12);
                }
                // Continue: the quick save is loaded.
                12 if ui.answer_sheet_for_test(1) => self.go(13),
                13 if playing && notice == "Saved game loaded" => {
                    self.go(14);
                    ui.quit();
                }
                _ => {}
            }
        }
    }
    impl Delegate for ContinueDriver {
        fn event(&self, event: Event) {
            self.application.event(event);
        }
        fn dispatch(&self) {
            self.application.dispatch();
            self.advance();
        }
        fn poll(&self, time: f64) {
            self.application.poll(time);
            self.advance();
        }
        fn key_is_bound(&self, key: u32) -> bool {
            self.application.key_is_bound(key)
        }
    }
    #[test]
    #[ignore = "requires isolated XDG, Xvfb, a session bus and the phone presentation; Scripts/test-native-phone-skins.sh"]
    fn continue_sheet_dismiss_start_over_and_continue() -> Result<()> {
        let config = Config {
            application_id: "io.github.nmcmil.OpenLator.ContinueDiagnostic".into(),
            audio: false,
            ..Config::current()?
        };
        std::fs::create_dir_all(&config.paths.data)?;
        std::fs::write(
            config.paths.data.join("synthetic-input.nes"),
            b"OpenEmu synthetic controller fixture; no game code.",
        )?;
        let application = Rc::new(Application {
            config,
            ui: RefCell::new(Weak::new()),
            state: RefCell::new(State::default()),
            events: RefCell::new(VecDeque::new()),
            touch_since: Cell::new(None),
            overflow: Cell::new(false),
        });
        let driver = Rc::new(ContinueDriver {
            application: application.clone(),
            ui: RefCell::new(Weak::new()),
            step: Cell::new(0),
            mark: Cell::new(Instant::now()),
            report: RefCell::new(Vec::new()),
        });
        let ui = Rc::new(Ui::new(&application.config.application_id, driver.clone())?);
        driver.ui.replace(Rc::downgrade(&ui));
        application.ui.replace(Rc::downgrade(&ui));
        ui.set_poll_interval(16);
        assert_eq!(application.run(&ui, &["continue-sheet".into()])?, 0);
        let report = driver.report.borrow();
        assert!(report.is_empty(), "continue sheet: {}", report.join("; "));
        assert_eq!(driver.step.get(), 14, "the driver finished");
        eprintln!(
            "Continue sheet: dismiss starts nothing, Start Over plays from the game's own save, Continue loads the quick save"
        );
        Ok(())
    }

    /// A start with a game file, a battery save and no record of either.
    struct RepairDriver {
        application: Rc<Application>,
        ui: RefCell<Weak<Ui>>,
        step: Cell<u32>,
        mark: Cell<Instant>,
        report: RefCell<Vec<String>>,
    }
    impl RepairDriver {
        fn go(&self, step: u32) {
            self.step.set(step);
            self.mark.set(Instant::now());
        }
        fn advance(&self) {
            let ui = self.ui.borrow().upgrade().unwrap();
            let state = self.application.state.borrow();
            let waited = self.mark.get().elapsed();
            if waited > Duration::from_secs(30) {
                let step = self.step.get();
                let line = format!("timed out at step {step}, notice {:?}", state.notice);
                self.report.borrow_mut().push(line);
                drop(state);
                ui.quit();
                return;
            }
            let phase = state.active.as_ref().map(|active| active.phase.clone());
            let listed = state.loaded == 2 && !state.page_pending;
            let notice = state.notice.clone();
            let closed = state.active.is_none() && state.close.is_none();
            let asking = state.asking_close.is_some();
            drop(state);
            match self.step.get() {
                0 if listed && notice.contains("is back") => {
                    self.report.borrow_mut().push(notice);
                    self.go(1);
                }
                // Long enough to look at the window.
                1 if waited > Duration::from_secs(2) => {
                    let rom = lost(&self.application.config.paths).unwrap();
                    self.application.post(Event::Play(rom.game_id));
                    self.go(2);
                }
                2 if phase == Some(Phase::Running) && waited > Duration::from_millis(500) => {
                    self.application.post(Event::CloseGame);
                    self.go(3);
                }
                // "Quick save before closing?": no.
                3 if asking => {
                    self.application.post(Event::GameAction {
                        id: String::new(),
                        kind: 6,
                        value: 0,
                    });
                    self.go(4);
                }
                4 if closed => {
                    self.go(5);
                    ui.quit();
                }
                _ => {}
            }
        }
    }
    impl Delegate for RepairDriver {
        fn event(&self, event: Event) {
            self.application.event(event);
        }
        fn dispatch(&self) {
            self.application.dispatch();
            self.advance();
        }
        fn poll(&self, time: f64) {
            self.application.poll(time);
            self.advance();
        }
        fn key_is_bound(&self, key: u32) -> bool {
            self.application.key_is_bound(key)
        }
    }
    const LOST_ID: &str = "B0000000-0000-4000-8000-000000000000";
    fn lost(paths: &Paths) -> Option<crate::domain::Rom> {
        let library = crate::repository::Library::open(&paths.database()).unwrap();
        library.rom(LOST_ID).unwrap()
    }
    #[test]
    #[ignore = "requires isolated XDG, Xvfb and a session bus; Scripts/test-rust-application.sh"]
    fn a_lost_game_is_back_in_the_window_with_its_save() -> Result<()> {
        let config = Config {
            application_id: "io.github.nmcmil.OpenLator.RepairDiagnostic".into(),
            audio: false,
            ..Config::current()?
        };
        let paths = config.paths.clone();
        paths.create()?;
        let source = paths.data.join("Kept Game.nes");
        std::fs::write(&source, b"OpenEmu synthetic fixture one; no game code.")?;
        {
            let mut library = crate::repository::Library::open(&paths.database())?;
            library.synchronize_systems(&SystemDefinition::bundled()?)?;
            let cancel = crate::cancellation::Cancellation::default();
            let policy = crate::importer::StoragePolicy::Copy;
            crate::import_queue::enqueue_paths(&library, &[source], None, None, &cancel)?;
            crate::import_queue::run_next(&mut library, &paths, policy, &cancel)?;
        }
        let game = paths
            .roms()
            .join("openemu.system.nes/Lost Adventure (USA).nes");
        std::fs::write(&game, b"OpenEmu synthetic fixture two; no game code.")?;
        let md5 = crate::hashing::fingerprint(&game, 0)?.md5;
        let save = paths.battery_saves().join(format!("{LOST_ID}.sav"));
        std::fs::write(&save, b"progress")?;
        let label = format!("{{\"romMD5\":\"{md5}\",\"gameID\":null}}");
        std::fs::write(save.with_extension("json"), label)?;
        assert!(lost(&paths).is_none());

        let application = Rc::new(Application {
            config,
            ui: RefCell::new(Weak::new()),
            state: RefCell::new(State::default()),
            events: RefCell::new(VecDeque::new()),
            touch_since: Cell::new(None),
            overflow: Cell::new(false),
        });
        let driver = Rc::new(RepairDriver {
            application: application.clone(),
            ui: RefCell::new(Weak::new()),
            step: Cell::new(0),
            mark: Cell::new(Instant::now()),
            report: RefCell::new(Vec::new()),
        });
        let ui = Rc::new(Ui::new(&application.config.application_id, driver.clone())?);
        driver.ui.replace(Rc::downgrade(&ui));
        application.ui.replace(Rc::downgrade(&ui));
        ui.set_poll_interval(16);
        assert_eq!(application.run(&ui, &["repair".into()])?, 0);
        assert_eq!(
            *driver.report.borrow(),
            ["Lost Adventure was missing from the library and is back"]
        );
        assert_eq!(driver.step.get(), 5, "the driver finished");
        let rom = lost(&paths).unwrap();
        assert_eq!((rom.play_count, rom.file_path), (1, game));
        let kept = crate::hardware_save::HardwareSave::for_rom(&paths, &lost(&paths).unwrap());
        assert!(!kept.load()?.is_empty());
        Ok(())
    }
}
