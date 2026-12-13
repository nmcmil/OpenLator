// SPDX-License-Identifier: BSD-3-Clause
//! Safe, thread-confined owner of the app's native C facade. Only Sink crosses
//! threads; its lifetime gate excludes every native call before UI destruction.
use crate::{Result, invalid, native_raw as raw};
use std::{
    ffi::{CStr, CString, c_char, c_void},
    marker::PhantomData,
    ptr::NonNull,
    rc::Rc,
    sync::{Arc, Mutex, OnceLock},
    thread::ThreadId,
};

static UI_THREAD: OnceLock<ThreadId> = OnceLock::new();

pub(crate) fn require_ui_thread() -> Result<()> {
    let thread = std::thread::current().id();
    if *UI_THREAD.get_or_init(|| thread) != thread {
        return Err(invalid(
            "Native UI and controller devices must stay on their owning thread.",
        ));
    }
    Ok(())
}

use crate::launch::Prompt;

#[derive(Debug)]
pub enum Event {
    Touch {
        generation: u64,
        control: String,
        pressed: bool,
    },
    /// A touch on a skin screen that takes input (0..1 within that screen).
    SkinPointer {
        generation: u64,
        screen: u32,
        x: f64,
        y: f64,
        pressed: bool,
    },
    /// A proportional stick's position in its gate (-1..1, right and down positive).
    SkinStick {
        generation: u64,
        part: String,
        x: f64,
        y: f64,
        active: bool,
    },
    /// A skin menu or editor command (OE_LINUX_UI_SKIN_*).
    SkinCommand {
        command: u32,
        target: Option<String>,
        key: Option<String>,
        text: Option<String>,
        x: f64,
        y: f64,
    },
    Library {
        kind: i32,
        id: Option<String>,
    },
    Selected(Option<String>),
    Search(String),
    Sort(u32),
    LoadMore,
    LoadMoreSaves,
    LoadMoreScreenshots,
    Quit,
    CancelCapture,
    Import {
        path: std::path::PathBuf,
        origin: i32,
    },
    NewCollection(String),
    Organize,
    Export(std::path::PathBuf),
    Play(String),
    GameAction {
        id: String,
        kind: i32,
        value: u32,
    },
    CloseGame,
    Pause(bool),
    Reset,
    Save,
    Screenshot,
    Load(String),
    Preference {
        kind: i32,
        active: bool,
    },
    InstallBios {
        id: String,
        path: std::path::PathBuf,
    },
    Bind {
        system: String,
        player: u32,
        device: String,
        control: String,
        key: u32,
    },
    Capture {
        system: String,
        player: u32,
        device: String,
        control: String,
    },
    ResetBindings {
        system: String,
        player: u32,
        device: String,
    },
    /// Settings → Controls moved a controller to another player.
    ControllerPlayer {
        device: String,
        player: u32,
    },
    Volume(f64),
    ReleaseInputs,
    Diagnostic,
    Key {
        key: u32,
        code: u32,
        modifiers: u32,
        pressed: bool,
    },
}

/// One editor row (see OELinuxUISkinField).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct EditorField {
    pub kind: u32,
    pub group: String,
    pub key: String,
    pub label: String,
    pub value: f64,
    pub minimum: f64,
    pub maximum: f64,
    pub step: f64,
    pub text: String,
    pub choices: String,
}
pub struct EditorView<'a> {
    pub open: bool,
    pub landscape: bool,
    pub skin_name: String,
    pub selected: Option<String>,
    pub fields: Vec<EditorField>,
    /// (vertical, position in design points)
    pub guides: Vec<(bool, f64)>,
    pub can_undo: bool,
    pub can_redo: bool,
    pub skin: Option<&'a crate::native_skin::SkinHandle>,
}

/// GTK calls these on its owning thread. Implementations should queue expensive
/// work; dispatch drains worker replies after Sink::wake, without an idle timer.
pub trait Delegate {
    fn event(&self, event: Event);
    fn dispatch(&self);
    fn poll(&self, _monotonic: f64) {}
    fn key_is_bound(&self, _key: u32) -> bool {
        false
    }
}
struct Context {
    delegate: Rc<dyn Delegate>,
    sink: Sink,
}

#[derive(Clone)]
pub struct Sink {
    gate: Arc<Mutex<Option<usize>>>,
}
impl Sink {
    fn with_ui<T>(&self, operation: impl FnOnce(*mut raw::OELinuxUI) -> T) -> Option<T> {
        let guard = self.gate.lock().unwrap_or_else(|e| e.into_inner());
        guard.map(|address| operation(address as *mut raw::OELinuxUI))
    }
    pub fn wake(&self) {
        // SAFETY: lifetime gate holds a live UI; this C entry point marshals to GTK.
        self.with_ui(|ui| unsafe { raw::oe_linux_ui_wake(ui) });
    }
    pub fn status(&self, message: &str, busy: bool) -> Result<()> {
        let text = CString::new(message)?;
        // SAFETY: C copies text before returning; this operation is thread-safe.
        self.with_ui(|ui| unsafe {
            raw::oe_linux_ui_set_status(ui, text.as_ptr(), i32::from(busy))
        });
        Ok(())
    }
    pub fn error(&self, message: &str) -> Result<()> {
        let text = CString::new(message)?;
        // SAFETY: C copies text before returning and marshals its update to GTK.
        self.with_ui(|ui| unsafe { raw::oe_linux_ui_set_error(ui, text.as_ptr()) });
        Ok(())
    }
    pub fn frame(
        &self,
        pixels: &[u8],
        width: u32,
        height: u32,
        stride: usize,
        aspect: f64,
    ) -> Result<()> {
        let row = (width as usize)
            .checked_mul(4)
            .ok_or_else(|| invalid("Invalid video width."))?;
        let size = stride
            .checked_mul(height as usize)
            .filter(|n| *n <= 64 * 1024 * 1024)
            .ok_or_else(|| invalid("Invalid video size."))?;
        if width == 0
            || height == 0
            || stride < row
            || pixels.len() < size
            || !aspect.is_finite()
            || aspect <= 0.0
        {
            return Err(invalid("Invalid RGBA frame."));
        }
        // SAFETY: validated borrowed pixels cover every row; C copies them before
        // returning and its mailbox is thread-safe. The gate excludes destruction.
        let result = self.with_ui(|ui| unsafe {
            raw::oe_linux_ui_present_rgba_frame(ui, pixels.as_ptr(), width, height, stride, aspect)
        });
        if result == Some(0) {
            return Err(invalid("Native frame mailbox rejected the frame."));
        }
        Ok(())
    }
    pub fn clear_frame(&self) {
        // SAFETY: lifetime gate, thread-safe C mailbox operation.
        self.with_ui(|ui| unsafe { raw::oe_linux_ui_clear_frame(ui) });
    }
}

pub struct Ui {
    pointer: NonNull<raw::OELinuxUI>,
    context: Box<Context>,
    _thread: PhantomData<Rc<()>>,
}
impl Ui {
    pub fn new(id: &str, delegate: Rc<dyn Delegate>) -> Result<Self> {
        require_ui_thread()?;
        let id = CString::new(id)?;
        // SAFETY: all GTK facade construction is confined to the established thread.
        let pointer = NonNull::new(unsafe { raw::oe_linux_ui_create(id.as_ptr()) })
            .ok_or_else(|| invalid("Could not create the native interface."))?;
        // SAFETY: optional polling stays off until the controller needs device IO.
        unsafe { raw::oe_linux_ui_set_poll_interval(pointer.as_ptr(), 0) };
        let sink = Sink {
            gate: Arc::new(Mutex::new(Some(pointer.as_ptr() as usize))),
        };
        let mut context = Box::new(Context { delegate, sink });
        let callbacks = raw::OELinuxUICallbacks {
            context: (&mut *context as *mut Context).cast(),
            library_selection_changed: Some(library),
            game_selection_changed: Some(selected),
            search_changed: Some(search),
            import_requested: Some(import),
            new_collection_requested: Some(collection),
            organize_library_requested: Some(organize),
            export_library_requested: Some(export),
            game_activated: Some(play),
            game_action_requested: Some(game_action),
            game_closed: Some(close),
            game_paused: Some(pause),
            game_reset: Some(reset),
            save_state_requested: Some(save),
            screenshot_requested: Some(screenshot),
            load_save_state_requested: Some(load),
            preference_changed: Some(preference),
            system_file_install_requested: Some(install),
            control_binding_requested: Some(bind),
            control_capture_requested: Some(capture),
            control_reset_requested: Some(reset_bindings),
            volume_changed: Some(volume),
            input_reset: Some(release),
            test_pattern_requested: Some(diagnostic),
            key_event: Some(key),
            dispatch: Some(dispatch),
            poll: Some(poll),
            key_is_bound: Some(key_is_bound),
            sort_changed: Some(sort_changed),
            load_more: Some(load_more),
            quit_requested: Some(quit_requested),
            control_capture_cancelled: Some(cancel_capture),
            touch_input: Some(touch_input),
            load_more_saves: Some(load_more_saves),
            load_more_screenshots: Some(load_more_screenshots),
            control_player_requested: Some(controller_player),
            skin_pointer: Some(skin_pointer),
            skin_command: Some(skin_command),
            skin_stick: Some(skin_stick),
        };
        // SAFETY: C copies the table; the boxed context is stable through teardown.
        unsafe { raw::oe_linux_ui_set_callbacks(pointer.as_ptr(), &callbacks) };
        Ok(Self {
            pointer,
            context,
            _thread: PhantomData,
        })
    }
    pub fn set_poll_interval(&self, milliseconds: u32) {
        // SAFETY: live main-thread owner; C owns/replaces the bounded GLib source.
        unsafe { raw::oe_linux_ui_set_poll_interval(self.pointer.as_ptr(), milliseconds) };
    }
    pub fn sink(&self) -> Sink {
        self.context.sink.clone()
    }
    pub fn quit(&self) {
        // SAFETY: initialized live facade, owning GTK thread.
        unsafe { raw::oe_linux_ui_quit(self.pointer.as_ptr()) };
    }
    pub fn run(&self, arguments: &[String]) -> Result<i32> {
        self.run_os(
            &arguments
                .iter()
                .map(std::ffi::OsString::from)
                .collect::<Vec<_>>(),
        )
    }
    pub fn run_os(&self, arguments: &[std::ffi::OsString]) -> Result<i32> {
        use std::os::unix::ffi::OsStrExt;
        let strings: Vec<CString> = arguments
            .iter()
            .map(|value| CString::new(value.as_os_str().as_bytes()))
            .collect::<std::result::Result<_, _>>()?;
        let mut pointers: Vec<*mut c_char> =
            strings.iter().map(|s| s.as_ptr().cast_mut()).collect();
        pointers.push(std::ptr::null_mut());
        // SAFETY: C reads argument strings only during this main-thread call.
        Ok(unsafe {
            raw::oe_linux_ui_run_with_arguments(
                self.pointer.as_ptr(),
                i32::try_from(strings.len())?,
                pointers.as_mut_ptr(),
            )
        })
    }
    pub fn forward_to_existing(id: &str, arguments: &[std::ffi::OsString]) -> Result<bool> {
        use std::os::unix::ffi::OsStrExt;
        let id = CString::new(id)?;
        let strings = arguments
            .iter()
            .map(|value| CString::new(value.as_os_str().as_bytes()))
            .collect::<std::result::Result<Vec<_>, _>>()?;
        let mut pointers = strings
            .iter()
            .map(|value| value.as_ptr().cast_mut())
            .collect::<Vec<_>>();
        pointers.push(std::ptr::null_mut());
        // SAFETY: all argument storage remains live; C only reads it while
        // waiting for/forwarding to the existing owner and copies D-Bus data.
        Ok(unsafe {
            raw::oe_linux_ui_forward_to_existing(
                id.as_ptr(),
                i32::try_from(strings.len())?,
                pointers.as_mut_ptr(),
                10_000,
            )
        } != 0)
    }
    pub fn set_touch_system(&self, system: Option<&str>, generation: u64) -> Result<()> {
        let system = system.map(CString::new).transpose()?;
        // SAFETY: live GTK-confined facade; C copies the optional system string.
        unsafe {
            raw::oe_linux_ui_set_touch_system(
                self.pointer.as_ptr(),
                system
                    .as_ref()
                    .map_or(std::ptr::null(), |value| value.as_ptr()),
                generation,
            )
        };
        Ok(())
    }
    /// The running game's skin (C copies it and owns the renderer box from here).
    pub fn set_skin(&self, skin: Option<&crate::native_skin::SkinHandle>, generation: u64) {
        let mut storage = crate::native_skin::Storage::default();
        let raw_skin = skin.map(|skin| crate::native_skin::to_raw(skin, &mut storage));
        // SAFETY: GTK-owner call; every pointer lives in storage for the call and C deep-copies.
        unsafe {
            raw::oe_linux_ui_set_skin(
                self.pointer.as_ptr(),
                raw_skin
                    .as_ref()
                    .map_or(std::ptr::null(), |s| s as *const _),
                generation,
            )
        };
    }
    pub fn set_skin_editor(&self, editor: &EditorView<'_>) {
        let mut storage = crate::native_skin::Storage::default();
        let skin = editor
            .skin
            .map(|skin| crate::native_skin::to_raw(skin, &mut storage));
        let fields: Vec<raw::OELinuxUISkinField> = editor
            .fields
            .iter()
            .map(|f| raw::OELinuxUISkinField {
                kind: f.kind,
                group: storage.text(&f.group),
                key: storage.text(&f.key),
                label: storage.text(&f.label),
                value: f.value,
                minimum: f.minimum,
                maximum: f.maximum,
                step: f.step,
                text: storage.text(&f.text),
                choices: storage.text(&f.choices),
            })
            .collect();
        let guides: Vec<f64> = editor.guides.iter().map(|g| g.1).collect();
        let vertical: Vec<i32> = editor.guides.iter().map(|g| i32::from(g.0)).collect();
        let raw_editor = raw::OELinuxUISkinEditor {
            open: i32::from(editor.open),
            landscape: i32::from(editor.landscape),
            skin_name: storage.text(&editor.skin_name),
            selected: editor
                .selected
                .as_deref()
                .map_or(std::ptr::null(), |s| storage.text(s)),
            fields: fields.as_ptr(),
            field_count: fields.len(),
            guides: guides.as_ptr(),
            guide_vertical: vertical.as_ptr(),
            guide_count: guides.len(),
            can_undo: i32::from(editor.can_undo),
            can_redo: i32::from(editor.can_redo),
            skin: skin.as_ref().map_or(std::ptr::null(), |s| s as *const _),
        };
        // SAFETY: GTK-owner call; all pointers outlive it and C copies what it keeps.
        unsafe { raw::oe_linux_ui_set_skin_editor(self.pointer.as_ptr(), &raw_editor) };
    }
    pub fn copy_text(&self, text: &str) -> Result<()> {
        let text = CString::new(text)?;
        // SAFETY: GTK-owner call; C copies the text to the clipboard.
        unsafe { raw::oe_linux_ui_copy_text(self.pointer.as_ptr(), text.as_ptr()) };
        Ok(())
    }
    /// Diagnostics for the phone-skin tests (see oe_linux_ui_skin_state).
    pub fn skin_state(&self) -> Option<raw::OELinuxUISkinState> {
        let mut state = raw::OELinuxUISkinState::default();
        // SAFETY: GTK-owner query writing into a local struct.
        (unsafe { raw::oe_linux_ui_skin_state(self.pointer.as_ptr(), &mut state) } != 0)
            .then_some(state)
    }
    pub fn skin_touch(&self, finger: u32, x: f64, y: f64, phase: i32) -> bool {
        // SAFETY: GTK-owner call with plain values.
        unsafe { raw::oe_linux_ui_skin_touch(self.pointer.as_ptr(), finger, x, y, phase) != 0 }
    }
    pub fn skin_save_png(&self, path: &std::path::Path) -> Result<bool> {
        let path = CString::new(path.to_string_lossy().into_owned())?;
        // SAFETY: GTK-owner call; the path outlives it.
        Ok(unsafe { raw::oe_linux_ui_skin_save_png(self.pointer.as_ptr(), path.as_ptr()) } != 0)
    }
    /// Diagnostics: the showing action bar against the Luma phone rules.
    pub fn phone_bar(&self) -> Option<raw::OELinuxUIPhoneBar> {
        let mut bar = raw::OELinuxUIPhoneBar::default();
        // SAFETY: GTK-owner query writing into a local.
        (unsafe { raw::oe_linux_ui_phone_bar(self.pointer.as_ptr(), &mut bar) } != 0).then_some(bar)
    }
    /// Diagnostics: the centre of the on-screen control with this tooltip or words.
    pub fn widget_point(&self, text: &str) -> Option<(f64, f64)> {
        let text = std::ffi::CString::new(text).ok()?;
        let (mut x, mut y) = (0.0, 0.0);
        // SAFETY: GTK-owner query; the string outlives the call.
        (unsafe {
            raw::oe_linux_ui_widget_point(self.pointer.as_ptr(), text.as_ptr(), &mut x, &mut y)
        } != 0)
            .then_some((x, y))
    }
    /// Diagnostics: the first game's cover centre in window coordinates.
    pub fn first_game_point(&self) -> Option<(f64, f64)> {
        let (mut x, mut y) = (0.0, 0.0);
        // SAFETY: GTK-owner query writing into locals.
        (unsafe { raw::oe_linux_ui_first_game_point(self.pointer.as_ptr(), &mut x, &mut y) } != 0)
            .then_some((x, y))
    }
    /// Answers an open save sheet: 0 dismiss, 1 the primary, 2 Start Over.
    pub fn answer_sheet_for_test(&self, answer: i32) -> bool {
        // SAFETY: GTK-owner call with a plain value.
        unsafe { raw::oe_linux_ui_answer_sheet_for_test(self.pointer.as_ptr(), answer) != 0 }
    }
    pub fn close_for_test(&self) -> bool {
        // SAFETY: GTK-owner call.
        unsafe { raw::oe_linux_ui_close_for_test(self.pointer.as_ptr()) != 0 }
    }
    pub fn resize_for_test(&self, width: i32, height: i32) -> bool {
        // SAFETY: GTK-owner call with plain values.
        unsafe { raw::oe_linux_ui_resize_for_test(self.pointer.as_ptr(), width, height) != 0 }
    }
    /// Diagnostics: the library's minimum width and the window content's size.
    pub fn library_layout(&self) -> Option<(i32, i32, i32)> {
        let (mut minimum, mut width, mut height) = (0, 0, 0);
        // SAFETY: GTK-owner query writing into locals.
        let ok = unsafe {
            raw::oe_linux_ui_library_layout(
                self.pointer.as_ptr(),
                &mut minimum,
                &mut width,
                &mut height,
            )
        };
        (ok != 0).then_some((minimum, width, height))
    }
    pub fn save_window_png(&self, path: &std::path::Path) -> Result<bool> {
        let path = CString::new(path.to_string_lossy().into_owned())?;
        // SAFETY: GTK-owner call; the path outlives it.
        Ok(unsafe { raw::oe_linux_ui_save_window_png(self.pointer.as_ptr(), path.as_ptr()) } != 0)
    }
    pub fn skin_editor_drag(&self, part: &str, x: f64, y: f64) -> Result<bool> {
        let part = CString::new(part)?;
        // SAFETY: GTK-owner call; the id outlives it.
        Ok(
            unsafe {
                raw::oe_linux_ui_skin_editor_drag(self.pointer.as_ptr(), part.as_ptr(), x, y)
            } != 0,
        )
    }
    pub fn controller_route(&self) -> i32 {
        // SAFETY: immutable focus query on this GTK-confined facade owner.
        unsafe { raw::oe_linux_ui_controller_route(self.pointer.as_ptr()) }
    }
    pub fn navigate(&self, command: crate::navigation::Command) -> bool {
        // SAFETY: GTK-confined facade, validated Rust enum copied by value.
        unsafe { raw::oe_linux_ui_navigate(self.pointer.as_ptr(), command as i32) != 0 }
    }
    pub fn register(&self) -> bool {
        // SAFETY: initialized live facade, owning GTK thread.
        unsafe { raw::oe_linux_ui_register(self.pointer.as_ptr()) != 0 }
    }
    pub fn show_game(&self, title: &str, persistent: bool) -> Result<()> {
        let title = CString::new(title)?;
        // SAFETY: owning thread; text is copied synchronously.
        unsafe {
            raw::oe_linux_ui_set_save_available(self.pointer.as_ptr(), i32::from(persistent));
            raw::oe_linux_ui_show_game(self.pointer.as_ptr(), title.as_ptr())
        };
        Ok(())
    }
    pub fn select_system(&self, id: &str) -> Result<()> {
        let id = CString::new(id)?;
        // SAFETY: initialized live facade; C copies the identifier before returning.
        unsafe { raw::oe_linux_ui_select_system(self.pointer.as_ptr(), id.as_ptr()) };
        Ok(())
    }
    pub fn show_library(&self) {
        // SAFETY: initialized live facade, owning GTK thread.
        unsafe { raw::oe_linux_ui_show_library(self.pointer.as_ptr()) };
    }
    pub fn set_subtitle(&self, subtitle: &str) -> Result<()> {
        let subtitle = CString::new(subtitle)?;
        // SAFETY: live UI owner; C copies the subtitle before returning.
        unsafe { raw::oe_linux_ui_set_game_subtitle(self.pointer.as_ptr(), subtitle.as_ptr()) };
        Ok(())
    }
    /// A launch prompt over the library window (see oe_linux_ui_show_launch_prompt).
    pub fn launch_prompt(&self, prompt: &Prompt, present: bool) -> Result<()> {
        let text = |value: &str| CString::new(value);
        let (title, message) = (text(&prompt.title)?, text(&prompt.message)?);
        let problem = prompt.problem.as_deref().map(text).transpose()?;
        let (label, identifier) = (text(&prompt.action_label)?, text(&prompt.identifier)?);
        // SAFETY: live UI owner on its thread; C copies every string before returning.
        let accepted = unsafe {
            raw::oe_linux_ui_show_launch_prompt(
                self.pointer.as_ptr(),
                title.as_ptr(),
                message.as_ptr(),
                problem.as_ref().map_or(std::ptr::null(), |p| p.as_ptr()),
                label.as_ptr(),
                prompt.action as i32,
                identifier.as_ptr(),
                i32::from(present),
            )
        };
        if accepted == 0 {
            return Err(invalid("The launch prompt could not be shown."));
        }
        Ok(())
    }
    pub fn dismiss_launch_prompt(&self) {
        // SAFETY: live UI owner on its thread.
        unsafe { raw::oe_linux_ui_dismiss_launch_prompt(self.pointer.as_ptr()) };
    }
    pub fn key_label(&self, key: u32) -> String {
        // SAFETY: native returns an immutable GDK/static name, copied immediately.
        let name = unsafe { raw::oe_linux_ui_key_name(key) };
        if name.is_null() {
            return "Unknown Key".into();
        }
        // SAFETY: native contract guarantees a terminated immutable string.
        unsafe { CStr::from_ptr(name) }
            .to_string_lossy()
            .into_owned()
    }
    pub fn set_paused(&self, paused: bool) {
        // SAFETY: initialized live facade, owning GTK thread.
        unsafe { raw::oe_linux_ui_set_game_paused(self.pointer.as_ptr(), i32::from(paused)) };
    }
}
impl Drop for Ui {
    fn drop(&mut self) {
        let mut gate = self
            .context
            .sink
            .gate
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        *gate = None;
        // SAFETY: thread-confined owner; gate excludes all concurrent Sink calls.
        // Clear callbacks before releasing the context, including queued commands.
        unsafe {
            raw::oe_linux_ui_set_callbacks(self.pointer.as_ptr(), std::ptr::null());
            raw::oe_linux_ui_destroy(self.pointer.as_ptr())
        };
    }
}

// SAFETY of callback helpers: only the C table installed above calls them; its
// context is stable until callbacks are cleared, always on GTK's owning thread.
unsafe fn text(pointer: *const c_char) -> String {
    if pointer.is_null() {
        return String::new();
    }
    // SAFETY: facade callback strings are borrowed, NUL-terminated C strings.
    unsafe { CStr::from_ptr(pointer) }
        .to_string_lossy()
        .into_owned()
}
unsafe fn file_path(pointer: *const c_char) -> std::path::PathBuf {
    use std::os::unix::ffi::OsStrExt;
    if pointer.is_null() {
        return std::path::PathBuf::new();
    }
    // SAFETY: facade callback paths are terminated native filesystem bytes.
    std::ffi::OsStr::from_bytes(unsafe { CStr::from_ptr(pointer) }.to_bytes()).into()
}
unsafe fn optional_text(pointer: *const c_char) -> Option<String> {
    if pointer.is_null() {
        None
    } else {
        // SAFETY: same callback string contract as text().
        Some(unsafe { text(pointer) })
    }
}
unsafe fn invoke(context: *mut c_void, operation: impl FnOnce(&dyn Delegate)) {
    // SAFETY: callback context is the stable Box owned by Ui.
    let context = unsafe { &*context.cast::<Context>() };
    if std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        operation(&*context.delegate)
    }))
    .is_err()
    {
        let _ = context
            .sink
            .error("An application action failed. Please try again.");
    }
}

unsafe extern "C" fn touch_input(
    context: *mut c_void,
    generation: u64,
    control: *const c_char,
    pressed: i32,
) {
    // SAFETY: callback strings/context are borrowed from the live facade;
    // invoke contains panics, and the delegate only queues an owned intent.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Touch {
                generation,
                control: text(control),
                pressed: pressed != 0,
            })
        })
    };
}
unsafe extern "C" fn skin_pointer(
    context: *mut c_void,
    generation: u64,
    screen: u32,
    x: f64,
    y: f64,
    pressed: i32,
) {
    // SAFETY: callback table and context are owned together by Ui.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::SkinPointer {
                generation,
                screen,
                x,
                y,
                pressed: pressed != 0,
            })
        })
    };
}
unsafe extern "C" fn skin_stick(
    context: *mut c_void,
    generation: u64,
    part: *const c_char,
    x: f64,
    y: f64,
    active: i32,
) {
    // SAFETY: the borrowed part id is copied before the event is queued.
    unsafe {
        let part = text(part);
        invoke(context, |delegate| {
            delegate.event(Event::SkinStick {
                generation,
                part,
                x,
                y,
                active: active != 0,
            })
        })
    };
}
unsafe extern "C" fn skin_command(
    context: *mut c_void,
    command: u32,
    target: *const c_char,
    key: *const c_char,
    text_value: *const c_char,
    x: f64,
    y: f64,
) {
    // SAFETY: borrowed callback strings are copied before the event is queued.
    unsafe {
        let (target, key, text_value) = (
            optional_text(target),
            optional_text(key),
            optional_text(text_value),
        );
        invoke(context, |delegate| {
            delegate.event(Event::SkinCommand {
                command,
                target,
                key,
                text: text_value,
                x,
                y,
            })
        })
    };
}
unsafe extern "C" fn sort_changed(context: *mut c_void, mode: u32) {
    // SAFETY: copied callback table and context are owned together by Ui.
    unsafe { invoke(context, |delegate| delegate.event(Event::Sort(mode))) };
}

macro_rules! action_callback {
    ($name:ident,$event:expr) => {
        unsafe extern "C" fn $name(context: *mut c_void) {
            // SAFETY: callback table and context are owned together by Ui.
            unsafe { invoke(context, |delegate| delegate.event($event)) };
        }
    };
}
action_callback!(organize, Event::Organize);
action_callback!(load_more, Event::LoadMore);
action_callback!(load_more_saves, Event::LoadMoreSaves);
action_callback!(load_more_screenshots, Event::LoadMoreScreenshots);
action_callback!(quit_requested, Event::Quit);
action_callback!(cancel_capture, Event::CancelCapture);
action_callback!(close, Event::CloseGame);
action_callback!(reset, Event::Reset);
action_callback!(save, Event::Save);
action_callback!(screenshot, Event::Screenshot);
action_callback!(release, Event::ReleaseInputs);
action_callback!(diagnostic, Event::Diagnostic);

unsafe extern "C" fn library(context: *mut c_void, kind: i32, id: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Library {
                kind,
                id: optional_text(id),
            })
        })
    };
}

unsafe extern "C" fn selected(context: *mut c_void, id: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Selected(optional_text(id)))
        })
    };
}

unsafe extern "C" fn search(context: *mut c_void, value: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Search(text(value)))
        })
    };
}

unsafe extern "C" fn import(context: *mut c_void, path: *const c_char, origin: i32) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Import {
                path: file_path(path),
                origin,
            })
        })
    };
}

unsafe extern "C" fn collection(context: *mut c_void, value: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::NewCollection(text(value)))
        })
    };
}

unsafe extern "C" fn export(context: *mut c_void, value: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Export(file_path(value)))
        })
    };
}

unsafe extern "C" fn play(context: *mut c_void, id: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe { invoke(context, |delegate| delegate.event(Event::Play(text(id)))) };
}

unsafe extern "C" fn game_action(context: *mut c_void, id: *const c_char, kind: i32, value: u32) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::GameAction {
                id: text(id),
                kind,
                value,
            })
        })
    };
}

unsafe extern "C" fn pause(context: *mut c_void, active: i32) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Pause(active != 0))
        })
    };
}

unsafe extern "C" fn load(context: *mut c_void, id: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe { invoke(context, |delegate| delegate.event(Event::Load(text(id)))) };
}

unsafe extern "C" fn preference(context: *mut c_void, kind: i32, active: i32) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Preference {
                kind,
                active: active != 0,
            })
        })
    };
}

unsafe extern "C" fn install(context: *mut c_void, id: *const c_char, path: *const c_char) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::InstallBios {
                id: text(id),
                path: file_path(path),
            })
        })
    };
}

unsafe extern "C" fn bind(
    context: *mut c_void,
    system: *const c_char,
    player: u32,
    device: *const c_char,
    control: *const c_char,
    key: u32,
) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Bind {
                system: text(system),
                player,
                device: text(device),
                control: text(control),
                key,
            })
        })
    };
}

unsafe extern "C" fn capture(
    context: *mut c_void,
    system: *const c_char,
    player: u32,
    device: *const c_char,
    control: *const c_char,
) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Capture {
                system: text(system),
                player,
                device: text(device),
                control: text(control),
            })
        })
    };
}

unsafe extern "C" fn reset_bindings(
    context: *mut c_void,
    system: *const c_char,
    player: u32,
    device: *const c_char,
) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::ResetBindings {
                system: text(system),
                player,
                device: text(device),
            })
        })
    };
}

unsafe extern "C" fn controller_player(context: *mut c_void, device: *const c_char, player: u32) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::ControllerPlayer {
                device: text(device),
                player,
            })
        })
    };
}

unsafe extern "C" fn volume(context: *mut c_void, value: f64) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe { invoke(context, |delegate| delegate.event(Event::Volume(value))) };
}

unsafe extern "C" fn key(context: *mut c_void, key: u32, code: u32, modifiers: u32, pressed: i32) {
    // SAFETY: borrowed facade arguments are converted before this callback returns.
    unsafe {
        invoke(context, |delegate| {
            delegate.event(Event::Key {
                key,
                code,
                modifiers,
                pressed: pressed != 0,
            })
        })
    };
}

unsafe extern "C" fn dispatch(context: *mut c_void) {
    // SAFETY: stable context, dispatched on GTK's owning thread.
    unsafe { invoke(context, |delegate| delegate.dispatch()) };
}

#[path = "native_model.rs"]
mod model;
pub use model::*;

unsafe extern "C" fn key_is_bound(pointer: *mut c_void, key: u32) -> i32 {
    // SAFETY: Ui owns this stable context until its callback table is cleared.
    let context = unsafe { &*pointer.cast::<Context>() };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        i32::from(context.delegate.key_is_bound(key))
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn poll(pointer: *mut c_void, monotonic: f64) {
    // SAFETY: stable callback context, GLib source runs on GTK's owning thread.
    unsafe { invoke(pointer, |delegate| delegate.poll(monotonic)) };
}
