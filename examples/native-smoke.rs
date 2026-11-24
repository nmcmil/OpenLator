// SPDX-License-Identifier: BSD-3-Clause
// Server-only integration diagnostic, not the replacement application entrypoint.
use openlator::{
    Result,
    core::{AudioFrame, Output, VideoFrame},
    media::{NativeOutput, Playback},
    native::{Delegate, Event, GameRow, SidebarRow, Sink, Ui},
    session::{Session, Source},
};
use std::{
    cell::{Cell, RefCell},
    rc::{Rc, Weak},
    sync::{
        Arc,
        atomic::{AtomicUsize, Ordering},
    },
    time::Duration,
};
struct CountOutput {
    native: NativeOutput,
    frames: Arc<AtomicUsize>,
    sink: Sink,
}
impl Output for CountOutput {
    fn video(&mut self, frame: VideoFrame<'_>) -> Result<()> {
        self.native.video(frame)?;
        if self.frames.fetch_add(1, Ordering::Relaxed) == 7 {
            self.sink.wake();
        }
        Ok(())
    }
    fn audio(&mut self, frame: AudioFrame<'_>) -> Result<()> {
        self.native.audio(frame)
    }
}
struct App {
    ui: RefCell<Weak<Ui>>,
    session: RefCell<Option<Session>>,
    frames: Arc<AtomicUsize>,
    ready: Cell<bool>,
    started: Cell<bool>,
    dispatches: Cell<usize>,
}
impl Delegate for App {
    fn event(&self, _: Event) {}
    fn dispatch(&self) {
        assert!(self.ready.get(), "wake called its delegate inline");
        self.dispatches.set(self.dispatches.get() + 1);
        let ui = self.ui.borrow().upgrade().unwrap();
        if !self.started.replace(true) {
            // A recursive wake must defer too; no lifetime-gate deadlock.
            for _ in 0..1000 {
                ui.sink().wake();
            }
            ui.show_game("Rust native integration diagnostic", false)
                .unwrap();
            let sink = ui.sink();
            let wake = sink.clone();
            let count = self.frames.clone();
            let session = Session::spawn(
                Source::Diagnostic,
                None,
                move || {
                    let native =
                        NativeOutput::new(sink.clone(), Arc::new(Playback::default()), false);
                    Ok(Box::new(CountOutput {
                        native,
                        frames: count,
                        sink,
                    }))
                },
                move || wake.wake(),
            )
            .unwrap();
            self.session.replace(Some(session));
        }
        if self.frames.load(Ordering::Relaxed) >= 8 {
            let capture = ui.capture().unwrap();
            assert!(capture.width > 0 && capture.height > 0);
            assert_eq!(
                capture.pixels.len(),
                capture.width as usize * capture.height as usize * 4
            );
            ui.quit();
        }
    }
}
fn main() -> Result<()> {
    let app = Rc::new(App {
        ui: RefCell::new(Weak::new()),
        session: RefCell::new(None),
        frames: Arc::new(AtomicUsize::new(0)),
        ready: Cell::new(false),
        started: Cell::new(false),
        dispatches: Cell::new(0),
    });
    let ui = Rc::new(Ui::new(
        "io.github.nmcmil.OpenLator.RustNativeDiagnostic",
        app.clone(),
    )?);
    let mut gamepads = openlator::gamepads::Gamepads::new(None)?;
    let mut events = Vec::new();
    gamepads.poll(&mut events)?;
    let _connected = gamepads.devices()?;
    app.ui.replace(Rc::downgrade(&ui));
    ui.set_systems(&[SidebarRow {
        id: "diagnostic".into(),
        title: "Diagnostic console".into(),
        count: 1,
        ..Default::default()
    }])?;
    ui.set_games(&[GameRow {
        id: "diagnostic".into(),
        title: "Synthetic integration fixture".into(),
        system: "Diagnostic console".into(),
        ..Default::default()
    }])?;
    ui.set_counts(1, 0, 0);
    let sink = ui.sink();
    for _ in 0..1000 {
        sink.wake();
    }
    app.ready.set(true);
    assert_eq!(ui.run(&[])?, 0);
    assert!(app.frames.load(Ordering::Relaxed) >= 8);
    assert!(app.dispatches.get() < 20, "wake calls did not coalesce");
    // The loop has released its context. A producer must still enqueue GTK work,
    // never acquire that context and run widget code inline on its own thread.
    let late_sink = sink.clone();
    std::thread::spawn(move || late_sink.status("loop stopped", false).unwrap())
        .join()
        .unwrap();
    std::thread::sleep(Duration::from_millis(50));
    drop(gamepads);
    drop(ui);
    // An in-flight worker continues publishing briefly after the owner closes.
    // Its Sink must become inert, with no dangling native pointer or callback.
    std::thread::sleep(Duration::from_millis(50));
    sink.wake();
    sink.status("closed diagnostic", false)?;
    if let Some(session) = app.session.borrow_mut().take() {
        session.stop();
    }
    println!(
        "Rust/native integration: deferred/coalesced wake, real core frames and teardown passed"
    );
    Ok(())
}
