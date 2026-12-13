// SPDX-License-Identifier: BSD-3-Clause
//! Typed views of the theme and skin documents (docs/skin-format.md). Every
//! field the renderer uses is required in the theme, so a malformed theme or
//! override fails validation instead of silently using a constant.
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::BTreeMap;

pub const SKIN_FORMAT: &str = "openlator-skin";
pub const THEME_FORMAT: &str = "openlator-skin-theme";
pub const FORMAT_VERSION: u32 = 1;

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Finish {
    pub ks: f64,
    pub sh: f64,
    pub kb: f64,
    pub kbx: f64,
    pub kf: f64,
    #[serde(default)]
    pub sp: f64,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Ambient {
    pub base: f64,
    pub sky: f64,
    pub front: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Occlusion {
    pub radius_pt: f64,
    pub passes: u32,
    pub strength: f64,
    pub floor: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Shadow {
    pub step_pt: f64,
    pub steps: u32,
    pub hardness: f64,
    pub near: f64,
    pub ramp: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Sparkle {
    pub base: f64,
    pub range: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Fresnel {
    pub power: f64,
    pub base: f64,
    pub sky: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Light {
    pub key: [f64; 3],
    pub shadow_caster: [f64; 3],
    pub softbox: [f64; 3],
    pub key_strength: f64,
    pub ambient: Ambient,
    pub ao: Occlusion,
    pub shadow: Shadow,
    pub sparkle: Sparkle,
    pub metal_tint: f64,
    pub fresnel: Fresnel,
    pub body_falloff: f64,
    pub cavity: f64,
    pub cavity_floor: f64,
    pub grain_pt: f64,
    pub normal_blur_px: u32,
    pub margin_pt: f64,
    pub render_scale: f64,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct ButtonProfile {
    pub socket_gap: f64,
    pub socket_depth: f64,
    pub socket_lip: f64,
    pub shoulder_bevel: f64,
    pub shoulder_bevel_ratio: f64,
    pub rest: f64,
    pub pressed: f64,
    pub dish_bevel: f64,
    pub dish_power: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct DpadProfile {
    pub arm_ratio: f64,
    pub corner_radius: f64,
    pub socket_gap: f64,
    pub socket_depth: f64,
    pub socket_lip: f64,
    pub shoulder_bevel: f64,
    pub rest: f64,
    pub pressed: f64,
    pub center_dimple: f64,
    pub dimple_width: f64,
    pub crown: f64,
    pub tilt: f64,
    pub arrow_size: f64,
    pub arrow_scale: f64,
    pub split_radius: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct DiscProfile {
    pub socket_gap: f64,
    pub socket_depth: f64,
    pub socket_lip: f64,
    pub bevel: f64,
    pub rest: f64,
    pub pressed: f64,
    pub dish: f64,
    pub cross_width: f64,
    pub cross_length: f64,
    pub cross_edge: f64,
    pub cross_ridge: f64,
    pub arrow_offset: f64,
    pub arrow_size: f64,
    pub arrow_depth: f64,
    pub center_dimple: f64,
    pub dimple_width: f64,
    pub tilt: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct KeyProfile {
    pub slot: f64,
    pub slot_depth: f64,
    pub slot_lip: f64,
    pub rest: f64,
    pub pressed: f64,
    pub bevel_ratio: f64,
    pub cylinder_press: f64,
    pub cylinder_bevel: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct HingeProfile {
    pub base: f64,
    pub top: f64,
    pub corner_radius: f64,
    pub end_bevel: f64,
    pub seam_width: f64,
    pub seam_depth: f64,
    pub mic_radius: f64,
    pub mic_depth: f64,
    pub mic_edge_out: f64,
    pub mic_edge_in: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct BezelProfile {
    pub raise: f64,
    pub bevel: f64,
    pub window_inset: f64,
    pub window_radius: f64,
    pub window_depth: f64,
    pub window_edge_out: f64,
    pub window_edge_in: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct SpeakerProfile {
    pub pitch: f64,
    pub hole_radius: f64,
    pub depth: f64,
    pub edge: f64,
    pub count: u32,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct PanelProfile {
    pub stripe_inset: f64,
    pub stripe_edge: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct StickProfile {
    pub gate_depth: f64,
    pub gate_edge: f64,
    pub gate_dish: f64,
    pub travel: f64,
    pub cap_base: f64,
    pub cap_rise: f64,
    pub cap_bevel: f64,
    pub convex: f64,
    pub concave: f64,
    pub ring_width: f64,
    pub ring_depth: f64,
    pub shaft: f64,
    pub shaft_height: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct GlyphProfile {
    pub edge_in: f64,
    pub edge_out: f64,
    pub reach: f64,
    pub inside: f64,
    pub albedo: f64,
    pub ks: f64,
    pub sh: f64,
    pub kb: f64,
    pub kbx: f64,
    pub kf: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Profiles {
    pub button: ButtonProfile,
    pub dpad: DpadProfile,
    pub disc: DiscProfile,
    pub key: KeyProfile,
    pub hinge: HingeProfile,
    pub bezel: BezelProfile,
    pub speaker: SpeakerProfile,
    pub panel: PanelProfile,
    pub stick: StickProfile,
    pub glyph: GlyphProfile,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Touch {
    pub stick_pad: f64,
    pub dpad_pad: f64,
    pub button_pad: f64,
    pub key_pad_x: f64,
    pub key_pad_y: f64,
    pub key_min: f64,
    pub key_radius: f64,
    pub dead_zone: f64,
    pub diagonal: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct TypeStyle {
    pub size: f64,
    pub weight: u32,
    #[serde(default)]
    pub italic: bool,
    #[serde(default)]
    pub tracking: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct ModelStyle {
    pub size: f64,
    pub weight: u32,
    pub tracking: f64,
    pub gap: f64,
    pub rise: f64,
    pub alpha: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct BrandStyle {
    pub size: f64,
    pub weight: u32,
    #[serde(default)]
    pub italic: bool,
    pub tracking: f64,
    pub model: ModelStyle,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct LabelStyle {
    pub size: f64,
    pub weight: u32,
    pub tracking: f64,
    pub offset: f64,
    pub above: f64,
    pub below: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct OnKeyStyle {
    pub size: f64,
    pub small_size: f64,
    pub weight: u32,
    pub ink: String,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct GlyphStyle {
    pub size: f64,
    pub weight: u32,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct LedStyle {
    pub label: String,
    pub size: f64,
    pub weight: u32,
    pub tracking: f64,
    pub ink: String,
    pub diameter: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct PrintTheme {
    pub font: String,
    pub brand: BrandStyle,
    pub label: LabelStyle,
    pub letter: TypeStyle,
    pub onkey: OnKeyStyle,
    pub glyph: GlyphStyle,
    pub led: LedStyle,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Theme {
    pub format: String,
    pub version: u32,
    pub finishes: BTreeMap<String, Finish>,
    pub light: Light,
    pub profiles: Profiles,
    pub touch: Touch,
    pub print: PrintTheme,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Material {
    pub color: String,
    pub finish: String,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct ScreenSpec {
    pub width: u32,
    pub height: u32,
    pub portrait_scale: f64,
    pub landscape_scale: f64,
    #[serde(default)]
    pub dual: bool,
    #[serde(default)]
    pub lcd_dots: bool,
}
#[derive(Clone, Copy, Debug, Serialize, Deserialize, PartialEq)]
pub struct Point {
    pub x: f64,
    pub y: f64,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct ScreenFrame {
    pub id: String,
    pub x: f64,
    pub y: f64,
    pub w: f64,
    pub h: f64,
    pub r: [f64; 4],
    pub lcd: Point,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub led: Option<Point>,
    /// A secondary display with its own resolution: [width, height, scale] (the VMU).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub res: Option<[f64; 3]>,
    #[serde(default)]
    pub screen: u32,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Stripes {
    pub y: f64,
    pub n: u32,
    pub hh: f64,
    pub gap: f64,
    pub mat: String,
    pub depth: f64,
}

fn zero() -> f64 {
    0.0
}
fn default_align() -> String {
    "left".into()
}

/// One part, tagged by `type`. Optional fields follow the prototype's defaults.
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(tag = "type", rename_all = "lowercase")]
pub enum Part {
    Panel {
        shape: String,
        x: f64,
        y: f64,
        #[serde(default)]
        w: f64,
        #[serde(default)]
        h: f64,
        #[serde(default, rename = "R")]
        radius: f64,
        #[serde(default)]
        rad: f64,
        z: f64,
        edge: f64,
        mat: String,
        #[serde(default = "zero")]
        r: f64,
        #[serde(default)]
        stripes: Option<Stripes>,
        #[serde(default)]
        profile: Option<Value>,
    },
    Dpad {
        x: f64,
        y: f64,
        s: f64,
        mat: String,
        #[serde(default)]
        arrows: f64,
        #[serde(default)]
        split: Option<Value>,
        #[serde(default)]
        profile: Option<Value>,
    },
    Stick {
        x: f64,
        y: f64,
        /// Gate radius.
        #[serde(rename = "R")]
        radius: f64,
        /// Cap diameter.
        s: f64,
        mat: String,
        #[serde(default)]
        gate: Option<String>,
        #[serde(default)]
        convex: Option<Value>,
        #[serde(default)]
        rings: Option<u32>,
        #[serde(default)]
        profile: Option<Value>,
    },
    Disc {
        x: f64,
        y: f64,
        s: f64,
        mat: String,
        #[serde(default)]
        profile: Option<Value>,
    },
    Btn {
        x: f64,
        y: f64,
        s: f64,
        mat: String,
        dome: f64,
        #[serde(default)]
        onkey: Option<String>,
        #[serde(default, rename = "keyInk")]
        key_ink: Option<String>,
        #[serde(default, rename = "onkeySm")]
        onkey_small: Option<Value>,
        #[serde(default)]
        glyph: Option<Value>,
        #[serde(default)]
        letter: Option<String>,
        #[serde(default, rename = "letterAt")]
        letter_at: Option<String>,
        #[serde(default)]
        sq: f64,
        #[serde(default)]
        ink: Option<String>,
        #[serde(default)]
        profile: Option<Value>,
    },
    Key {
        x: f64,
        y: f64,
        w: f64,
        h: f64,
        #[serde(default = "zero")]
        r: f64,
        #[serde(default)]
        rad: Option<f64>,
        #[serde(default)]
        slot: Option<f64>,
        #[serde(default)]
        ht: Option<f64>,
        #[serde(default)]
        cyl: Option<f64>,
        mat: String,
        #[serde(default)]
        onkey: Option<String>,
        #[serde(default, rename = "keyInk")]
        key_ink: Option<String>,
        #[serde(default, rename = "onkeySm")]
        onkey_small: Option<Value>,
        #[serde(default)]
        label: Option<String>,
        #[serde(default, rename = "labelAt")]
        label_at: Option<String>,
        #[serde(default)]
        ink: Option<String>,
        #[serde(default)]
        profile: Option<Value>,
    },
    Hinge {
        x: f64,
        y: f64,
        w: f64,
        h: f64,
        mat: String,
        #[serde(default, rename = "endMat")]
        end_mat: Option<String>,
        #[serde(default)]
        segs: Option<Vec<f64>>,
        #[serde(default)]
        top: Option<f64>,
        #[serde(default)]
        mic: Option<Value>,
        #[serde(default)]
        profile: Option<Value>,
    },
    Speaker {
        x: f64,
        y: f64,
        #[serde(default = "zero")]
        r: f64,
        #[serde(default)]
        n: Option<u32>,
        #[serde(default)]
        profile: Option<Value>,
    },
    Brand {
        x: f64,
        y: f64,
        #[serde(default = "default_align")]
        align: String,
        #[serde(default)]
        small: Option<Value>,
        #[serde(default)]
        ink: Option<String>,
    },
}

impl Part {
    pub fn kind(&self) -> &'static str {
        match self {
            Part::Panel { .. } => "panel",
            Part::Dpad { .. } => "dpad",
            Part::Stick { .. } => "stick",
            Part::Disc { .. } => "disc",
            Part::Btn { .. } => "btn",
            Part::Key { .. } => "key",
            Part::Hinge { .. } => "hinge",
            Part::Speaker { .. } => "speaker",
            Part::Brand { .. } => "brand",
        }
    }
    pub fn profile(&self) -> Option<&Value> {
        match self {
            Part::Panel { profile, .. }
            | Part::Dpad { profile, .. }
            | Part::Stick { profile, .. }
            | Part::Disc { profile, .. }
            | Part::Btn { profile, .. }
            | Part::Key { profile, .. }
            | Part::Hinge { profile, .. }
            | Part::Speaker { profile, .. } => profile.as_ref(),
            Part::Brand { .. } => None,
        }
    }
    pub fn materials(&self) -> Vec<&str> {
        match self {
            Part::Panel { mat, stripes, .. } => {
                let mut list = vec![mat.as_str()];
                if let Some(stripes) = stripes {
                    list.push(&stripes.mat);
                }
                list
            }
            Part::Dpad { mat, .. }
            | Part::Stick { mat, .. }
            | Part::Disc { mat, .. }
            | Part::Btn { mat, .. }
            | Part::Key { mat, .. } => vec![mat.as_str()],
            Part::Hinge { mat, end_mat, .. } => {
                vec![mat.as_str(), end_mat.as_deref().unwrap_or("shell")]
            }
            Part::Speaker { .. } | Part::Brand { .. } => Vec::new(),
        }
    }
    /// Parts a finger can press: the D-pad, disc, buttons and keys.
    pub fn interactive(&self) -> bool {
        matches!(
            self,
            Part::Dpad { .. }
                | Part::Stick { .. }
                | Part::Disc { .. }
                | Part::Btn { .. }
                | Part::Key { .. }
        )
    }
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Layout {
    pub frame: [f64; 2],
    pub screens: Vec<ScreenFrame>,
    pub order: Vec<String>,
    pub parts: BTreeMap<String, Part>,
}
impl Layout {
    /// Part ids in stacking order: `order` first (entries naming deleted parts
    /// are skipped), then any part `order` does not mention, by id.
    pub fn stacking(&self) -> Vec<&str> {
        let mut ids = Vec::new();
        for id in &self.order {
            if self.parts.contains_key(id) && !ids.contains(&id.as_str()) {
                ids.push(id.as_str());
            }
        }
        for id in self.parts.keys() {
            if !ids.contains(&id.as_str()) {
                ids.push(id.as_str());
            }
        }
        ids
    }
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Layouts {
    pub portrait: Layout,
    pub landscape: Layout,
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Skin {
    pub format: String,
    pub version: u32,
    pub id: String,
    pub name: String,
    #[serde(default)]
    pub systems: Vec<String>,
    #[serde(default)]
    pub extends: Option<String>,
    pub wordmark: String,
    pub print: String,
    #[serde(default)]
    pub home_indicator: Option<String>,
    pub screen: ScreenSpec,
    pub materials: BTreeMap<String, Material>,
    pub layouts: Layouts,
    #[serde(default)]
    pub theme: Option<Value>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Orientation {
    Portrait,
    Landscape,
}
impl Orientation {
    pub fn name(self) -> &'static str {
        match self {
            Orientation::Portrait => "portrait",
            Orientation::Landscape => "landscape",
        }
    }
}
impl Skin {
    pub fn layout(&self, orientation: Orientation) -> &Layout {
        match orientation {
            Orientation::Portrait => &self.layouts.portrait,
            Orientation::Landscape => &self.layouts.landscape,
        }
    }
    pub fn lcd_scale(&self, orientation: Orientation) -> f64 {
        match orientation {
            Orientation::Portrait => self.screen.portrait_scale,
            Orientation::Landscape => self.screen.landscape_scale,
        }
    }
}

/// Parses `#rrggbb` (or `#rgb`) into 8-bit sRGB.
pub fn parse_color(text: &str) -> Option<[u8; 3]> {
    let hex = text.strip_prefix('#')?;
    let value = |s: &str| u8::from_str_radix(s, 16).ok();
    match hex.len() {
        6 => Some([value(&hex[0..2])?, value(&hex[2..4])?, value(&hex[4..6])?]),
        3 => {
            let d = |i: usize| value(&hex[i..i + 1]).map(|v| v * 17);
            Some([d(0)?, d(1)?, d(2)?])
        }
        _ => None,
    }
}
