// SPDX-License-Identifier: BSD-3-Clause
//! Preserve recovered controls and persistent SDL identities across migration.
use crate::{
    domain::SystemDefinition,
    input::{Binding, Direction, PhysicalInput},
};
use std::collections::BTreeMap;
pub const DIAGNOSTIC_SYSTEM: &str = "openemu.system.test-pattern";
pub const KEYBOARD: &str = "keyboard";
#[derive(Default)]
pub struct Controls(BTreeMap<&'static str, String>);
impl Controls {
    pub fn diagnostic() -> Self {
        Self(BTreeMap::from([
            ("up", "TestUp".into()),
            ("down", "TestDown".into()),
            ("a", "TestButtonA".into()),
            ("b", "TestButtonB".into()),
        ]))
    }
    pub fn system(system: &SystemDefinition) -> Self {
        let mut values = BTreeMap::new();
        for (role, labels, suffixes) in [
            ("up", vec!["up"], vec!["buttonup", "joystickup"]),
            ("down", vec!["down"], vec!["buttondown", "joystickdown"]),
            ("left", vec!["left"], vec!["buttonleft", "joystickleft"]),
            ("right", vec!["right"], vec!["buttonright", "joystickright"]),
            ("a", vec!["a"], vec!["buttona"]),
            ("b", vec!["b"], vec!["buttonb"]),
            ("x", vec!["x"], vec!["buttonx"]),
            ("y", vec!["y"], vec!["buttony"]),
            (
                "l",
                vec!["l", "left shoulder"],
                vec!["buttonl", "triggerleft"],
            ),
            (
                "r",
                vec!["r", "right shoulder"],
                vec!["buttonr", "triggerright"],
            ),
            ("start", vec!["start"], vec!["buttonstart"]),
            ("select", vec!["select"], vec!["buttonselect"]),
        ] {
            if let Some(control) = system.controls.iter().find(|c| {
                labels.contains(&c.label.to_lowercase().as_str())
                    || suffixes
                        .iter()
                        .any(|suffix| c.name.to_lowercase().ends_with(suffix))
            }) {
                values.insert(role, control.name.clone());
            }
        }
        Self(values)
    }
    pub fn keyboard(&self, system: &str) -> Vec<Binding> {
        [
            (0xff52, "up"),
            (0xff54, "down"),
            (0xff51, "left"),
            (0xff53, "right"),
            (u32::from(b'd'), "a"),
            (u32::from(b's'), "b"),
            (u32::from(b'w'), "x"),
            (u32::from(b'a'), "y"),
            (u32::from(b'e'), "l"),
            (u32::from(b'q'), "r"),
            (0xff0d, "start"),
            (0xff8d, "start"),
            (0xffe1, "select"),
            (0xffe2, "select"),
        ]
        .into_iter()
        .filter_map(|(key, role)| {
            self.0.get(role).map(|control| {
                Binding::new(
                    system,
                    0,
                    KEYBOARD,
                    control,
                    PhysicalInput::Keyboard { key_code: key },
                )
            })
        })
        .collect()
    }
    pub fn gamepad(&self, system: &str, device: &str, player: u32) -> Vec<Binding> {
        let mut buttons = vec![
            ("dpad_up", "up"),
            ("dpad_down", "down"),
            ("dpad_left", "left"),
            ("dpad_right", "right"),
            ("left_shoulder", "l"),
            ("right_shoulder", "r"),
            ("start", "start"),
            ("back", "select"),
        ];
        if system == "openemu.system.snes" {
            buttons.extend([("south", "b"), ("east", "a"), ("west", "y"), ("north", "x")]);
        } else {
            buttons.extend([("south", "a"), ("east", "b"), ("west", "x"), ("north", "y")]);
        }
        let mut result: Vec<Binding> = buttons
            .into_iter()
            .filter_map(|(name, role)| {
                self.0.get(role).map(|control| {
                    Binding::new(
                        system,
                        player,
                        device,
                        control,
                        PhysicalInput::GamepadButton { name: name.into() },
                    )
                })
            })
            .collect();
        for (name, direction, role) in [
            ("left_x", Direction::Negative, "left"),
            ("left_x", Direction::Positive, "right"),
            ("left_y", Direction::Negative, "up"),
            ("left_y", Direction::Positive, "down"),
        ] {
            if let Some(control) = self.0.get(role) {
                let mut binding = Binding::new(
                    system,
                    player,
                    device,
                    control,
                    PhysicalInput::GamepadAxis {
                        name: name.into(),
                        direction,
                    },
                );
                binding.dead_zone = 0.24;
                result.push(binding);
            }
        }
        result
    }
}
pub fn resolve(defaults: Vec<Binding>, persisted: &[Binding]) -> Vec<Binding> {
    let mut result = defaults.clone();
    for binding in persisted {
        if !defaults
            .iter()
            .any(|b| b.system_id == binding.system_id && b.device_id == binding.device_id)
        {
            continue;
        }
        result.retain(|b| {
            b.system_id != binding.system_id
                || b.device_id != binding.device_id
                || b.player != binding.player
                || b.logical_control != binding.logical_control
        });
        result.push(binding.clone());
    }
    result
}
pub fn persistent_device_id(
    vendor: u16,
    product: u16,
    version: u16,
    name: &str,
    player: i32,
) -> String {
    let name = name.to_lowercase();
    let mut normalized = String::new();
    for segment in name
        .split(|c: char| !c.is_alphanumeric())
        .filter(|s| !s.is_empty())
    {
        if !normalized.is_empty() {
            normalized.push('-');
        }
        normalized.push_str(segment);
    }
    if normalized.is_empty() {
        normalized = "unknown-gamepad".into();
    }
    format!("sdl:{vendor:x}:{product:x}:{version:x}:{normalized}:player-{player}")
}
pub fn normalize_key(key: u32) -> u32 {
    if (65..=90).contains(&key) {
        key + 32
    } else {
        key
    }
}
pub fn key_label(key: u32) -> String {
    match key {
        0 => "Not Assigned".into(),
        0xff52 => "Up".into(),
        0xff54 => "Down".into(),
        0xff51 => "Left".into(),
        0xff53 => "Right".into(),
        0xff0d | 0xff8d => "Return".into(),
        0xffe1 | 0xffe2 => "Shift".into(),
        32 => "Space".into(),
        97..=122 => char::from_u32(key).unwrap().to_uppercase().to_string(),
        _ => format!("Key {key}"),
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn recovered_keyboard_and_snes_face_positions_remain_stable() {
        let systems = SystemDefinition::bundled().unwrap();
        let system = systems
            .iter()
            .find(|s| s.id == "openemu.system.snes")
            .unwrap();
        let controls = Controls::system(system);
        let keyboard = controls.keyboard(&system.id);
        let pad = controls.gamepad(&system.id, "pad", 1);
        let d = keyboard
            .iter()
            .find(|b| {
                b.physical_input
                    == PhysicalInput::Keyboard {
                        key_code: u32::from(b'd'),
                    }
            })
            .unwrap();
        let east = pad
            .iter()
            .find(|b| {
                b.physical_input
                    == PhysicalInput::GamepadButton {
                        name: "east".into(),
                    }
            })
            .unwrap();
        assert_eq!(d.logical_control, east.logical_control);
        assert_eq!(east.player, 1);
        assert_eq!(normalize_key(u32::from(b'D')), u32::from(b'd'));
        assert_eq!(
            persistent_device_id(0x45e, 0x28e, 0x114, "Xbox  360 Controller!", 0),
            "sdl:45e:28e:114:xbox-360-controller:player-0"
        );
    }
    #[test]
    fn persisted_slot_override_replaces_all_default_inputs_only_for_its_slot() {
        let defaults = Controls::diagnostic().keyboard(DIAGNOSTIC_SYSTEM);
        let control = defaults
            .iter()
            .find(|b| {
                b.physical_input
                    == PhysicalInput::Keyboard {
                        key_code: u32::from(b'd'),
                    }
            })
            .unwrap()
            .logical_control
            .clone();
        let custom = Binding::new(
            DIAGNOSTIC_SYSTEM,
            0,
            KEYBOARD,
            &control,
            PhysicalInput::Keyboard {
                key_code: u32::from(b'j'),
            },
        );
        let resolved = resolve(defaults, &[custom]);
        assert_eq!(
            resolved
                .iter()
                .filter(|b| b.logical_control == control)
                .count(),
            1
        );
        assert_eq!(
            resolved
                .iter()
                .find(|b| b.logical_control == control)
                .unwrap()
                .physical_input,
            PhysicalInput::Keyboard {
                key_code: u32::from(b'j')
            }
        );
    }
}
