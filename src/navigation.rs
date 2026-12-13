// SPDX-License-Identifier: BSD-3-Clause
//! One held navigation intent, with hysteresis at the device boundary and no
//! catch-up burst after suspension. Gameplay mapping remains independent.
use std::time::{Duration, Instant};
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum Command {
    Up = 0,
    Down = 1,
    Left = 2,
    Right = 3,
    Activate = 4,
    Back = 5,
    Menu = 6,
    /// A shoulder: the previous or next console in a TV library.
    Previous = 7,
    Next = 8,
}
struct Held {
    device: String,
    source: u8,
    command: Command,
    next: Instant,
}
#[derive(Default)]
pub(crate) struct Navigation {
    held: Option<Held>,
}
impl Navigation {
    pub fn press(
        &mut self,
        device: &str,
        source: u8,
        command: Command,
        now: Instant,
    ) -> Option<Command> {
        if self.held.as_ref().is_some_and(|held| {
            held.device == device && held.source == source && held.command == command
        }) {
            return None;
        }
        self.held = Some(Held {
            device: device.into(),
            source,
            command,
            next: now + Duration::from_millis(350),
        });
        Some(command)
    }
    pub fn release(&mut self, device: &str, source: u8) {
        if self
            .held
            .as_ref()
            .is_some_and(|held| held.device == device && held.source == source)
        {
            self.held = None;
        }
    }
    pub fn clear(&mut self) {
        self.held = None;
    }
    pub fn repeat(&mut self, now: Instant) -> Option<Command> {
        let held = self.held.as_mut()?;
        if now < held.next {
            return None;
        }
        held.next = now + Duration::from_millis(90);
        Some(held.command)
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn held_navigation_has_initial_delay_and_never_catches_up_after_suspend() {
        let start = Instant::now();
        let mut navigation = Navigation::default();
        assert_eq!(
            navigation.press("pad", 4, Command::Right, start),
            Some(Command::Right)
        );
        assert_eq!(navigation.press("pad", 4, Command::Right, start), None);
        assert_eq!(navigation.repeat(start + Duration::from_millis(349)), None);
        assert_eq!(
            navigation.repeat(start + Duration::from_millis(350)),
            Some(Command::Right)
        );
        let later = start + Duration::from_secs(60);
        assert_eq!(navigation.repeat(later), Some(Command::Right));
        assert_eq!(navigation.repeat(later), None);
        navigation.release("other", 4);
        assert_eq!(
            navigation.repeat(later + Duration::from_millis(90)),
            Some(Command::Right)
        );
        navigation.release("pad", 4);
        assert_eq!(navigation.repeat(later + Duration::from_secs(1)), None);
    }
    #[test]
    fn replacing_direction_and_focus_release_cannot_leave_repeat_armed() {
        let start = Instant::now();
        let mut navigation = Navigation::default();
        navigation.press("pad", 4, Command::Right, start);
        assert_eq!(
            navigation.press("pad", 5, Command::Up, start),
            Some(Command::Up)
        );
        navigation.release("pad", 4);
        assert_eq!(
            navigation.repeat(start + Duration::from_secs(1)),
            Some(Command::Up)
        );
        navigation.clear();
        assert_eq!(navigation.repeat(start + Duration::from_secs(2)), None);
    }
}
