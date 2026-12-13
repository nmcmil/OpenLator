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
        for &(role, labels, suffixes, excluded) in ROLES {
            if let Some(control) = system.controls.iter().find(|c| {
                let name = c.name.to_lowercase();
                labels.contains(&c.label.to_lowercase().as_str())
                    || (suffixes.iter().any(|suffix| name.ends_with(suffix))
                        && !excluded.iter().any(|part| name.contains(part)))
            }) {
                values.insert(role, control.name.clone());
            }
        }
        Self(values)
    }
    /// The control for the first of `roles` this system has.
    fn first(&self, roles: &[&str]) -> Option<&String> {
        roles.iter().find_map(|role| self.0.get(*role))
    }
    pub fn keyboard(&self, system: &str) -> Vec<Binding> {
        let key = |c: u8| u32::from(c);
        [
            (0xff52, &["up", "stick_up"][..]),
            (0xff54, &["down", "stick_down"]),
            (0xff51, &["left", "stick_left"]),
            (0xff53, &["right", "stick_right"]),
            (key(b'd'), &["a"]),
            (key(b's'), &["b"]),
            (key(b'w'), &["x"]),
            (key(b'a'), &["y"]),
            (key(b'e'), &["l"]),
            (key(b'q'), &["r"]),
            (key(b'z'), &["z"]),
            (0xff0d, &["start"]),
            (0xff8d, &["start"]),
            (0xffe1, &["select"]),
            (0xffe2, &["select"]),
            (key(b't'), &["dpad_up"]),
            (key(b'g'), &["dpad_down"]),
            (key(b'f'), &["dpad_left"]),
            (key(b'h'), &["dpad_right"]),
            (key(b'i'), &["c_up"]),
            (key(b'k'), &["c_down"]),
            (key(b'j'), &["c_left"]),
            (key(b'l'), &["c_right"]),
        ]
        .into_iter()
        .filter_map(|(key, roles)| {
            self.first(roles).map(|control| {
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
            ("dpad_up", &["up", "dpad_up"][..]),
            ("dpad_down", &["down", "dpad_down"]),
            ("dpad_left", &["left", "dpad_left"]),
            ("dpad_right", &["right", "dpad_right"]),
            ("left_shoulder", &["l"]),
            ("right_shoulder", &["r"]),
            ("start", &["start"]),
            ("back", &["select"]),
        ];
        match system {
            "openemu.system.snes" => buttons.extend([
                ("south", &["b"][..]),
                ("east", &["a"]),
                ("west", &["y"]),
                ("north", &["x"]),
            ]),
            // The N64 pad's A and B sit where south and west do.
            "openemu.system.n64" => buttons.extend([("south", &["a"][..]), ("west", &["b"])]),
            _ => buttons.extend([
                ("south", &["a"][..]),
                ("east", &["b"]),
                ("west", &["x"]),
                ("north", &["y"]),
            ]),
        }
        let mut result: Vec<Binding> = buttons
            .into_iter()
            .filter_map(|(name, roles)| {
                self.first(roles).map(|control| {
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
        // The left stick drives the analog stick on systems whose games expect one,
        // else the d-pad; the right stick drives C buttons or the right stick.
        let left = |pad: &'static str, stick: &'static str| {
            if ANALOG_FIRST.contains(&system) {
                [stick, pad]
            } else {
                [pad, stick]
            }
        };
        for (name, direction, roles) in [
            ("left_x", Direction::Negative, left("left", "stick_left")),
            ("left_x", Direction::Positive, left("right", "stick_right")),
            ("left_y", Direction::Negative, left("up", "stick_up")),
            ("left_y", Direction::Positive, left("down", "stick_down")),
            ("right_x", Direction::Negative, ["c_left", "c_left"]),
            ("right_x", Direction::Positive, ["c_right", "c_right"]),
            ("right_y", Direction::Negative, ["c_up", "c_up"]),
            ("right_y", Direction::Positive, ["c_down", "c_down"]),
            ("left_trigger", Direction::Positive, ["z", "z"]),
        ] {
            if let Some(control) = self.first(&roles) {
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
/// Systems whose games are played on the analog stick rather than the d-pad.
const ANALOG_FIRST: [&str; 3] = [
    "openemu.system.n64",
    "openemu.system.psp",
    "openemu.system.dc",
];
type Role = (
    &'static str,
    &'static [&'static str],
    &'static [&'static str],
    &'static [&'static str],
);
/// Default-binding roles: (role, control labels, control-name suffixes, name parts that exclude).
const ROLES: &[Role] = &[
    ("up", &["up"], &["buttonup", "joystickup"], &[]),
    ("down", &["down"], &["buttondown", "joystickdown"], &[]),
    ("left", &["left"], &["buttonleft", "joystickleft"], &[]),
    ("right", &["right"], &["buttonright", "joystickright"], &[]),
    (
        "a",
        &[
            "a",
            "fire",
            "fire 1",
            "button 1",
            "cross",
            "top action",
            "left action",
        ],
        &["buttona"],
        &[],
    ),
    (
        "b",
        &[
            "b",
            "fire 2",
            "button 2",
            "circle",
            "bottom left action",
            "right action",
        ],
        &["buttonb"],
        &[],
    ),
    (
        "x",
        &["x", "square", "button 3", "bottom right action"],
        &["buttonx"],
        &[],
    ),
    ("y", &["y", "triangle", "button 4"], &["buttony"], &[]),
    (
        "l",
        &["l", "l1", "left shoulder"],
        &["buttonl", "triggerleft"],
        &[],
    ),
    (
        "r",
        &["r", "r1", "right shoulder"],
        &["buttonr", "triggerright"],
        &[],
    ),
    (
        "start",
        &["start", "pause", "reset", "enter", "option"],
        &["buttonstart"],
        &[],
    ),
    ("select", &["select"], &["buttonselect"], &[]),
    ("z", &["z"], &["buttonz"], &[]),
    ("stick_up", &[], &["analogup"], &["rightanalog"]),
    ("stick_down", &[], &["analogdown"], &["rightanalog"]),
    ("stick_left", &[], &["analogleft"], &["rightanalog"]),
    ("stick_right", &[], &["analogright"], &["rightanalog"]),
    ("dpad_up", &[], &["dpadup"], &[]),
    ("dpad_down", &[], &["dpaddown"], &[]),
    ("dpad_left", &[], &["dpadleft"], &[]),
    ("dpad_right", &[], &["dpadright"], &[]),
    (
        "c_up",
        &[],
        &["buttoncup", "analogcup", "rightanalogup", "buttonrightup"],
        &[],
    ),
    (
        "c_down",
        &[],
        &[
            "buttoncdown",
            "analogcdown",
            "rightanalogdown",
            "buttonrightdown",
        ],
        &[],
    ),
    (
        "c_left",
        &[],
        &[
            "buttoncleft",
            "analogcleft",
            "rightanalogleft",
            "buttonrightleft",
        ],
        &[],
    ),
    (
        "c_right",
        &[],
        &[
            "buttoncright",
            "analogcright",
            "rightanalogright",
            "buttonrightright",
        ],
        &[],
    ),
];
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
    fn every_bundled_system_has_controls_and_default_keys() {
        let systems = SystemDefinition::bundled().unwrap();
        let catalog: serde_json::Value =
            serde_json::from_str(include_str!("../Packaging/libretro-cores.json")).unwrap();
        let mut bundled: Vec<&str> = vec!["openemu.system.gba"];
        for core in catalog["cores"].as_array().unwrap() {
            if core["bundle"].as_bool().unwrap_or(true) {
                bundled.extend(
                    core["systems"]
                        .as_array()
                        .unwrap()
                        .iter()
                        .filter_map(|s| s.as_str()),
                );
            }
        }
        for id in bundled {
            let system = systems.iter().find(|s| s.id == id).unwrap();
            assert!(!system.controls.is_empty(), "{id} has no controls");
            let positions = &system.controller.as_ref().unwrap().control_positions;
            for control in &system.controls {
                assert!(
                    positions.contains_key(&control.name),
                    "{id}: {}",
                    control.name
                );
            }
            assert!(
                !Controls::system(system).keyboard(id).is_empty(),
                "{id} has no keys"
            );
        }
    }
    #[test]
    fn n64_defaults_reach_every_part_of_the_pad() {
        let systems = SystemDefinition::bundled().unwrap();
        let n64 = systems
            .iter()
            .find(|s| s.id == "openemu.system.n64")
            .unwrap();
        let controls = Controls::system(n64);
        let keys = controls.keyboard(&n64.id);
        let key = |code: u32| {
            keys.iter()
                .find(|b| b.physical_input == PhysicalInput::Keyboard { key_code: code })
                .map(|b| b.logical_control.as_str())
        };
        assert_eq!(key(0xff0d), Some("OEN64ButtonStart"));
        assert_eq!(key(0xff52), Some("OEN64AnalogUp"));
        assert_eq!(key(u32::from(b'd')), Some("OEN64ButtonA"));
        assert_eq!(key(u32::from(b's')), Some("OEN64ButtonB"));
        assert_eq!(key(u32::from(b'z')), Some("OEN64ButtonZ"));
        assert_eq!(key(u32::from(b't')), Some("OEN64ButtonDPadUp"));
        assert_eq!(key(u32::from(b'j')), Some("OEN64ButtonCLeft"));
        let pad = controls.gamepad(&n64.id, "pad", 0);
        let input = |physical: PhysicalInput| {
            pad.iter()
                .find(|b| b.physical_input == physical)
                .map(|b| b.logical_control.as_str())
        };
        let button = |name: &str| input(PhysicalInput::GamepadButton { name: name.into() });
        let axis = |name: &str, direction| {
            input(PhysicalInput::GamepadAxis {
                name: name.into(),
                direction,
            })
        };
        assert_eq!(button("south"), Some("OEN64ButtonA"));
        assert_eq!(button("west"), Some("OEN64ButtonB"));
        assert_eq!(button("start"), Some("OEN64ButtonStart"));
        assert_eq!(button("dpad_up"), Some("OEN64ButtonDPadUp"));
        assert_eq!(button("left_shoulder"), Some("OEN64ButtonL"));
        assert_eq!(axis("left_y", Direction::Negative), Some("OEN64AnalogUp"));
        assert_eq!(
            axis("right_x", Direction::Positive),
            Some("OEN64ButtonCRight")
        );
        assert_eq!(
            axis("left_trigger", Direction::Positive),
            Some("OEN64ButtonZ")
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
