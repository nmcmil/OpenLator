// SPDX-License-Identifier: BSD-3-Clause
use crate::{Result, paths::atomic_write};
use serde::{Deserialize, Serialize};
use std::path::Path;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq, PartialOrd, Ord)]
#[serde(rename_all = "camelCase")]
pub enum Direction {
    Negative,
    Positive,
}

// Keep Foundation's externally tagged enum shape so existing bindings survive.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq, PartialOrd, Ord)]
#[serde(rename_all = "camelCase")]
pub enum PhysicalInput {
    Keyboard {
        #[serde(rename = "keyCode")]
        key_code: u32,
    },
    GamepadButton {
        name: String,
    },
    GamepadAxis {
        name: String,
        direction: Direction,
    },
    GamepadHat {
        name: String,
    },
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Binding {
    pub id: String,
    #[serde(rename = "systemID")]
    pub system_id: String,
    pub player: u32,
    #[serde(rename = "deviceID")]
    pub device_id: String,
    pub logical_control: String,
    pub physical_input: PhysicalInput,
    pub dead_zone: f32,
}

impl Binding {
    pub fn new(
        system: &str,
        player: u32,
        device: &str,
        control: &str,
        input: PhysicalInput,
    ) -> Self {
        Self {
            id: crate::new_id(),
            system_id: system.into(),
            player,
            device_id: device.into(),
            logical_control: control.into(),
            physical_input: input,
            dead_zone: 0.25,
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct LogicalEvent {
    pub player: u32,
    pub control: String,
    pub value: f32,
}

#[derive(Default)]
pub struct Mapper {
    bindings: Vec<Binding>,
    values: Vec<f32>,
    generation: u64,
}

impl Mapper {
    pub fn replace(&mut self, bindings: Vec<Binding>, generation: u64) {
        if generation >= self.generation {
            self.generation = generation;
            self.values = vec![0.0; bindings.len()];
            self.bindings = bindings;
        }
    }

    pub fn bind(&mut self, binding: Binding) {
        for index in (0..self.bindings.len()).rev() {
            let b = &self.bindings[index];
            if b.system_id == binding.system_id
                && b.player == binding.player
                && b.device_id == binding.device_id
                && b.logical_control == binding.logical_control
            {
                self.bindings.remove(index);
                self.values.remove(index);
            }
        }
        self.bindings.push(binding);
        self.values.push(0.0);
    }

    pub fn bindings(&self) -> &[Binding] {
        &self.bindings
    }

    /// Each physical source retains its contribution. Releasing a keyboard key
    /// cannot release a control still held by a pad or another mapped key.
    pub fn map(
        &mut self,
        system: &str,
        device: &str,
        input: &PhysicalInput,
        value: f32,
        generation: u64,
    ) -> Vec<LogicalEvent> {
        if generation != self.generation {
            return Vec::new();
        }
        let mut affected = Vec::new();
        for (index, binding) in self.bindings.iter().enumerate() {
            if binding.system_id != system
                || binding.device_id != device
                || &binding.physical_input != input
            {
                continue;
            }
            self.values[index] = match input {
                PhysicalInput::GamepadAxis { direction, .. } => {
                    let directed = if *direction == Direction::Positive {
                        value
                    } else {
                        -value
                    };
                    if directed.is_finite() && directed >= binding.dead_zone.clamp(0.0, 0.95) {
                        directed.min(1.0)
                    } else {
                        0.0
                    }
                }
                _ => {
                    if value.is_finite() && value > 0.5 {
                        1.0
                    } else {
                        0.0
                    }
                }
            };
            let slot = (binding.player, binding.logical_control.clone());
            if !affected.contains(&slot) {
                affected.push(slot);
            }
        }
        self.aggregate(system, affected)
    }
    fn aggregate(&self, system: &str, slots: Vec<(u32, String)>) -> Vec<LogicalEvent> {
        slots
            .into_iter()
            .map(|(player, control)| {
                let value = self
                    .bindings
                    .iter()
                    .zip(&self.values)
                    .filter(|(b, _)| {
                        b.system_id == system && b.player == player && b.logical_control == control
                    })
                    .map(|(_, v)| *v)
                    .fold(0.0, f32::max);
                LogicalEvent {
                    player,
                    control,
                    value,
                }
            })
            .collect()
    }
    pub fn disconnect(&mut self, system: &str, device: &str, generation: u64) -> Vec<LogicalEvent> {
        if generation != self.generation {
            return Vec::new();
        }
        let mut affected = Vec::new();
        for (index, binding) in self.bindings.iter().enumerate() {
            if binding.system_id != system || binding.device_id != device {
                continue;
            }
            self.values[index] = 0.0;
            let slot = (binding.player, binding.logical_control.clone());
            if !affected.contains(&slot) {
                affected.push(slot);
            }
        }
        self.aggregate(system, affected)
    }
    /// Deliver these releases before replacing bindings or changing sessions.
    pub fn release_all(&mut self, system: &str, generation: u64) -> Vec<LogicalEvent> {
        if generation != self.generation {
            return Vec::new();
        }
        let mut affected = Vec::new();
        for (binding, value) in self.bindings.iter().zip(&mut self.values) {
            if binding.system_id != system {
                continue;
            }
            *value = 0.0;
            let slot = (binding.player, binding.logical_control.clone());
            if !affected.contains(&slot) {
                affected.push(slot);
            }
        }
        self.aggregate(system, affected)
    }
}

const MAX_BINDING_BYTES: usize = 4 * 1024 * 1024;
const MAX_BINDINGS: usize = 16384;
pub fn load(path: &Path) -> Result<Vec<Binding>> {
    use std::io::Read;
    match std::fs::File::open(path) {
        Ok(file) => {
            let mut bytes = Vec::new();
            file.take(MAX_BINDING_BYTES as u64 + 1)
                .read_to_end(&mut bytes)?;
            if bytes.len() > MAX_BINDING_BYTES {
                return Err(crate::invalid(
                    "Input bindings file exceeds the 4 MiB limit.",
                ));
            }
            let bindings: Vec<Binding> = serde_json::from_slice(&bytes)?;
            if bindings.len() > MAX_BINDINGS {
                return Err(crate::invalid("Too many input bindings."));
            }
            Ok(bindings)
        }
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(Vec::new()),
        Err(error) => Err(error.into()),
    }
}
pub fn save(path: &Path, bindings: &[Binding]) -> Result<()> {
    if bindings.len() > MAX_BINDINGS {
        return Err(crate::invalid("Too many input bindings."));
    }
    let bytes = serde_json::to_vec_pretty(bindings)?;
    if bytes.len() > MAX_BINDING_BYTES {
        return Err(crate::invalid("Input bindings exceed the 4 MiB limit."));
    }
    atomic_write(path, &bytes)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn button() -> PhysicalInput {
        PhysicalInput::GamepadButton {
            name: "south".into(),
        }
    }
    #[test]
    fn mixed_sources_hold_until_the_last_source_releases_or_disconnects() {
        let mut mapper = Mapper::default();
        mapper.replace(
            vec![
                Binding::new(
                    "snes",
                    0,
                    "keyboard",
                    "A",
                    PhysicalInput::Keyboard { key_code: 100 },
                ),
                Binding::new("snes", 0, "pad", "A", button()),
            ],
            1,
        );
        mapper.map(
            "snes",
            "keyboard",
            &PhysicalInput::Keyboard { key_code: 100 },
            1.0,
            1,
        );
        mapper.map("snes", "pad", &button(), 1.0, 1);
        assert_eq!(
            mapper.map(
                "snes",
                "keyboard",
                &PhysicalInput::Keyboard { key_code: 100 },
                0.0,
                1
            )[0]
            .value,
            1.0
        );
        assert_eq!(mapper.disconnect("snes", "pad", 1)[0].value, 0.0);
        mapper.map(
            "snes",
            "keyboard",
            &PhysicalInput::Keyboard { key_code: 100 },
            1.0,
            1,
        );
        assert_eq!(mapper.release_all("snes", 1)[0].value, 0.0);
    }
    #[test]
    fn bindings_retain_foundation_shape_and_portable_identity() {
        let temp = crate::TestDirectory::new();
        let path = temp.0.join("bindings.json");
        let old = r#"[{"id":"77E56778-659D-4924-9C74-9E6B8B99E3CC","systemID":"snes","player":1,"deviceID":"sdl-guid:player-1","logicalControl":"B","physicalInput":{"keyboard":{"keyCode":122}},"deadZone":0.25}]"#;
        std::fs::write(&path, old).unwrap();
        let bindings = load(&path).unwrap();
        assert_eq!(
            bindings[0].physical_input,
            PhysicalInput::Keyboard { key_code: 122 }
        );
        save(&path, &bindings).unwrap();
        assert_eq!(
            serde_json::from_slice::<serde_json::Value>(&std::fs::read(&path).unwrap()).unwrap(),
            serde_json::from_str::<serde_json::Value>(old).unwrap()
        );
        for input in [
            button(),
            PhysicalInput::GamepadAxis {
                name: "leftx".into(),
                direction: Direction::Negative,
            },
            PhysicalInput::GamepadHat {
                name: "hat0-up".into(),
            },
        ] {
            let binding = Binding::new("snes", 1, "guid:1", "B", input);
            save(&path, std::slice::from_ref(&binding)).unwrap();
            assert_eq!(load(&path).unwrap(), vec![binding]);
        }
    }
    #[test]
    fn rejects_stale_session_generations() {
        let mut mapper = Mapper::default();
        let binding = Binding::new("snes", 1, "pad", "B", button());
        mapper.replace(vec![binding], 2);
        mapper.replace(Vec::new(), 1);
        assert_eq!(mapper.map("snes", "pad", &button(), 1.0, 2).len(), 1);
        assert!(mapper.map("snes", "pad", &button(), 1.0, 1).is_empty());
        assert!(mapper.disconnect("snes", "pad", 1).is_empty());
    }
    #[test]
    fn maps_player_and_system_and_device_without_cross_talk() {
        let mut mapper = Mapper::default();
        mapper.bind(Binding::new("snes", 2, "pad", "B", button()));
        let mapped = mapper.map("snes", "pad", &button(), 1.0, 0);
        assert_eq!(
            mapped,
            vec![LogicalEvent {
                player: 2,
                control: "B".into(),
                value: 1.0
            }]
        );
        assert!(mapper.map("gba", "pad", &button(), 1.0, 0).is_empty());
        assert!(mapper.map("snes", "other", &button(), 1.0, 0).is_empty());
    }
    #[test]
    fn applies_directional_dead_zone_and_clamps_analog_input() {
        let input = PhysicalInput::GamepadAxis {
            name: "leftx".into(),
            direction: Direction::Negative,
        };
        let mut mapper = Mapper::default();
        mapper.bind(Binding::new("snes", 1, "pad", "Left", input.clone()));
        assert_eq!(mapper.map("snes", "pad", &input, -0.1, 0)[0].value, 0.0);
        assert_eq!(mapper.map("snes", "pad", &input, -0.75, 0)[0].value, 0.75);
        assert_eq!(mapper.map("snes", "pad", &input, -2.0, 0)[0].value, 1.0);
        assert_eq!(mapper.map("snes", "pad", &input, f32::NAN, 0)[0].value, 0.0);
    }
    #[test]
    fn disconnect_releases_every_control_for_the_device() {
        let mut mapper = Mapper::default();
        mapper.bind(Binding::new("snes", 1, "pad", "B", button()));
        mapper.bind(Binding::new(
            "snes",
            1,
            "pad",
            "A",
            PhysicalInput::GamepadButton {
                name: "east".into(),
            },
        ));
        mapper.bind(Binding::new("snes", 1, "other", "A", button()));
        let events = mapper.disconnect("snes", "pad", 0);
        assert_eq!(events.len(), 2);
        assert!(events.iter().all(|e| e.value == 0.0));
    }
}
