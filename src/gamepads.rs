// SPDX-License-Identifier: BSD-3-Clause
//! Main-thread SDL owner. Callbacks only copy bounded events; application code
//! receives them after the native poll returns, so it cannot re-enter SDL.
use crate::{Result, invalid, native_raw as raw};
use std::{
    ffi::{CStr, c_void},
    marker::PhantomData,
    ptr::NonNull,
    rc::Rc,
};

/// Where a pad's button layout came from (oe_sdl_gamepad_mapping_source).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Mapping {
    #[default]
    Sdl,
    Bundled,
    /// An unknown pad with a guessed standard layout.
    Generated,
}
pub const CAN_RUMBLE: u32 = raw::OE_SDL_GAMEPAD_CAN_RUMBLE as u32;
pub const HAS_GUIDE: u32 = raw::OE_SDL_GAMEPAD_HAS_GUIDE as u32;
#[derive(Clone, Debug, Default)]
pub struct Device {
    pub instance: u32,
    pub player: i32,
    pub vendor: u16,
    pub product: u16,
    pub version: u16,
    pub name: String,
    pub mapping: Mapping,
    pub capabilities: u32,
    pub guid: String,
}
impl Device {
    /// The pad itself, whichever player it is: a reconnect matches it.
    pub fn identity(&self) -> String {
        crate::default_bindings::persistent_device_id(
            self.vendor,
            self.product,
            self.version,
            &self.name,
            -1,
        )
    }
    pub fn persistent_id(&self) -> String {
        crate::default_bindings::persistent_device_id(
            self.vendor,
            self.product,
            self.version,
            &self.name,
            self.player,
        )
    }
}
#[derive(Clone, Debug)]
pub enum Event {
    Device {
        kind: i32,
        device: Device,
    },
    Button {
        instance: u32,
        player: i32,
        button: i32,
        pressed: bool,
    },
    Axis {
        instance: u32,
        player: i32,
        axis: i32,
        value: i16,
    },
}
#[derive(Default)]
struct Context {
    events: Vec<Event>,
    failed: bool,
}
impl Context {
    fn push(&mut self, event: Event) {
        if self.events.len() < 4096 {
            self.events.push(event);
        } else {
            self.failed = true;
        }
    }
}
pub struct Gamepads {
    pointer: NonNull<raw::oe_sdl_gamepads>,
    context: Box<Context>,
    _thread: PhantomData<Rc<()>>,
}
impl Gamepads {
    /// database: an SDL_GameControllerDB file for pads SDL does not know.
    pub fn new(database: Option<&std::path::Path>) -> Result<Self> {
        crate::native::require_ui_thread()?;
        let database = database
            .and_then(|path| path.to_str())
            .map(std::ffi::CString::new)
            .transpose()?;
        let mut context = Box::<Context>::default();
        let callbacks = raw::oe_sdl_gamepad_callbacks {
            device: Some(device),
            button: Some(button),
            axis: Some(axis),
        };
        let mut error = [0; 1024];
        // SAFETY: native copies callbacks. Stable boxed context outlives manager;
        // callbacks copy all borrowed data and never invoke application code.
        let pointer = NonNull::new(unsafe {
            raw::oe_sdl_gamepads_create(
                &callbacks,
                (&mut *context as *mut Context).cast(),
                database
                    .as_ref()
                    .map_or(std::ptr::null(), |path| path.as_ptr()),
                error.as_mut_ptr(),
                error.len(),
            )
        })
        .ok_or_else(|| invalid(text(error.as_ptr())))?;
        Ok(Self {
            pointer,
            context,
            _thread: PhantomData,
        })
    }
    /// Reuse caller-owned event storage. If this fails, release held gameplay
    /// inputs and refresh devices: an event burst may have exceeded the bound.
    pub fn poll(&mut self, events: &mut Vec<Event>) -> Result<()> {
        events.clear();
        let mut processed = 0;
        // SAFETY: live uniquely borrowed main-thread owner, stable callbacks.
        let success = unsafe { raw::oe_sdl_gamepads_poll(self.pointer.as_ptr(), &mut processed) };
        events.append(&mut self.context.events);
        if std::mem::take(&mut self.context.failed) {
            return Err(invalid(
                "Controller event queue overflow; refresh connected devices.",
            ));
        }
        if !success {
            return Err(invalid(self.last_error()));
        }
        Ok(())
    }
    pub fn devices(&self) -> Result<Vec<Device>> {
        // SAFETY: immutable query on the manager's owning thread.
        let count = unsafe { raw::oe_sdl_gamepads_count(self.pointer.as_ptr()) };
        if count > 4096 {
            return Err(invalid("Too many connected game controllers."));
        }
        let mut devices = Vec::with_capacity(count);
        for index in 0..count {
            let mut value = raw::oe_sdl_gamepad_device_info::default();
            // SAFETY: output initialized; returned name is copied before another call.
            if !unsafe { raw::oe_sdl_gamepads_device_at(self.pointer.as_ptr(), index, &mut value) }
            {
                return Err(invalid(self.last_error()));
            }
            devices.push(copy_device(&value));
        }
        Ok(devices)
    }
    pub fn assign_player(&mut self, instance: u32, player: i32) -> Result<()> {
        if player < -1 {
            return Err(invalid("Invalid controller player assignment."));
        }
        // SAFETY: unique main-thread access; callbacks only buffer copied events.
        if !unsafe { raw::oe_sdl_gamepads_assign_player(self.pointer.as_ptr(), instance, player) } {
            return Err(invalid(self.last_error()));
        }
        Ok(())
    }
    /// Both zero stops the motors; an effect lasts duration_ms unless renewed.
    pub fn rumble(&mut self, instance: u32, low: u16, high: u16, duration_ms: u32) -> Result<()> {
        // SAFETY: unique main-thread access to a live manager.
        if !unsafe {
            raw::oe_sdl_gamepads_rumble(self.pointer.as_ptr(), instance, low, high, duration_ms)
        } {
            return Err(invalid(self.last_error()));
        }
        Ok(())
    }
    /// Diagnostics and tests: an SDL virtual pad, no kernel device. mapped
    /// false attaches a joystick SDL has no layout for. Returns its instance.
    pub fn attach_virtual(
        &mut self,
        name: &str,
        vendor: u16,
        product: u16,
        mapped: bool,
    ) -> Result<u32> {
        let name = std::ffi::CString::new(name)?;
        // SAFETY: unique main-thread access; the name is copied by SDL.
        let instance = unsafe {
            raw::oe_sdl_gamepads_attach_virtual(
                self.pointer.as_ptr(),
                name.as_ptr(),
                vendor,
                product,
                mapped,
            )
        };
        if instance == 0 {
            return Err(invalid(self.last_error()));
        }
        Ok(instance)
    }
    pub fn detach_virtual(&mut self, instance: u32) -> bool {
        // SAFETY: unique main-thread access to a live manager.
        unsafe { raw::oe_sdl_gamepads_detach_virtual(self.pointer.as_ptr(), instance) }
    }
    pub fn press_virtual(&mut self, instance: u32, button: i32, pressed: bool) -> bool {
        // SAFETY: unique main-thread access to a live manager.
        unsafe {
            raw::oe_sdl_gamepads_set_virtual_button(
                self.pointer.as_ptr(),
                instance,
                button,
                pressed,
            )
        }
    }
    /// The last (low, high) rumble a virtual pad received.
    pub fn virtual_rumble(&mut self, instance: u32) -> Option<(u16, u16)> {
        let (mut low, mut high) = (0, 0);
        // SAFETY: unique main-thread access; outputs are live locals.
        unsafe {
            raw::oe_sdl_gamepads_virtual_rumble(
                self.pointer.as_ptr(),
                instance,
                &mut low,
                &mut high,
            )
        }
        .then_some((low, high))
    }
    fn last_error(&self) -> String {
        // SAFETY: returned text lives until next non-const manager call; copied now.
        text(unsafe { raw::oe_sdl_gamepads_last_error(self.pointer.as_ptr()) })
    }
}
impl Drop for Gamepads {
    fn drop(&mut self) {
        // SAFETY: one main-thread owner; context remains alive during destroy.
        unsafe { raw::oe_sdl_gamepads_destroy(self.pointer.as_ptr()) };
    }
}
// Private text helper only receives native, NUL-terminated manager diagnostics
// and callback names, while their documented borrow remains valid.
fn text(value: *const std::ffi::c_char) -> String {
    if value.is_null() {
        return "Controller operation failed.".into();
    }
    // SAFETY: every caller uses SDL-owned NUL-terminated text within its borrow.
    unsafe { CStr::from_ptr(value) }
        .to_string_lossy()
        .into_owned()
}
fn copy_device(value: &raw::oe_sdl_gamepad_device_info) -> Device {
    Device {
        instance: value.instance_id,
        player: value.player_index,
        vendor: value.vendor_id,
        product: value.product_id,
        version: value.product_version,
        name: text(value.name),
        mapping: match value.mapping_source {
            raw::OE_SDL_GAMEPAD_MAPPING_BUNDLED => Mapping::Bundled,
            raw::OE_SDL_GAMEPAD_MAPPING_GENERATED => Mapping::Generated,
            _ => Mapping::Sdl,
        },
        capabilities: value.capabilities,
        guid: if value.guid.is_null() {
            String::new()
        } else {
            text(value.guid)
        },
    }
}
fn receive(context: *mut c_void, make: impl FnOnce() -> Event) {
    // SAFETY: SDL receives the stable boxed Context until manager destruction;
    // it invokes callbacks synchronously and without manager re-entry.
    let context = unsafe { &mut *context.cast::<Context>() };
    if std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| context.push(make()))).is_err() {
        context.failed = true;
    }
}
unsafe extern "C" fn device(
    context: *mut c_void,
    kind: i32,
    value: *const raw::oe_sdl_gamepad_device_info,
) {
    if value.is_null() {
        return;
    }
    receive(context, || Event::Device {
        kind,
        device: copy_device(
            // SAFETY: native callback contract supplies a valid borrowed device.
            unsafe { &*value },
        ),
    });
}
unsafe extern "C" fn button(
    context: *mut c_void,
    instance: u32,
    player: i32,
    button: i32,
    pressed: bool,
    _timestamp: u64,
) {
    receive(context, || Event::Button {
        instance,
        player,
        button,
        pressed,
    });
}
unsafe extern "C" fn axis(
    context: *mut c_void,
    instance: u32,
    player: i32,
    axis: i32,
    value: i16,
    _timestamp: u64,
) {
    receive(context, || Event::Axis {
        instance,
        player,
        axis,
        value,
    });
}

pub fn button_name(button: i32) -> Option<&'static str> {
    const NAMES: [&str; 26] = [
        "south",
        "east",
        "west",
        "north",
        "back",
        "guide",
        "start",
        "left_stick",
        "right_stick",
        "left_shoulder",
        "right_shoulder",
        "dpad_up",
        "dpad_down",
        "dpad_left",
        "dpad_right",
        "misc1",
        "right_paddle1",
        "left_paddle1",
        "right_paddle2",
        "left_paddle2",
        "touchpad",
        "misc2",
        "misc3",
        "misc4",
        "misc5",
        "misc6",
    ];
    usize::try_from(button)
        .ok()
        .and_then(|index| NAMES.get(index).copied())
}
pub fn axis_name(axis: i32) -> Option<&'static str> {
    const NAMES: [&str; 6] = [
        "left_x",
        "left_y",
        "right_x",
        "right_y",
        "left_trigger",
        "right_trigger",
    ];
    usize::try_from(axis)
        .ok()
        .and_then(|index| NAMES.get(index).copied())
}
pub fn axis_value(value: i16) -> f32 {
    (f32::from(value) / 32767.0).clamp(-1.0, 1.0)
}
