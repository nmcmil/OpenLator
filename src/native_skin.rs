// SPDX-License-Identifier: BSD-3-Clause
//! Hands a resolved console skin to the C facade: the overlay (LCD rects,
//! touch areas, prints) as plain structs, and the renderer behind three C
//! callbacks the UI calls on a worker thread.
use crate::native_raw as raw;
use openlator_skins::cache::Rendering;
use openlator_skins::overlay::{HitKind, Overlay, PrintKind};
use openlator_skins::{Orientation, Renderer};
use std::collections::BTreeMap;
use std::ffi::{CString, c_char, c_int, c_void};
use std::sync::Arc;

/// The controls a skin's touch areas send, by part id.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Controls {
    pub buttons: BTreeMap<String, String>,
    /// Pads (the D-pad, disc, sticks): up, down, left, right.
    pub pads: BTreeMap<String, [Option<String>; 4]>,
    /// Pads whose controls are analog axes: sticks send their position.
    pub analog: std::collections::BTreeSet<String>,
    /// The theme's radial dead zone.
    pub dead_zone: f64,
}

pub struct SkinHandle {
    pub id: String,
    pub name: String,
    pub renderer: Arc<Renderer>,
    pub overlays: [Overlay; 2],
    pub shells: [u32; 2],
    pub controls: Controls,
}

/// What a render callback hands C, kept alive until release.
struct Owner {
    _rendering: Arc<Rendering>,
    _ids: Vec<CString>,
    images: Vec<raw::OELinuxUISkinImage>,
}

unsafe extern "C" fn render(
    renderer: *mut c_void,
    landscape: c_int,
    width: u32,
    height: u32,
    scale: f64,
    pressed: c_int,
    out: *mut raw::OELinuxUISkinRendering,
) -> c_int {
    if renderer.is_null()
        || out.is_null()
        || width == 0
        || height == 0
        || scale.is_nan()
        || scale <= 0.0
    {
        return 0;
    }
    // SAFETY: renderer is the Box<Arc<Renderer>> leaked in to_raw; C keeps it alive until destroy.
    let renderer = unsafe { &*renderer.cast::<Arc<Renderer>>() };
    let orientation = if landscape != 0 {
        Orientation::Landscape
    } else {
        Orientation::Portrait
    };
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let rendering = renderer.render(
            orientation,
            width as usize,
            height as usize,
            scale,
            pressed != 0,
        );
        let mut ids = Vec::new();
        let mut images = vec![raw::OELinuxUISkinImage {
            pixels: rendering.base.rgba.as_ptr(),
            width: rendering.base.width as u32,
            height: rendering.base.height as u32,
            x: 0,
            y: 0,
            part: std::ptr::null(),
            state: 0,
        }];
        for pressed in &rendering.pressed {
            let id = CString::new(pressed.id.as_str()).unwrap_or_default();
            images.push(raw::OELinuxUISkinImage {
                pixels: pressed.image.rgba.as_ptr(),
                width: pressed.image.width as u32,
                height: pressed.image.height as u32,
                x: pressed.image.x as i32,
                y: pressed.image.y as i32,
                part: id.as_ptr(),
                state: pressed.state.code(),
            });
            ids.push(id);
        }
        let milliseconds = rendering.total_ms;
        (
            Box::new(Owner {
                _rendering: rendering,
                _ids: ids,
                images,
            }),
            milliseconds,
        )
    }));
    let Ok((owner, milliseconds)) = result else {
        return 0;
    };
    // SAFETY: out is the caller's writable struct; the owner keeps every pointer valid until release.
    unsafe {
        (*out).images = owner.images.as_ptr();
        (*out).count = owner.images.len();
        (*out).milliseconds = milliseconds;
        (*out).owner = Box::into_raw(owner).cast();
    }
    1
}
unsafe extern "C" fn release(_renderer: *mut c_void, rendering: *mut raw::OELinuxUISkinRendering) {
    if rendering.is_null() {
        return;
    }
    // SAFETY: owner came from Box::into_raw in render and is released exactly once.
    unsafe {
        let owner = (*rendering).owner;
        if !owner.is_null() {
            drop(Box::from_raw(owner.cast::<Owner>()));
        }
        (*rendering).owner = std::ptr::null_mut();
        (*rendering).images = std::ptr::null();
        (*rendering).count = 0;
    }
}
unsafe extern "C" fn destroy(renderer: *mut c_void) {
    if !renderer.is_null() {
        // SAFETY: the Box leaked in to_raw; C calls destroy once, after its last render.
        drop(unsafe { Box::from_raw(renderer.cast::<Arc<Renderer>>()) });
    }
}

fn rgb(color: [u8; 3]) -> u32 {
    (u32::from(color[0]) << 16) | (u32::from(color[1]) << 8) | u32::from(color[2])
}

/// C strings and arrays that must outlive one facade call.
#[derive(Default)]
pub struct Storage {
    strings: Vec<CString>,
    lcds: Vec<Vec<raw::OELinuxUISkinLcd>>,
    hits: Vec<Vec<raw::OELinuxUISkinHit>>,
    prints: Vec<Vec<raw::OELinuxUISkinPrint>>,
}
impl Storage {
    pub fn text(&mut self, value: &str) -> *const c_char {
        let value = CString::new(value.replace('\0', "")).unwrap_or_default();
        let pointer = value.as_ptr();
        self.strings.push(value);
        pointer
    }
    fn optional(&mut self, value: Option<&String>) -> *const c_char {
        value.map_or(std::ptr::null(), |v| self.text(v))
    }
    fn layout(
        &mut self,
        overlay: &Overlay,
        shell: u32,
        controls: &Controls,
    ) -> raw::OELinuxUISkinLayout {
        let lcds: Vec<raw::OELinuxUISkinLcd> = overlay
            .lcds
            .iter()
            .map(|l| raw::OELinuxUISkinLcd {
                screen: l.screen,
                x: l.x,
                y: l.y,
                width: l.w,
                height: l.h,
                has_led: i32::from(l.led.is_some()),
                led_x: l.led.map_or(0.0, |p| p.0),
                led_y: l.led.map_or(0.0, |p| p.1),
            })
            .collect();
        let mut hits = Vec::new();
        for hit in &overlay.hits {
            let pad = controls.pads.get(&hit.id);
            let direction = |s: &mut Self, i: usize| s.optional(pad.and_then(|p| p[i].as_ref()));
            let entry = raw::OELinuxUISkinHit {
                identifier: self.text(&hit.id),
                kind: match hit.kind {
                    HitKind::Round => 0,
                    HitKind::Key => 1,
                    HitKind::Pad => 2,
                    HitKind::Inert => 3,
                },
                x: hit.x,
                y: hit.y,
                width: hit.w,
                height: hit.h,
                rotation: hit.rotation,
                radius: hit.radius,
                control: self.optional(controls.buttons.get(&hit.id)),
                up: direction(self, 0),
                down: direction(self, 1),
                left: direction(self, 2),
                right: direction(self, 3),
                gate: if controls.analog.contains(&hit.id) {
                    hit.gate
                } else {
                    0.0
                },
            };
            hits.push(entry);
        }
        let mut prints = Vec::new();
        for p in &overlay.prints {
            let entry = raw::OELinuxUISkinPrint {
                kind: match p.kind {
                    PrintKind::Text => 0,
                    PrintKind::Brand => 1,
                    PrintKind::OnKey => 2,
                    PrintKind::Vertical => 3,
                    PrintKind::Glyph => 4,
                },
                text: self.text(&p.text),
                detail: self.text(&p.detail),
                x: p.x,
                y: p.y,
                anchor: p.anchor,
                rotation: p.rotation,
                size: p.size,
                weight: p.weight,
                italic: i32::from(p.italic),
                tracking: p.tracking,
                color: rgb(p.color),
            };
            prints.push(entry);
        }
        let layout = raw::OELinuxUISkinLayout {
            width: overlay.frame[0],
            height: overlay.frame[1],
            lcds: lcds.as_ptr(),
            lcd_count: lcds.len(),
            hits: hits.as_ptr(),
            hit_count: hits.len(),
            prints: prints.as_ptr(),
            print_count: prints.len(),
            shell_color: shell,
        };
        self.lcds.push(lcds);
        self.hits.push(hits);
        self.prints.push(prints);
        layout
    }
}

/// The facade struct for a skin; pointers stay valid while `storage` lives.
/// The renderer box is leaked into it and owned by C from the call on.
pub fn to_raw(skin: &SkinHandle, storage: &mut Storage) -> raw::OELinuxUISkin {
    let overlay = &skin.overlays[0];
    let portrait = storage.layout(&skin.overlays[0], skin.shells[0], &skin.controls);
    let landscape = storage.layout(&skin.overlays[1], skin.shells[1], &skin.controls);
    raw::OELinuxUISkin {
        identifier: storage.text(&skin.id),
        name: storage.text(&skin.name),
        font: storage.text(&overlay.font),
        portrait,
        landscape,
        lcd_dots: i32::from(overlay.dots),
        dead_zone: overlay.dead_zone,
        diagonal: overlay.diagonal,
        model_size: overlay.model.size,
        model_weight: overlay.model.weight,
        model_tracking: overlay.model.tracking,
        model_gap: overlay.model.gap,
        model_rise: overlay.model.rise,
        model_alpha: overlay.model.alpha,
        led_diameter: overlay.led_diameter,
        renderer: Box::into_raw(Box::new(skin.renderer.clone())).cast(),
        render: Some(render),
        release: Some(release),
        destroy: Some(destroy),
    }
}
