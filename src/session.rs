// SPDX-License-Identifier: BSD-3-Clause
//! On-demand core worker. GTK never owns or executes an emulator instance.
use crate::{
    Result,
    core::{Instance, MAX_STATE_BYTES, Output, frame_interval},
    core_registry::InstalledCore,
    hardware_save::HardwareSave,
    invalid,
};
use std::{
    collections::{BTreeMap, BTreeSet, VecDeque},
    path::PathBuf,
    sync::{
        Arc, Condvar, Mutex,
        atomic::{AtomicBool, AtomicU64, Ordering},
        mpsc,
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};

const COMMAND_LIMIT: usize = 16;
/// How often a running game's own save is compared with what is on disk. A game
/// that saves is written within this long; one that does not costs one copy.
const HARDWARE_FLUSH: Duration = Duration::from_secs(2);
const CONTROL_LIMIT: usize = 1024;

/// Input latency, from the moment a press reached the application (the touch
/// callback, see [`Control::input_since`]) to the core's `set_input`, in
/// microseconds. Process-wide: the diagnostics read it.
static INPUT_COUNT: AtomicU64 = AtomicU64::new(0);
static INPUT_TOTAL_US: AtomicU64 = AtomicU64::new(0);
static INPUT_MAX_US: AtomicU64 = AtomicU64::new(0);
/// (inputs measured, mean µs, max µs) since the last reset.
pub fn input_latency() -> (u64, u64, u64) {
    let count = INPUT_COUNT.load(Ordering::Relaxed);
    let total = INPUT_TOTAL_US.load(Ordering::Relaxed);
    (
        count,
        total.checked_div(count).unwrap_or(0),
        INPUT_MAX_US.load(Ordering::Relaxed),
    )
}
pub fn reset_input_latency() {
    INPUT_COUNT.store(0, Ordering::Relaxed);
    INPUT_TOTAL_US.store(0, Ordering::Relaxed);
    INPUT_MAX_US.store(0, Ordering::Relaxed);
}
/// Every value handed to a core's `set_input`, with when (tests and
/// OPENLATOR_DEBUG_TOUCH read it). Off unless [`log_inputs`] turned it on.
static INPUT_LOG_ON: AtomicBool = AtomicBool::new(false);
static INPUT_LOG: Mutex<Vec<(String, f32, Instant)>> = Mutex::new(Vec::new());
pub fn log_inputs(on: bool) {
    INPUT_LOG_ON.store(on, Ordering::Relaxed);
    INPUT_LOG.lock().unwrap_or_else(|e| e.into_inner()).clear();
}
pub fn input_log() -> Vec<(String, f32, Instant)> {
    INPUT_LOG.lock().unwrap_or_else(|e| e.into_inner()).clone()
}
fn debug_inputs() -> bool {
    static ON: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *ON.get_or_init(|| {
        std::env::var("OPENLATOR_DEBUG_TOUCH").is_ok_and(|v| !v.is_empty() && v != "0")
    })
}
/// Writes a diagnostic line to stderr only if that cannot block (stderr is
/// often the journal's socket; a throttled journal must never stall a core).
fn write_now(line: &str) {
    #[repr(C)]
    struct PollFd {
        fd: i32,
        events: i16,
        revents: i16,
    }
    unsafe extern "C" {
        fn poll(fds: *mut PollFd, count: std::ffi::c_ulong, timeout: i32) -> i32;
        fn send(fd: i32, buf: *const u8, len: usize, flags: i32) -> isize;
        fn write(fd: i32, buf: *const std::ffi::c_void, len: usize) -> isize;
    }
    const POLLOUT: i16 = 4;
    const MSG_DONTWAIT: i32 = 0x40;
    const MSG_NOSIGNAL: i32 = 0x4000;
    const ENOTSOCK: i32 = 88;
    let mut ready = PollFd {
        fd: 2,
        events: POLLOUT,
        revents: 0,
    };
    // SAFETY: one valid pollfd; the buffers outlive the calls; fd 2 is only written.
    unsafe {
        if poll(&mut ready, 1, 0) != 1 || ready.revents & POLLOUT == 0 {
            return;
        }
        if send(2, line.as_ptr(), line.len(), MSG_DONTWAIT | MSG_NOSIGNAL) < 0
            && std::io::Error::last_os_error().raw_os_error() == Some(ENOTSOCK)
        {
            let _ = write(2, line.as_ptr().cast(), line.len());
        }
    }
}
fn set_input(
    core: &mut Instance,
    player: u32,
    control: &str,
    value: f32,
    since: Option<Instant>,
) -> Result<()> {
    core.set_input(player, control, value)?;
    if INPUT_LOG_ON.load(Ordering::Relaxed) {
        let mut log = INPUT_LOG.lock().unwrap_or_else(|e| e.into_inner());
        if log.len() < 65536 {
            log.push((control.to_owned(), value, Instant::now()));
        }
    }
    if debug_inputs() {
        let waited = since.map_or(0.0, |s| s.elapsed().as_secs_f64() * 1000.0);
        write_now(&format!(
            "openlator input: player={player} {control}={value:.2} after {waited:.1}ms\n"
        ));
    }
    Ok(())
}
fn record_input_latency(since: Instant) {
    let us = u64::try_from(since.elapsed().as_micros()).unwrap_or(u64::MAX);
    INPUT_COUNT.fetch_add(1, Ordering::Relaxed);
    INPUT_TOTAL_US.fetch_add(us, Ordering::Relaxed);
    INPUT_MAX_US.fetch_max(us, Ordering::Relaxed);
}

pub enum Source {
    Diagnostic,
    Installed(Box<InstalledCore>),
}
#[derive(Clone, Debug, PartialEq)]
pub enum Phase {
    Starting,
    Running,
    Paused,
    Stopped,
    Failed(String),
}
#[derive(Clone, Debug)]
pub struct Status {
    pub phase: Phase,
    pub identifier: Option<String>,
    pub name: Option<String>,
    pub version: Option<String>,
}

enum Command {
    Pause(bool),
    Reset,
    Save(mpsc::SyncSender<Result<Vec<u8>>>, StateTask),
    Load(Vec<u8>, mpsc::SyncSender<Result<()>>, StateTask),
}
struct Inbox {
    commands: VecDeque<Command>,
    inputs: BTreeMap<(u32, String), f32>,
    /// Presses a later release overwrote before the core saw them (a tap shorter
    /// than the worker's turn): each still reaches the core, for one frame.
    taps: BTreeMap<(u32, String), f32>,
    /// When the oldest pending input arrived (for the latency figures).
    since: Option<Instant>,
    stop: bool,
}
struct Shared {
    inbox: Mutex<Inbox>,
    ready: Condvar,
    state_busy: Arc<AtomicBool>,
    status: Mutex<Status>,
    wake: Box<dyn Fn() + Send + Sync>,
}

struct StatePermit(Arc<AtomicBool>);
impl Drop for StatePermit {
    fn drop(&mut self) {
        self.0.store(false, Ordering::Release);
    }
}
#[derive(Default)]
struct StateReady {
    done: Mutex<bool>,
    changed: Condvar,
}
struct StateTask {
    permit: Option<Arc<StatePermit>>,
    ready: Arc<StateReady>,
}
impl Drop for StateTask {
    fn drop(&mut self) {
        // Release producer ownership BEFORE exposing the result. A blocking
        // receiver can immediately issue another operation after dropping its
        // reply, without racing this command's final reference release.
        drop(self.permit.take());
        *self
            .ready
            .done
            .lock()
            .unwrap_or_else(|error| error.into_inner()) = true;
        self.ready.changed.notify_all();
    }
}
/// Reservation covers execution and retained reply. A receiver dropped early
/// cannot admit another large command until the producer releases its payload.
pub struct StateReply<T> {
    receiver: mpsc::Receiver<Result<T>>,
    _permit: Arc<StatePermit>,
    ready: Arc<StateReady>,
}
impl<T> StateReply<T> {
    pub fn try_recv(&self) -> std::result::Result<Result<T>, mpsc::TryRecvError> {
        if !*self
            .ready
            .done
            .lock()
            .unwrap_or_else(|error| error.into_inner())
        {
            return Err(mpsc::TryRecvError::Empty);
        }
        self.receiver.try_recv()
    }
    pub fn recv_timeout(
        &self,
        timeout: std::time::Duration,
    ) -> std::result::Result<Result<T>, mpsc::RecvTimeoutError> {
        let start = Instant::now();
        let done = self
            .ready
            .done
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        let (done, _) = self
            .ready
            .changed
            .wait_timeout_while(done, timeout, |done| !*done)
            .unwrap_or_else(|error| error.into_inner());
        if !*done {
            return Err(mpsc::RecvTimeoutError::Timeout);
        }
        drop(done);
        self.receiver
            .recv_timeout(timeout.saturating_sub(start.elapsed()))
    }
}

/// A handle belongs to one game generation. Old handles cannot address a newer
/// session. Input is latest-state coalesced, so a full command queue never drops
/// a key release. Only one state payload can be pending at a time.
#[derive(Clone)]
pub struct Control {
    shared: Arc<Shared>,
}
impl Control {
    pub fn status(&self) -> Status {
        self.shared.status.lock().unwrap().clone()
    }
    pub fn pause(&self, paused: bool) -> Result<()> {
        self.enqueue(Command::Pause(paused))
    }
    pub fn reset(&self) -> Result<()> {
        self.enqueue(Command::Reset)
    }
    pub fn save(&self) -> Result<StateReply<Vec<u8>>> {
        let (send, receive) = mpsc::sync_channel(1);
        let permit = self.state_permit()?;
        let ready = Arc::<StateReady>::default();
        self.enqueue(Command::Save(
            send,
            StateTask {
                permit: Some(permit.clone()),
                ready: ready.clone(),
            },
        ))?;
        Ok(StateReply {
            receiver: receive,
            _permit: permit,
            ready,
        })
    }
    pub fn load(&self, bytes: Vec<u8>) -> Result<StateReply<()>> {
        if bytes.is_empty() || bytes.len() > MAX_STATE_BYTES {
            return Err(invalid("Invalid save-state payload size."));
        }
        let (send, receive) = mpsc::sync_channel(1);
        let permit = self.state_permit()?;
        let ready = Arc::<StateReady>::default();
        self.enqueue(Command::Load(
            bytes,
            send,
            StateTask {
                permit: Some(permit.clone()),
                ready: ready.clone(),
            },
        ))?;
        Ok(StateReply {
            receiver: receive,
            _permit: permit,
            ready,
        })
    }
    fn state_permit(&self) -> Result<Arc<StatePermit>> {
        self.shared
            .state_busy
            .compare_exchange(false, true, Ordering::AcqRel, Ordering::Acquire)
            .map_err(|_| invalid("A save-state operation is already in progress."))?;
        Ok(Arc::new(StatePermit(self.shared.state_busy.clone())))
    }
    fn enqueue(&self, command: Command) -> Result<()> {
        let mut inbox = self.shared.inbox.lock().unwrap();
        if inbox.stop {
            return Err(invalid("The game session has stopped."));
        }
        if inbox.commands.len() >= COMMAND_LIMIT {
            return Err(invalid("The game is still handling earlier commands."));
        }
        inbox.commands.push_back(command);
        self.shared.ready.notify_one();
        Ok(())
    }
    pub fn input(&self, player: u32, control: &str, value: f32) -> Result<()> {
        self.input_since(player, control, value, Instant::now())
    }
    /// An input that reached the application at `since` (latency is measured from there).
    pub fn input_since(
        &self,
        player: u32,
        control: &str,
        value: f32,
        since: Instant,
    ) -> Result<()> {
        if player >= 32 || control.is_empty() || control.len() > 128 || !value.is_finite() {
            return Err(invalid("Invalid controller input."));
        }
        let mut inbox = self.shared.inbox.lock().unwrap();
        if inbox.stop {
            return Err(invalid("The game session has stopped."));
        }
        let key = (player, control.to_owned());
        if !inbox.inputs.contains_key(&key) && inbox.inputs.len() >= CONTROL_LIMIT {
            return Err(invalid("Too many pending controller inputs."));
        }
        let value = value.clamp(-1.0, 1.0);
        if let Some(pending) = inbox.inputs.insert(key.clone(), value) {
            if pending != 0.0 && value == 0.0 {
                inbox.taps.insert(key, pending);
            }
        }
        inbox.since = Some(inbox.since.map_or(since, |old| old.min(since)));
        self.shared.ready.notify_one();
        Ok(())
    }
    /// Stop is outside the command queue and wakes a paused worker immediately.
    pub fn stop(&self) {
        self.shared.inbox.lock().unwrap().stop = true;
        self.shared.ready.notify_one();
    }
}

pub struct Session {
    pub control: Control,
    worker: Option<JoinHandle<()>>,
}
impl Session {
    pub fn spawn<F, W>(source: Source, rom: Option<PathBuf>, output: F, wake: W) -> Result<Self>
    where
        F: FnOnce() -> Result<Box<dyn Output>> + Send + 'static,
        W: Fn() + Send + Sync + 'static,
    {
        Self::spawn_with_save(source, rom, None, output, wake)
    }
    /// `hardware` is the game's own save slot: loaded into the core before it
    /// starts, written back while it runs, when it pauses and when it stops.
    pub fn spawn_with_save<F, W>(
        source: Source,
        rom: Option<PathBuf>,
        hardware: Option<HardwareSave>,
        output: F,
        wake: W,
    ) -> Result<Self>
    where
        F: FnOnce() -> Result<Box<dyn Output>> + Send + 'static,
        W: Fn() + Send + Sync + 'static,
    {
        let shared = Arc::new(Shared {
            inbox: Mutex::new(Inbox {
                commands: VecDeque::with_capacity(COMMAND_LIMIT),
                inputs: BTreeMap::new(),
                taps: BTreeMap::new(),
                since: None,
                stop: false,
            }),
            ready: Condvar::new(),
            state_busy: Arc::new(AtomicBool::new(false)),
            status: Mutex::new(Status {
                phase: Phase::Starting,
                identifier: None,
                name: None,
                version: None,
            }),
            wake: Box::new(wake),
        });
        let owned = shared.clone();
        let worker = thread::Builder::new()
            .name("openemu-core".into())
            .spawn(move || {
                let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                    run(&owned, source, rom, hardware, output)
                }));
                let phase = match result {
                    Ok(Ok(())) => Phase::Stopped,
                    Ok(Err(error)) => Phase::Failed(error.to_string()),
                    Err(_) => Phase::Failed("The core worker crashed.".into()),
                };
                // Release queued replies/payloads and reject stale handles on every exit.
                let mut inbox = owned.inbox.lock().unwrap_or_else(|e| e.into_inner());
                inbox.stop = true;
                inbox.commands.clear();
                inbox.inputs.clear();
                inbox.taps.clear();
                drop(inbox);
                set_phase(&owned, phase);
            })?;
        Ok(Self {
            control: Control { shared },
            worker: Some(worker),
        })
    }
    pub fn stop(mut self) {
        self.join();
    }
    fn join(&mut self) {
        self.control.stop();
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}
impl Drop for Session {
    fn drop(&mut self) {
        self.join();
    }
}

fn set_phase(shared: &Shared, phase: Phase) {
    shared
        .status
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .phase = phase;
    (shared.wake)();
}

/// Owns the game's own save while the core runs. Writes happen on their own
/// thread so a slow disk never costs a frame; stopping waits for the last one.
struct Battery {
    last: Vec<u8>,
    checked: Instant,
    writer: BatteryWriter,
}
impl Battery {
    fn start(store: HardwareSave, core: &mut Instance) -> Result<Option<Self>> {
        if core.read_hardware_save()?.is_none() {
            return Ok(None);
        }
        // An unreadable save stops the game: starting blank would overwrite it.
        let bytes = store
            .load()
            .map_err(|error| invalid(format!("This game's save could not be read: {error}")))?;
        if !bytes.is_empty() {
            core.write_hardware_save(&bytes)?;
        }
        let last = core.read_hardware_save()?.unwrap_or_default();
        let writer = BatteryWriter::start(store)?;
        Ok(Some(Self {
            last,
            checked: Instant::now(),
            writer,
        }))
    }
    fn flush(&mut self, core: &mut Instance) {
        self.checked = Instant::now();
        match core.read_hardware_save() {
            Ok(Some(bytes)) if !bytes.is_empty() && bytes != self.last => {
                self.writer.write(bytes.clone());
                self.last = bytes;
            }
            Ok(_) => self.writer.again(),
            Err(error) => eprintln!("OpenLator: the game's save could not be read: {error}"),
        }
    }
    fn due(&self) -> bool {
        self.checked.elapsed() >= HARDWARE_FLUSH
    }
}

/// Writes saves on its own thread. One that fails stays in hand and is tried
/// again at the next flush, and once more at the end.
struct BatteryWriter {
    /// `None` asks for what failed before.
    sender: Option<mpsc::Sender<Option<Vec<u8>>>>,
    thread: Option<thread::JoinHandle<()>>,
}
impl BatteryWriter {
    fn start(store: HardwareSave) -> Result<Self> {
        let (sender, receiver) = mpsc::channel::<Option<Vec<u8>>>();
        let thread = thread::Builder::new()
            .name("openemu-battery".into())
            .spawn(move || {
                let mut unwritten = None;
                let write = |unwritten: &mut Option<Vec<u8>>| {
                    let result = unwritten.as_ref().map(|bytes| store.persist(bytes));
                    match result {
                        Some(Err(error)) => {
                            eprintln!("OpenLator: the game's save could not be written: {error}");
                        }
                        _ => *unwritten = None,
                    }
                };
                for bytes in receiver {
                    unwritten = bytes.or(unwritten);
                    write(&mut unwritten);
                }
                write(&mut unwritten);
            })?;
        Ok(Self {
            sender: Some(sender),
            thread: Some(thread),
        })
    }
    fn write(&self, bytes: Vec<u8>) {
        if let Some(sender) = &self.sender {
            let _ = sender.send(Some(bytes));
        }
    }
    fn again(&self) {
        if let Some(sender) = &self.sender {
            let _ = sender.send(None);
        }
    }
}
impl Drop for BatteryWriter {
    fn drop(&mut self) {
        drop(self.sender.take());
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}

fn run<F>(
    shared: &Shared,
    source: Source,
    rom: Option<PathBuf>,
    hardware: Option<HardwareSave>,
    output: F,
) -> Result<()>
where
    F: FnOnce() -> Result<Box<dyn Output>>,
{
    let mut core = match source {
        Source::Diagnostic => Instance::test_pattern(output()?)?,
        Source::Installed(installed) => Instance::load_plugin(&installed, output()?)?,
    };
    core.load_rom(rom.as_deref())?;
    let mut battery = match hardware {
        Some(store) => Battery::start(store, &mut core)?,
        None => None,
    };
    let result = play(shared, &mut core, &mut battery);
    // The game's own save is never optional: written on every way out.
    if let Some(battery) = &mut battery {
        battery.flush(&mut core);
    }
    let stopped = core.stop();
    if let Some(battery) = &mut battery {
        battery.flush(&mut core);
    }
    drop(battery);
    result.and(stopped)
}

fn play(shared: &Shared, core: &mut Instance, battery: &mut Option<Battery>) -> Result<()> {
    core.start()?;
    let interval = frame_interval(core.frame_rate()?)?;
    {
        let mut status = shared.status.lock().unwrap();
        status.identifier = Some(core.identifier.clone());
        status.name = Some(core.display_name.clone());
        status.version = Some(core.version.clone());
    }
    set_phase(shared, Phase::Running);
    let mut paused = false;
    let mut deadline = Instant::now();
    let mut commands = VecDeque::with_capacity(COMMAND_LIMIT);
    // A press is held for at least one frame: a release that arrives before the
    // frame that would see the press waits for it (no tap is ever lost).
    let mut fresh = BTreeSet::new();
    let mut deferred = BTreeMap::new();
    loop {
        let mut inbox = shared.inbox.lock().unwrap();
        while !inbox.stop
            && inbox.commands.is_empty()
            && inbox.inputs.is_empty()
            && (paused || Instant::now() < deadline)
        {
            inbox = if paused {
                shared.ready.wait(inbox).unwrap()
            } else {
                let wait = deadline.saturating_duration_since(Instant::now());
                shared.ready.wait_timeout(inbox, wait).unwrap().0
            };
        }
        if inbox.stop {
            break;
        }
        std::mem::swap(&mut commands, &mut inbox.commands);
        let inputs = std::mem::take(&mut inbox.inputs);
        let taps = std::mem::take(&mut inbox.taps);
        let since = inbox.since.take();
        drop(inbox);
        for ((player, control), value) in taps {
            set_input(core, player, &control, value, since)?;
            if !paused {
                fresh.insert((player, control));
            }
        }
        for (key, value) in inputs {
            if value == 0.0 && fresh.contains(&key) {
                deferred.insert(key, value);
                continue;
            }
            set_input(core, key.0, &key.1, value, since)?;
            deferred.remove(&key);
            if value != 0.0 && !paused {
                fresh.insert(key);
            }
        }
        if let Some(since) = since {
            record_input_latency(since);
        }
        while let Some(command) = commands.pop_front() {
            match command {
                Command::Pause(value) => {
                    fresh.clear();
                    for ((player, control), released) in std::mem::take(&mut deferred) {
                        set_input(core, player, &control, released, None)?;
                    }
                    core.pause(value)?;
                    paused = value;
                    deadline = Instant::now();
                    if value {
                        if let Some(battery) = battery {
                            battery.flush(core);
                        }
                    }
                    set_phase(shared, if value { Phase::Paused } else { Phase::Running });
                }
                Command::Reset => core.reset()?,
                Command::Save(reply, task) => {
                    let result = core.serialize();
                    let _ = reply.try_send(result);
                    drop(task);
                    (shared.wake)();
                }
                Command::Load(bytes, reply, task) => {
                    let result = core.deserialize(&bytes);
                    let _ = reply.try_send(result);
                    drop(bytes);
                    drop(task);
                    (shared.wake)();
                }
            }
        }
        if !paused && Instant::now() >= deadline {
            core.execute_frame()?;
            fresh.clear();
            for ((player, control), value) in std::mem::take(&mut deferred) {
                set_input(core, player, &control, value, None)?;
            }
            // No catch-up burst after a stall: bounded latency and CPU work.
            let next = deadline + interval;
            let now = Instant::now();
            deadline = if next <= now { now + interval } else { next };
            if let Some(battery) = battery.as_mut().filter(|battery| battery.due()) {
                battery.flush(core);
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::core::VideoFrame;
    use std::{
        sync::atomic::{AtomicUsize, Ordering},
        time::Duration,
    };
    struct Counter(Arc<AtomicUsize>);
    impl Output for Counter {
        fn video(&mut self, _: VideoFrame<'_>) -> Result<()> {
            self.0.fetch_add(1, Ordering::Relaxed);
            Ok(())
        }
    }
    fn wait_for(test: impl Fn() -> bool) {
        let limit = Instant::now() + Duration::from_secs(3);
        while !test() {
            assert!(
                Instant::now() < limit,
                "worker did not reach expected state"
            );
            thread::sleep(Duration::from_millis(2));
        }
    }
    #[test]
    fn paused_state_reply_wakes_owner_and_retains_exclusive_reservation() {
        let (send, signals) = mpsc::channel();
        let session = Session::spawn(
            Source::Diagnostic,
            None,
            || Ok(Box::new(Counter(Arc::new(AtomicUsize::new(0))))),
            move || {
                let _ = send.send(());
            },
        )
        .unwrap();
        let control = session.control.clone();
        wait_for(|| control.status().phase == Phase::Running);
        // Consume Running notification before requesting Paused, then consume its
        // notification. No subsequent phase change can masquerade as a state wake.
        signals.recv_timeout(Duration::from_secs(2)).unwrap();
        control.pause(true).unwrap();
        signals.recv_timeout(Duration::from_secs(2)).unwrap();
        assert_eq!(control.status().phase, Phase::Paused);
        let response = control.save().unwrap();
        let bytes = response
            .recv_timeout(Duration::from_secs(2))
            .unwrap()
            .unwrap();
        signals
            .recv_timeout(Duration::from_secs(2))
            .expect("save completed without waking UI");
        assert!(
            control.save().is_err(),
            "retained reply released state reservation early"
        );
        drop(response);
        let response = control.load(bytes).unwrap();
        response
            .recv_timeout(Duration::from_secs(2))
            .unwrap()
            .unwrap();
        signals
            .recv_timeout(Duration::from_secs(2))
            .expect("load completed without waking UI");
        assert!(control.save().is_err());
        drop(response);
        let response = control.save().unwrap();
        response
            .recv_timeout(Duration::from_secs(2))
            .unwrap()
            .unwrap();
        drop(response);
        session.stop();
    }
    #[test]
    fn worker_runs_pauses_saves_and_stops_without_a_display_clock() {
        let frames = Arc::new(AtomicUsize::new(0));
        let output = frames.clone();
        let session = Session::spawn(
            Source::Diagnostic,
            None,
            move || Ok(Box::new(Counter(output))),
            || {},
        )
        .unwrap();
        let control = session.control.clone();
        wait_for(|| frames.load(Ordering::Relaxed) >= 3);
        control.pause(true).unwrap();
        wait_for(|| control.status().phase == Phase::Paused);
        let count = frames.load(Ordering::Relaxed);
        thread::sleep(Duration::from_millis(50));
        assert_eq!(count, frames.load(Ordering::Relaxed));
        control.input(0, "A", 1.0).unwrap();
        control.input(0, "A", 0.0).unwrap();
        let state = control
            .save()
            .unwrap()
            .recv_timeout(Duration::from_secs(2))
            .unwrap()
            .unwrap();
        control
            .load(state)
            .unwrap()
            .recv_timeout(Duration::from_secs(2))
            .unwrap()
            .unwrap();
        control.pause(false).unwrap();
        wait_for(|| frames.load(Ordering::Relaxed) > count);
        session.stop();
        assert_eq!(control.status().phase, Phase::Stopped);
        assert!(control.input(0, "A", 0.0).is_err());
    }
    #[test]
    fn game_save_is_loaded_before_start_and_written_on_pause_and_stop() {
        let root = crate::TestDirectory::new();
        let store = HardwareSave::new(
            root.0.join("Battery Saves/game.sav"),
            &root.0.join("game.bin"),
        );
        let mut saved = vec![0u8; 64];
        saved[1] = 7;
        store.persist(&saved).unwrap();
        let session = Session::spawn_with_save(
            Source::Diagnostic,
            None,
            Some(store.clone()),
            || Ok(Box::new(Counter(Arc::new(AtomicUsize::new(0))))),
            || {},
        )
        .unwrap();
        let control = session.control.clone();
        wait_for(|| control.status().phase == Phase::Running);
        // Unchanged bytes are never rewritten.
        thread::sleep(Duration::from_millis(30));
        assert!(!root.0.join("Battery Saves/game.sav.bak").exists());
        control.input(0, "TestButtonA", 1.0).unwrap();
        control.pause(true).unwrap();
        wait_for(|| control.status().phase == Phase::Paused);
        // The core continued from the loaded save (7) and pausing wrote it.
        wait_for(|| std::fs::read(store.path()).unwrap()[1] == 8);
        control.input(0, "TestButtonA", 0.0).unwrap();
        thread::sleep(Duration::from_millis(50));
        session.stop();
        let written = std::fs::read(store.path()).unwrap();
        assert_eq!((written[0], written[1]), (0, 9));
        let previous = std::fs::read(root.0.join("Battery Saves/game.sav.bak")).unwrap();
        assert_eq!(previous[1], 8);
    }
    #[test]
    fn unreadable_game_save_stops_the_game_instead_of_starting_blank() {
        let root = crate::TestDirectory::new();
        let path = root.0.join("Battery Saves/game.sav");
        std::fs::create_dir_all(&path).unwrap(); // a directory where the save belongs
        let store = HardwareSave::new(path, &root.0.join("game.bin"));
        let session = Session::spawn_with_save(
            Source::Diagnostic,
            None,
            Some(store),
            || Ok(Box::new(Counter(Arc::new(AtomicUsize::new(0))))),
            || {},
        )
        .unwrap();
        wait_for(|| matches!(session.control.status().phase, Phase::Failed(_)));
        session.stop();
    }
    #[test]
    fn initialization_failure_is_reported_and_shutdown_does_not_wait_for_frames() {
        let session = Session::spawn(
            Source::Diagnostic,
            None,
            || Err(invalid("output unavailable")),
            || {},
        )
        .unwrap();
        wait_for(|| matches!(session.control.status().phase, Phase::Failed(_)));
        assert!(session.control.reset().is_err());
        session.stop();
    }
    #[test]
    fn pending_inputs_are_coalesced_and_releases_bypass_full_commands() {
        let shared = Arc::new(Shared {
            inbox: Mutex::new(Inbox {
                commands: VecDeque::new(),
                inputs: BTreeMap::new(),
                taps: BTreeMap::new(),
                since: None,
                stop: false,
            }),
            ready: Condvar::new(),
            state_busy: Arc::new(AtomicBool::new(false)),
            status: Mutex::new(Status {
                phase: Phase::Starting,
                identifier: None,
                name: None,
                version: None,
            }),
            wake: Box::new(|| {}),
        });
        let control = Control { shared };
        for _ in 0..COMMAND_LIMIT {
            control.reset().unwrap();
        }
        assert!(control.pause(true).is_err());
        control.input(0, "A", 1.0).unwrap();
        control.input(0, "A", 0.0).unwrap();
        let inbox = control.shared.inbox.lock().unwrap();
        assert_eq!(inbox.inputs.len(), 1);
        assert_eq!(inbox.inputs[&(0, "A".into())], 0.0);
        // The overwritten press is kept: the core still sees the tap.
        assert_eq!(inbox.taps[&(0, "A".into())], 1.0);
    }
}

#[cfg(test)]
mod battery_tests {
    use super::*;
    use std::time::Duration;

    /// Until the writer is idle the file may lag.
    fn arrives(path: &std::path::Path, bytes: &[u8]) -> bool {
        (0..200).any(|_| {
            thread::sleep(Duration::from_millis(10));
            std::fs::read(path).is_ok_and(|there| there == bytes)
        })
    }

    #[test]
    fn a_failed_write_is_tried_again_at_the_next_flush_and_at_the_end() {
        let folder = std::env::temp_dir().join(format!("openemu-battery-{}", crate::new_id()));
        std::fs::create_dir_all(&folder).unwrap();
        for at_the_end in [false, true] {
            let blocked = folder.join(format!("saves-{at_the_end}"));
            let slot = blocked.join("a.sav");
            // A file in the place of the folder: no write can work.
            std::fs::write(&blocked, b"").unwrap();
            let store = HardwareSave::new(slot.clone(), &folder.join("a.rom"));
            let writer = BatteryWriter::start(store).unwrap();
            writer.write(b"progress".to_vec());
            writer.again();
            thread::sleep(Duration::from_millis(100));
            std::fs::remove_file(&blocked).unwrap();
            std::fs::create_dir(&blocked).unwrap();
            if at_the_end {
                drop(writer);
                assert_eq!(std::fs::read(&slot).unwrap(), b"progress");
            } else {
                writer.again();
                assert!(arrives(&slot, b"progress"));
            }
        }
        std::fs::remove_dir_all(&folder).unwrap();
    }
}
