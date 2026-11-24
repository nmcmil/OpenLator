// SPDX-License-Identifier: BSD-3-Clause
//! Which pad is which player, and what plugging one in or out does to a game.
//!
//! Pure state: the application feeds it SDL connect/disconnect events and
//! applies the answers (player assignment, pause, resume). The first pad is
//! Player 1 and later pads fill the lowest free slot. A pad that drops out of
//! a running game keeps its slot and pauses the game; the game resumes when
//! every held slot is filled again (by that pad, or by any pad if it is gone).
use std::collections::BTreeMap;

/// Slots handed out; the libretro bridge has eight ports.
pub const SLOTS: u32 = 8;

#[derive(Clone, Debug, PartialEq, Eq)]
enum Occupant {
    Connected {
        instance: u32,
        identity: String,
    },
    /// Dropped out of a running game; the slot waits for it.
    Waiting {
        identity: String,
    },
}

#[derive(Clone, Debug, Default)]
pub struct Slots {
    slots: BTreeMap<u32, Occupant>,
    /// The game was paused because a pad dropped out (not by the player).
    paused_for_pad: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Connected {
    /// None when all slots are taken.
    pub slot: Option<u32>,
    /// It took a slot held for a pad that dropped out of the game.
    pub returned: bool,
    /// Every held slot is filled again and the pause was ours: resume.
    pub resume: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Disconnected {
    pub slot: u32,
    /// The slot is held for the game: pause it.
    pub pause: bool,
}

/// What the game is doing when a pad drops out.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Game {
    None,
    Paused,
    /// Running, with this many player ports.
    Running(u32),
}

impl Slots {
    pub fn slot_of(&self, instance: u32) -> Option<u32> {
        self.slots.iter().find_map(|(slot, occupant)| {
            matches!(occupant, Occupant::Connected { instance: held, .. } if *held == instance)
                .then_some(*slot)
        })
    }
    pub fn instance_in(&self, slot: u32) -> Option<u32> {
        match self.slots.get(&slot) {
            Some(Occupant::Connected { instance, .. }) => Some(*instance),
            _ => None,
        }
    }
    pub fn waiting(&self) -> bool {
        self.slots
            .values()
            .any(|occupant| matches!(occupant, Occupant::Waiting { .. }))
    }
    pub fn paused_for_pad(&self) -> bool {
        self.paused_for_pad
    }
    pub fn connect(&mut self, instance: u32, identity: &str) -> Connected {
        if let Some(slot) = self.slot_of(instance) {
            return Connected {
                slot: Some(slot),
                returned: false,
                resume: false,
            };
        }
        let waiting = |want: Option<&str>| {
            self.slots
                .iter()
                .find_map(|(slot, occupant)| match occupant {
                    Occupant::Waiting { identity } if want.is_none_or(|want| want == identity) => {
                        Some(*slot)
                    }
                    _ => None,
                })
        };
        // The same pad first; then any pad fills a held slot (a swapped or
        // recharged controller); otherwise the lowest free slot.
        let held = waiting(Some(identity)).or_else(|| waiting(None));
        let slot = held.or_else(|| (0..SLOTS).find(|slot| !self.slots.contains_key(slot)));
        if let Some(slot) = slot {
            self.slots.insert(
                slot,
                Occupant::Connected {
                    instance,
                    identity: identity.into(),
                },
            );
        }
        let resume = held.is_some() && !self.waiting() && self.paused_for_pad;
        if resume {
            self.paused_for_pad = false;
        }
        Connected {
            slot,
            returned: held.is_some(),
            resume,
        }
    }
    pub fn disconnect(&mut self, instance: u32, game: Game) -> Option<Disconnected> {
        let slot = self.slot_of(instance)?;
        let Some(Occupant::Connected { identity, .. }) = self.slots.remove(&slot) else {
            return None;
        };
        let hold = match game {
            Game::Running(ports) => slot < ports,
            // Already waiting for another pad: hold this one's slot too.
            Game::Paused => self.paused_for_pad,
            Game::None => false,
        };
        if hold {
            self.slots.insert(slot, Occupant::Waiting { identity });
            self.paused_for_pad = true;
        }
        Some(Disconnected { slot, pause: hold })
    }
    /// The game closed or the player resumed it: held slots are released.
    pub fn release_waiting(&mut self) {
        self.slots
            .retain(|_, occupant| matches!(occupant, Occupant::Connected { .. }));
        self.paused_for_pad = false;
    }
    /// Moves a connected pad to a slot, swapping with the pad there. Returns
    /// every (instance, slot) that changed, in an order that never puts two
    /// pads in one slot when applied one by one (a pad leaves first).
    pub fn assign(&mut self, instance: u32, slot: u32) -> Vec<(u32, Option<u32>)> {
        let Some(from) = self.slot_of(instance) else {
            return Vec::new();
        };
        if from == slot || slot >= SLOTS {
            return Vec::new();
        }
        let moving = self.slots.remove(&from).unwrap();
        let mut changes = Vec::new();
        match self.slots.remove(&slot) {
            Some(Occupant::Connected {
                instance: other,
                identity,
            }) => {
                changes.push((other, None));
                changes.push((instance, Some(slot)));
                changes.push((other, Some(from)));
                self.slots.insert(
                    from,
                    Occupant::Connected {
                        instance: other,
                        identity,
                    },
                );
            }
            Some(waiting @ Occupant::Waiting { .. }) => {
                // The held slot moves to where this pad was.
                self.slots.insert(from, waiting);
                changes.push((instance, Some(slot)));
            }
            None => changes.push((instance, Some(slot))),
        }
        self.slots.insert(slot, moving);
        changes
    }
}

/// Select+Start held together opens the menu on pads without a Guide button;
/// Start alone stays a game button.
#[derive(Clone, Debug, Default)]
pub struct Chord {
    held: BTreeMap<u32, (bool, bool)>,
}
impl Chord {
    /// Returns true the moment both are down.
    pub fn press(&mut self, instance: u32, button: &str, pressed: bool) -> bool {
        let entry = self.held.entry(instance).or_default();
        let before = entry.0 && entry.1;
        match button {
            "back" => entry.0 = pressed,
            "start" => entry.1 = pressed,
            _ => return false,
        }
        !before && entry.0 && entry.1
    }
    pub fn forget(&mut self, instance: u32) {
        self.held.remove(&instance);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn first_pad_is_player_one_and_later_pads_fill_the_lowest_free_slot() {
        let mut slots = Slots::default();
        assert_eq!(slots.connect(10, "xbox").slot, Some(0));
        assert_eq!(slots.connect(11, "dualsense").slot, Some(1));
        assert_eq!(slots.connect(12, "pro").slot, Some(2));
        // Unplugged in the library: the slot is simply free again.
        assert_eq!(
            slots.disconnect(11, Game::None),
            Some(Disconnected {
                slot: 1,
                pause: false
            })
        );
        assert_eq!(slots.connect(13, "8bitdo").slot, Some(1));
        // Reconnecting an already connected instance changes nothing.
        assert_eq!(slots.connect(13, "8bitdo").slot, Some(1));
        for instance in 20..25 {
            assert!(slots.connect(instance, "generic").slot.is_some());
        }
        assert_eq!(slots.connect(30, "ninth").slot, None);
        assert_eq!(slots.slot_of(30), None);
    }

    #[test]
    fn unplugging_mid_game_pauses_and_the_same_pad_resumes_into_its_slot() {
        let mut slots = Slots::default();
        slots.connect(1, "xbox");
        slots.connect(2, "dualsense");
        let dropped = slots.disconnect(1, Game::Running(2)).unwrap();
        assert_eq!(
            dropped,
            Disconnected {
                slot: 0,
                pause: true
            }
        );
        assert!(slots.waiting() && slots.paused_for_pad());
        // A new SDL instance for the same pad takes back Player 1 and resumes.
        let back = slots.connect(7, "xbox");
        assert_eq!(
            back,
            Connected {
                slot: Some(0),
                returned: true,
                resume: true
            }
        );
        assert!(!slots.waiting() && !slots.paused_for_pad());
        assert_eq!(slots.slot_of(2), Some(1));
    }

    #[test]
    fn a_pad_outside_the_game_ports_never_pauses_it() {
        let mut slots = Slots::default();
        slots.connect(1, "a");
        slots.connect(2, "b");
        slots.connect(3, "c");
        // A two-player game: Player 3 leaving does not matter.
        assert_eq!(
            slots.disconnect(3, Game::Running(2)),
            Some(Disconnected {
                slot: 2,
                pause: false
            })
        );
        assert!(!slots.waiting());
    }

    #[test]
    fn two_pads_dropping_out_resume_only_when_both_slots_are_filled() {
        let mut slots = Slots::default();
        slots.connect(1, "a");
        slots.connect(2, "b");
        assert!(slots.disconnect(1, Game::Running(4)).unwrap().pause);
        // The game is now paused by us; the second drop is held as well.
        assert!(slots.disconnect(2, Game::Paused).unwrap().pause);
        let b = slots.connect(5, "b");
        assert_eq!((b.slot, b.returned, b.resume), (Some(1), true, false));
        // A different pad stands in for the missing one and play resumes.
        let c = slots.connect(6, "c");
        assert_eq!((c.slot, c.returned, c.resume), (Some(0), true, true));
    }

    #[test]
    fn a_pad_leaving_a_game_the_player_paused_is_not_held() {
        let mut slots = Slots::default();
        slots.connect(1, "a");
        assert_eq!(
            slots.disconnect(1, Game::Paused),
            Some(Disconnected {
                slot: 0,
                pause: false
            })
        );
        assert!(!slots.waiting());
    }

    #[test]
    fn resuming_or_closing_the_game_releases_held_slots() {
        let mut slots = Slots::default();
        slots.connect(1, "a");
        slots.connect(2, "b");
        slots.disconnect(1, Game::Running(2));
        slots.release_waiting();
        assert!(!slots.waiting() && !slots.paused_for_pad());
        let next = slots.connect(3, "c");
        assert_eq!(
            (next.slot, next.returned, next.resume),
            (Some(0), false, false)
        );
    }

    #[test]
    fn reassigning_swaps_two_pads_without_sharing_a_slot() {
        let mut slots = Slots::default();
        slots.connect(1, "a");
        slots.connect(2, "b");
        let changes = slots.assign(2, 0);
        assert_eq!(changes, vec![(1, None), (2, Some(0)), (1, Some(1))]);
        assert_eq!((slots.slot_of(1), slots.slot_of(2)), (Some(1), Some(0)));
        assert_eq!(slots.instance_in(0), Some(2));
        // Moving to an empty slot is a single change; out of range is none.
        assert_eq!(slots.assign(1, 5), vec![(1, Some(5))]);
        assert!(slots.assign(1, SLOTS).is_empty());
        assert!(slots.assign(99, 0).is_empty());
    }

    #[test]
    fn select_and_start_together_open_the_menu_once() {
        let mut chord = Chord::default();
        assert!(!chord.press(1, "start", true));
        assert!(chord.press(1, "back", true));
        // Holding both does not repeat; another pad has its own buttons.
        assert!(!chord.press(1, "south", true));
        assert!(!chord.press(2, "back", true));
        assert!(!chord.press(1, "back", false));
        assert!(chord.press(1, "back", true));
        chord.forget(1);
        assert!(!chord.press(1, "back", true));
    }
}
