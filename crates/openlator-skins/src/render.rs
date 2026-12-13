// SPDX-License-Identifier: BSD-3-Clause
//! The lit height-field renderer, ported from the approved prototype's
//! `renderWindow()`: parts are height functions in points, shaded per pixel
//! with a key light, ray-marched soft shadows, blurred-height ambient
//! occlusion, Blinn specular, Fresnel sheen and cavity darkening, in linear
//! light. Every constant comes from the resolved theme.
use crate::catalog::{Resolved, Result};
use crate::model::*;
use std::f64::consts::PI;

const SQRT3: f64 = 1.732_050_8;

fn clamp(x: f64, a: f64, b: f64) -> f64 {
    if x < a {
        a
    } else if x > b {
        b
    } else {
        x
    }
}
fn sstep(a: f64, b: f64, x: f64) -> f64 {
    let t = clamp((x - a) / (b - a), 0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}
fn bevel(d: f64, b: f64) -> f64 {
    if d <= 0.0 {
        0.0
    } else if d >= b {
        1.0
    } else {
        let t = 1.0 - d / b;
        (1.0 - t * t).sqrt()
    }
}
/// JavaScript's Math.round (halves toward +infinity).
fn js_round(x: f64) -> f64 {
    (x + 0.5).floor()
}
fn sign(x: f64) -> f64 {
    if x > 0.0 {
        1.0
    } else if x < 0.0 {
        -1.0
    } else {
        0.0
    }
}
fn sd_box(px: f64, py: f64, hw: f64, hh: f64, r: f64) -> f64 {
    let qx = px.abs() - hw + r;
    let qy = py.abs() - hh + r;
    qx.max(0.0).hypot(qy.max(0.0)) + qx.max(qy).min(0.0) - r
}
fn sd_oct(px: f64, py: f64, r: f64) -> f64 {
    let (kx, ky, kz) = (-0.923_879_532_5, 0.382_683_432_3, 0.414_213_562_3);
    let (mut px, mut py) = (px.abs(), py.abs());
    let mut d = 2.0 * (kx * px + ky * py).min(0.0);
    px -= d * kx;
    py -= d * ky;
    d = 2.0 * (-kx * px + ky * py).min(0.0);
    px -= d * -kx;
    py -= d * ky;
    px -= clamp(px, -kz * r, kz * r);
    py -= r;
    px.hypot(py) * sign(py)
}
fn sd_tri(px: f64, py: f64, r: f64) -> f64 {
    let k = SQRT3;
    let mut px = px.abs() - r;
    let mut py = py + r / k;
    if px + k * py > 0.0 {
        let nx = (px - k * py) / 2.0;
        let ny = (-k * px - py) / 2.0;
        px = nx;
        py = ny;
    }
    px -= clamp(px, -2.0 * r, 0.0);
    -px.hypot(py) * sign(py)
}
/// ToInt32 of a JavaScript number.
fn to_i32(value: f64) -> i32 {
    let wrapped = value.trunc().rem_euclid(4_294_967_296.0);
    (wrapped as u64 as u32) as i32
}
/// The prototype's integer hash, bit for bit (including its float products).
pub fn hash(x: i64, y: i64) -> f64 {
    let mut h = to_i32(x as f64 * 374_761_393.0 + y as f64 * 668_265_263.0);
    h = to_i32(f64::from(h ^ ((h as u32) >> 13) as i32) * 1_274_126_177.0);
    let out = (h ^ ((h as u32 >> 16) as i32)) as u32;
    f64::from(out) / 4_294_967_295.0
}
fn srgb_to_linear(rgb: [u8; 3]) -> [f64; 3] {
    rgb.map(|v| (f64::from(v) / 255.0).powf(2.2))
}
fn linear_to_srgb(v: f64) -> u8 {
    js_round(255.0 * clamp(v, 0.0, 1.0).powf(1.0 / 2.2)) as u8
}
fn normalize(v: [f64; 3]) -> [f64; 3] {
    let l = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt();
    [v[0] / l, v[1] / l, v[2] / l]
}

#[derive(Clone, Debug)]
struct Mat {
    a: [f64; 3],
    ks: f64,
    sh: f64,
    kb: f64,
    kbx: f64,
    kf: f64,
    sp: f64,
}

/// A pressed state; `Dir` is the D-pad or disc direction (-1, 0 or 1 per axis).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum State {
    Up,
    Down,
    Dir(i8, i8),
}
impl State {
    /// The code the touch layer uses: 0 for down, (dx+1)*3+(dy+1)+1 for a direction.
    pub fn code(self) -> u32 {
        match self {
            State::Up => u32::MAX,
            State::Down => 0,
            State::Dir(dx, dy) => ((dx + 1) * 3 + (dy + 1)) as u32 + 1,
        }
    }
}

#[derive(Clone, Copy)]
enum MatRef {
    Index(u8),
    /// A socket: the panel material underneath, depth-darkened.
    Base,
}

#[derive(Clone)]
struct Bounds {
    x0: f64,
    y0: f64,
    x1: f64,
    y1: f64,
}
impl Bounds {
    fn contains(&self, x: f64, y: f64) -> bool {
        !(x < self.x0 || x > self.x1 || y < self.y0 || y > self.y1)
    }
}

#[derive(Clone)]
enum PanelShape {
    Circle {
        x: f64,
        y: f64,
        r: f64,
    },
    Rect {
        cx: f64,
        cy: f64,
        hw: f64,
        hh: f64,
        rad: f64,
        cos: f64,
        sin: f64,
        stripes: Option<(Stripes, u8)>,
    },
}
#[derive(Clone)]
struct Panel {
    bounds: Bounds,
    shape: PanelShape,
    z: f64,
    edge: f64,
    mat: u8,
    profile: PanelProfile,
}

#[derive(Clone)]
enum Shape {
    Bezel {
        frame: ScreenFrame,
        lw: f64,
        lh: f64,
        mat: u8,
        black: u8,
        profile: BezelProfile,
    },
    Button {
        x: f64,
        y: f64,
        s: f64,
        dome: f64,
        mat: u8,
        profile: ButtonProfile,
    },
    Dpad {
        x: f64,
        y: f64,
        s: f64,
        arrows: f64,
        split: bool,
        mat: u8,
        dark: u8,
        profile: DpadProfile,
        glyph: GlyphProfile,
    },
    Stick {
        x: f64,
        y: f64,
        radius: f64,
        cap: f64,
        octagon: bool,
        convex: bool,
        rings: u32,
        mat: u8,
        profile: StickProfile,
    },
    Disc {
        x: f64,
        y: f64,
        s: f64,
        mat: u8,
        dark: u8,
        profile: DiscProfile,
        glyph: GlyphProfile,
    },
    Key {
        x: f64,
        y: f64,
        hw: f64,
        hh: f64,
        rad: f64,
        slot: f64,
        ht: f64,
        cyl: Option<f64>,
        cos: f64,
        sin: f64,
        mat: u8,
        profile: KeyProfile,
    },
    Hinge {
        x: f64,
        y: f64,
        w: f64,
        h: f64,
        segs: Vec<f64>,
        top: f64,
        mic: bool,
        mat: u8,
        end: u8,
        profile: HingeProfile,
    },
    Speaker {
        x: f64,
        y: f64,
        n: u32,
        cos: f64,
        sin: f64,
        profile: SpeakerProfile,
    },
}
/// A part that owns its pixels (the first in stacking order wins).
#[derive(Clone)]
pub struct Owner {
    pub id: String,
    bounds: Bounds,
    shape: Shape,
    /// Pressed states to pre-render; empty for parts that never press.
    pub states: Vec<State>,
}
impl Owner {
    /// The design-space box a pressed state re-renders.
    pub fn bounds(&self) -> (f64, f64, f64, f64) {
        (
            self.bounds.x0,
            self.bounds.y0,
            self.bounds.x1,
            self.bounds.y1,
        )
    }
}

/// One orientation of a resolved skin, compiled for rendering.
#[derive(Clone)]
pub struct Scene {
    materials: Vec<Mat>,
    panels: Vec<Panel>,
    pub owners: Vec<Owner>,
    light: Light,
    frame: [f64; 2],
}

fn arrows_at(px: f64, py: f64, e: f64, a: f64, depth: f64, glyph: &GlyphProfile) -> (f64, bool) {
    let mut hb = 0.0;
    let mut inside = false;
    for (ax, ay, ang) in [
        (0.0, -e, 0.0),
        (0.0, e, PI),
        (-e, 0.0, -PI / 2.0),
        (e, 0.0, PI / 2.0),
    ] {
        let qx = px - ax;
        let qy = py - ay;
        let (sn, c) = (-ang).sin_cos();
        let rx = qx * c - qy * sn;
        let ry = qx * sn + qy * c;
        let d = sd_tri(rx, -ry, a);
        if d < glyph.reach {
            hb -= depth * (1.0 - sstep(glyph.edge_in, glyph.edge_out, d));
        }
        if d < glyph.inside {
            inside = true;
        }
    }
    (hb, inside)
}

impl Shape {
    /// Height (pt, shell = 0) and material at (x, y), or None outside the part.
    fn eval(&self, x: f64, y: f64, state: State) -> Option<(f64, MatRef)> {
        let (dx, dy, pressed, down) = match state {
            State::Dir(dx, dy) => (f64::from(dx), f64::from(dy), dx != 0 || dy != 0, false),
            State::Down => (0.0, 0.0, false, true),
            State::Up => (0.0, 0.0, false, false),
        };
        match self {
            Shape::Bezel {
                frame: b,
                lw,
                lh,
                mat,
                black,
                profile: p,
            } => {
                let bcx = b.x + b.w / 2.0;
                let bcy = b.y + b.h / 2.0;
                let lcx = b.x + b.lcd.x + lw / 2.0;
                let lcy = b.y + b.lcd.y + lh / 2.0;
                let px = x - bcx;
                let py = y - bcy;
                let r = if px > 0.0 {
                    if py > 0.0 { b.r[2] } else { b.r[1] }
                } else if py > 0.0 {
                    b.r[3]
                } else {
                    b.r[0]
                };
                let sd = sd_box(px, py, b.w / 2.0, b.h / 2.0, r);
                if sd > 0.0 {
                    return None;
                }
                let mut h = p.raise * bevel(-sd, p.bevel);
                let mut m = *mat;
                let sl = sd_box(
                    x - lcx,
                    y - lcy,
                    lw / 2.0 + p.window_inset,
                    lh / 2.0 + p.window_inset,
                    p.window_radius,
                );
                if sl < p.window_edge_out {
                    h -= p.window_depth * sstep(p.window_edge_out, p.window_edge_in, sl);
                    if sl < 0.0 {
                        m = *black;
                    }
                }
                Some((h, MatRef::Index(m)))
            }
            Shape::Button {
                x: cx,
                y: cy,
                s,
                dome,
                mat,
                profile: p,
            } => {
                let big_r = s / 2.0;
                let d = p.socket_depth;
                let r = (x - cx).hypot(y - cy);
                let sock = r - (big_r + p.socket_gap);
                if sock > 0.0 {
                    return None;
                }
                let hs = -d * sstep(0.0, p.socket_lip, -sock);
                let b = r - big_r;
                if b < 0.0 {
                    let ht = if down { p.pressed } else { p.rest };
                    let q = 1.0 - (r / big_r) * (r / big_r);
                    let mut hb = -d
                        + (ht + d)
                            * bevel(-b, p.shoulder_bevel.min(big_r * p.shoulder_bevel_ratio))
                        + dome * q;
                    if *dome < 0.0 {
                        hb = -d + (ht + d) * bevel(-b, p.dish_bevel) + dome * q.powf(p.dish_power);
                    }
                    if hb > hs {
                        return Some((hb, MatRef::Index(*mat)));
                    }
                }
                Some((hs, MatRef::Base))
            }
            Shape::Dpad {
                x: cx,
                y: cy,
                s,
                arrows,
                split,
                mat,
                dark,
                profile: p,
                glyph,
            } => {
                let t = js_round(s * p.arm_ratio);
                let e = t * p.arrow_size;
                let a = t * p.arrow_scale * p.arrow_size;
                let d = p.socket_depth;
                let px = x - cx;
                let py = y - cy;
                let sc = sd_box(px, py, s / 2.0, t / 2.0, p.corner_radius).min(sd_box(
                    px,
                    py,
                    t / 2.0,
                    s / 2.0,
                    p.corner_radius,
                ));
                let sock = sc - p.socket_gap;
                if sock > 0.0 {
                    return None;
                }
                let hs = -d * sstep(0.0, p.socket_lip, -sock);
                if sc < 0.0 {
                    let mut hb = -d
                        + ((if pressed { p.pressed } else { p.rest }) + d)
                            * bevel(-sc, p.shoulder_bevel);
                    // The PlayStation pad: the centre is cut away to the socket floor.
                    if *split && px.hypot(py) < t * p.split_radius {
                        return Some((hs, MatRef::Base));
                    }
                    let dw = t * p.dimple_width;
                    let dimple = if *split { 0.0 } else { p.center_dimple };
                    hb -= dimple * (-(px * px + py * py) / (dw * dw)).exp();
                    hb += p.crown
                        * (1.0
                            - (px * px).min(py * py).min((t / 2.0) * (t / 2.0))
                                / ((t / 2.0) * (t / 2.0)));
                    let mut inside = false;
                    if *arrows > 0.0 {
                        let (dh, ia) = arrows_at(px, py, e, a, *arrows, glyph);
                        hb += dh;
                        inside = ia;
                    }
                    if pressed {
                        hb -= (dx * px + dy * py) * p.tilt;
                    }
                    if hb > hs {
                        return Some((hb, MatRef::Index(if inside { *dark } else { *mat })));
                    }
                }
                Some((hs, MatRef::Base))
            }
            Shape::Stick {
                x: cx,
                y: cy,
                radius,
                cap,
                octagon,
                convex,
                rings,
                mat,
                profile: p,
            } => {
                let px = x - cx;
                let py = y - cy;
                let dg = if *octagon {
                    sd_oct(px, py, *radius)
                } else {
                    px.hypot(py) - radius
                };
                if dg > 0.0 {
                    return None;
                }
                let h = -p.gate_depth * sstep(0.0, p.gate_edge, -dg)
                    - p.gate_dish
                        * (1.0 - clamp((px * px + py * py) / (radius * radius), 0.0, 1.0));
                let (ox, oy) = (dx * radius * p.travel, dy * radius * p.travel);
                let r = (px - ox).hypot(py - oy);
                if r < *cap {
                    let q = r / cap;
                    let dome = if *convex { p.convex } else { -p.concave };
                    let mut hb = p.cap_base
                        + p.cap_rise * bevel(cap - r, p.cap_bevel)
                        + dome * (1.0 - q * q);
                    for i in 1..=*rings {
                        let rr = cap * f64::from(i) / f64::from(rings + 1);
                        if (r - rr).abs() < p.ring_width {
                            hb -= p.ring_depth * (1.0 - (r - rr).abs() / p.ring_width);
                        }
                    }
                    if hb > h {
                        return Some((hb, MatRef::Index(*mat)));
                    }
                }
                if (px - ox * 0.5).hypot(py - oy * 0.5) < cap * p.shaft {
                    return Some((h.max(p.shaft_height), MatRef::Index(*mat)));
                }
                Some((h, MatRef::Base))
            }
            Shape::Disc {
                x: cx,
                y: cy,
                s,
                mat,
                dark,
                profile: p,
                glyph,
            } => {
                let big_r = s / 2.0;
                let t = big_r * p.cross_width;
                let d = p.socket_depth;
                let px = x - cx;
                let py = y - cy;
                let r = px.hypot(py);
                let sock = r - (big_r + p.socket_gap);
                if sock > 0.0 {
                    return None;
                }
                let hs = -d * sstep(0.0, p.socket_lip, -sock);
                if r < big_r {
                    let mut hb = -d
                        + ((if pressed { p.pressed } else { p.rest }) + d)
                            * bevel(big_r - r, p.bevel)
                        - p.dish * (1.0 - (r / big_r) * (r / big_r));
                    let len = big_r * p.cross_length;
                    let cr = sd_box(px, py, t / 2.0, len, t / 2.0).min(sd_box(
                        px,
                        py,
                        len,
                        t / 2.0,
                        t / 2.0,
                    ));
                    hb += p.cross_ridge * sstep(p.cross_edge, -p.cross_edge, cr);
                    let (dh, inside) = arrows_at(
                        px,
                        py,
                        big_r * p.arrow_offset,
                        t * p.arrow_size,
                        p.arrow_depth,
                        glyph,
                    );
                    hb += dh;
                    let dw = t * p.dimple_width;
                    hb -= p.center_dimple * (-(r * r) / (dw * dw)).exp();
                    if pressed {
                        hb -= (dx * px + dy * py) * p.tilt;
                    }
                    if hb > hs {
                        return Some((hb, MatRef::Index(if inside { *dark } else { *mat })));
                    }
                }
                Some((hs, MatRef::Base))
            }
            Shape::Key {
                x: cx,
                y: cy,
                hw,
                hh,
                rad,
                slot,
                ht,
                cyl,
                cos,
                sin,
                mat,
                profile: p,
            } => {
                let qx = x - cx;
                let qy = y - cy;
                let px = qx * cos - qy * sin;
                let py = qx * sin + qy * cos;
                let sd0 = p.slot_depth;
                let sl = sd_box(px, py, hw + slot, hh + slot, rad + slot);
                if sl > 0.0 {
                    return None;
                }
                let hs = -sd0 * sstep(0.0, p.slot_lip, -sl);
                let sd = sd_box(px, py, *hw, *hh, *rad);
                if sd < 0.0 {
                    let hb = if let Some(cyl) = cyl {
                        let t = clamp(py / hh, -1.0, 1.0);
                        let top = if down { cyl - p.cylinder_press } else { *cyl };
                        let hb = -sd0 + (top + sd0) * (1.0 - t * t).sqrt();
                        -sd0 + (hb + sd0) * bevel(-sd, p.cylinder_bevel)
                    } else {
                        let height = if down { p.pressed } else { *ht };
                        -sd0 + (height + sd0) * bevel(-sd, rad.min(*hh) * p.bevel_ratio)
                    };
                    if hb > hs {
                        return Some((hb, MatRef::Index(*mat)));
                    }
                }
                Some((hs, MatRef::Base))
            }
            Shape::Hinge {
                x: x0,
                y: y0,
                w,
                h,
                segs,
                top,
                mic,
                mat,
                end,
                profile: p,
            } => {
                let cx = x0 + w / 2.0;
                let cy = y0 + h / 2.0;
                let hh = h / 2.0;
                let px = x - cx;
                let py = y - cy;
                let sd = sd_box(px, py, w / 2.0, hh, p.corner_radius);
                if sd > 0.0 {
                    return None;
                }
                let t = clamp(py / hh, -1.0, 1.0);
                let mut height = -p.base + (top + p.base) * (1.0 - t * t).sqrt();
                height = -p.base + (height + p.base) * bevel(-sd, p.end_bevel);
                let u = (px + w / 2.0) / w;
                let is_end =
                    segs.first().is_some_and(|s| u < *s) || segs.get(1).is_some_and(|s| u > *s);
                for sg in segs {
                    let dd = (u - sg).abs() * w;
                    if dd < p.seam_width {
                        height -= p.seam_depth * (1.0 - dd / p.seam_width);
                    }
                }
                if *mic {
                    let d = px.hypot(py) - p.mic_radius;
                    if d < p.mic_edge_out {
                        height -= p.mic_depth * sstep(p.mic_edge_out, p.mic_edge_in, d);
                    }
                }
                Some((height, MatRef::Index(if is_end { *end } else { *mat })))
            }
            Shape::Speaker {
                x: cx,
                y: cy,
                n,
                cos,
                sin,
                profile: p,
            } => {
                let g = p.pitch;
                let half = f64::from(n - 1) * g / 2.0;
                let qx = x - cx;
                let qy = y - cy;
                let px = qx * cos - qy * sin + half;
                let py = qx * sin + qy * cos + half;
                let last = f64::from(n - 1);
                let ix = clamp(js_round(px / g), 0.0, last);
                let iy = clamp(js_round(py / g), 0.0, last);
                let d = (px - ix * g).hypot(py - iy * g) - p.hole_radius;
                if d > 0.0 {
                    return None;
                }
                Some((-p.depth * sstep(0.0, p.edge, -d), MatRef::Base))
            }
        }
    }
}

impl Panel {
    /// (height with stripes, height without stripes, material).
    fn eval(&self, x: f64, y: f64) -> Option<(f64, f64, u8)> {
        match &self.shape {
            PanelShape::Circle { x: cx, y: cy, r } => {
                let sd = (x - cx).hypot(y - cy) - r;
                if sd > 0.0 {
                    return None;
                }
                let z = self.z * sstep(0.0, self.edge, -sd);
                Some((z, z, self.mat))
            }
            PanelShape::Rect {
                cx,
                cy,
                hw,
                hh,
                rad,
                cos,
                sin,
                stripes,
            } => {
                let qx = x - cx;
                let qy = y - cy;
                let px = qx * cos - qy * sin;
                let py = qx * sin + qy * cos;
                let sd = sd_box(px, py, *hw, *hh, *rad);
                if sd > 0.0 {
                    return None;
                }
                let mut z = self.z * sstep(0.0, self.edge, -sd);
                let z0 = z;
                let mut m = self.mat;
                if let Some((st, sm)) = stripes {
                    if sd < -self.profile.stripe_inset {
                        let per = st.hh + st.gap;
                        let i = ((y - st.y) / per).floor();
                        if i >= 0.0 && i < f64::from(st.n) {
                            let f = (y - st.y) - i * per;
                            if f < st.hh {
                                m = *sm;
                                z -= st.depth
                                    * sstep(0.0, self.profile.stripe_edge, f.min(st.hh - f));
                            }
                        }
                    }
                }
                Some((z, z0, m))
            }
        }
    }
}

impl Scene {
    pub fn new(resolved: &Resolved, orientation: Orientation) -> Result<Scene> {
        let skin = &resolved.skin;
        let theme = &resolved.theme;
        let layout = skin.layout(orientation);
        // Materials: each skin material, then its darker twin for debossed glyphs, then black.
        let names: Vec<&String> = std::iter::once(
            skin.materials
                .keys()
                .find(|k| *k == "shell")
                .expect("validated"),
        )
        .chain(skin.materials.keys().filter(|k| *k != "shell"))
        .collect();
        let glyph = &theme.profiles.glyph;
        let mut materials = Vec::new();
        for name in &names {
            let m = &skin.materials[*name];
            let f = &theme.finishes[&m.finish];
            materials.push(Mat {
                a: srgb_to_linear(parse_color(&m.color).expect("validated")),
                ks: f.ks,
                sh: f.sh,
                kb: f.kb,
                kbx: f.kbx,
                kf: f.kf,
                sp: f.sp,
            });
        }
        let count = materials.len();
        for i in 0..count {
            let a = materials[i].a.map(|v| v * glyph.albedo);
            materials.push(Mat {
                a,
                ks: glyph.ks,
                sh: glyph.sh,
                kb: glyph.kb,
                kbx: glyph.kbx,
                kf: glyph.kf,
                sp: 0.0,
            });
        }
        materials.push(Mat {
            a: [0.0; 3],
            ks: 0.0,
            sh: 1.0,
            kb: 0.0,
            kbx: 1.0,
            kf: 0.0,
            sp: 0.0,
        });
        let black = (materials.len() - 1) as u8;
        // A material the skin lacks is the shell (index 0), as in the prototype.
        let index = |name: &str| names.iter().position(|n| n.as_str() == name).unwrap_or(0) as u8;
        let dark = |name: &str| (index(name) as usize + count) as u8;

        let mut panels = Vec::new();
        let mut owners = Vec::new();
        let scale = skin.lcd_scale(orientation);
        let (lw, lh) = (
            f64::from(skin.screen.width) * scale,
            f64::from(skin.screen.height) * scale,
        );
        for (i, frame) in layout.screens.iter().enumerate() {
            let (lw, lh) = frame.res.map_or((lw, lh), |r| (r[0] * r[2], r[1] * r[2]));
            owners.push(Owner {
                id: format!("bezel{i}"),
                bounds: Bounds {
                    x0: frame.x - 4.0,
                    y0: frame.y - 4.0,
                    x1: frame.x + frame.w + 4.0,
                    y1: frame.y + frame.h + 4.0,
                },
                shape: Shape::Bezel {
                    frame: frame.clone(),
                    lw,
                    lh,
                    mat: index("bezel"),
                    black,
                    profile: theme.profiles.bezel.clone(),
                },
                states: Vec::new(),
            });
        }
        let rot = |deg: f64| {
            let (s, c) = (-deg * PI / 180.0).sin_cos();
            (c, s)
        };
        for id in layout.stacking() {
            let part = &layout.parts[id];
            match part {
                Part::Panel {
                    shape,
                    x,
                    y,
                    w,
                    h,
                    radius,
                    rad,
                    z,
                    edge,
                    mat,
                    r,
                    stripes,
                    ..
                } => {
                    let profile: PanelProfile = resolved.profile(&theme.profiles.panel, part)?;
                    let m = index(mat);
                    if shape == "circle" {
                        panels.push(Panel {
                            bounds: Bounds {
                                x0: x - radius - 1.0,
                                y0: y - radius - 1.0,
                                x1: x + radius + 1.0,
                                y1: y + radius + 1.0,
                            },
                            shape: PanelShape::Circle {
                                x: *x,
                                y: *y,
                                r: *radius,
                            },
                            z: *z,
                            edge: *edge,
                            mat: m,
                            profile,
                        });
                    } else {
                        let (cx, cy) = (x + w / 2.0, y + h / 2.0);
                        let ext = w.hypot(*h) / 2.0 + 1.0;
                        let (c, s) = rot(*r);
                        panels.push(Panel {
                            bounds: Bounds {
                                x0: cx - ext,
                                y0: cy - ext,
                                x1: cx + ext,
                                y1: cy + ext,
                            },
                            shape: PanelShape::Rect {
                                cx,
                                cy,
                                hw: w / 2.0,
                                hh: h / 2.0,
                                rad: *rad,
                                cos: c,
                                sin: s,
                                stripes: stripes.clone().map(|st| {
                                    let sm = index(&st.mat);
                                    (st, sm)
                                }),
                            },
                            z: *z,
                            edge: *edge,
                            mat: m,
                            profile,
                        });
                    }
                }
                Part::Btn {
                    x, y, s, mat, dome, ..
                } => {
                    let ext = s / 2.0 + 8.0;
                    owners.push(Owner {
                        id: id.to_owned(),
                        bounds: Bounds {
                            x0: x - ext,
                            y0: y - ext,
                            x1: x + ext,
                            y1: y + ext + 3.0,
                        },
                        shape: Shape::Button {
                            x: *x,
                            y: *y,
                            s: *s,
                            dome: *dome,
                            mat: index(mat),
                            profile: resolved.profile(&theme.profiles.button, part)?,
                        },
                        states: vec![State::Down],
                    });
                }
                Part::Stick {
                    x,
                    y,
                    radius,
                    s,
                    mat,
                    gate,
                    convex,
                    rings,
                    ..
                } => {
                    let ext = radius + 8.0;
                    owners.push(Owner {
                        id: id.to_owned(),
                        bounds: Bounds {
                            x0: x - ext,
                            y0: y - ext,
                            x1: x + ext,
                            y1: y + ext + 3.0,
                        },
                        shape: Shape::Stick {
                            x: *x,
                            y: *y,
                            radius: *radius,
                            cap: s / 2.0,
                            octagon: gate.as_deref() == Some("oct"),
                            convex: convex.as_ref().is_some_and(truthy),
                            rings: rings.unwrap_or(0),
                            mat: index(mat),
                            profile: resolved.profile(&theme.profiles.stick, part)?,
                        },
                        states: directions(),
                    });
                }
                Part::Dpad {
                    x,
                    y,
                    s,
                    mat,
                    arrows,
                    split,
                    ..
                } => {
                    let ext = s / 2.0 + 8.0;
                    owners.push(Owner {
                        id: id.to_owned(),
                        bounds: Bounds {
                            x0: x - ext,
                            y0: y - ext,
                            x1: x + ext,
                            y1: y + ext + 3.0,
                        },
                        shape: Shape::Dpad {
                            x: *x,
                            y: *y,
                            s: *s,
                            arrows: *arrows,
                            split: split.as_ref().is_some_and(truthy),
                            mat: index(mat),
                            dark: dark(mat),
                            profile: resolved.profile(&theme.profiles.dpad, part)?,
                            glyph: glyph.clone(),
                        },
                        states: directions(),
                    });
                }
                Part::Disc { x, y, s, mat, .. } => {
                    let ext = s / 2.0 + 8.0;
                    owners.push(Owner {
                        id: id.to_owned(),
                        bounds: Bounds {
                            x0: x - ext,
                            y0: y - ext,
                            x1: x + ext,
                            y1: y + ext + 3.0,
                        },
                        shape: Shape::Disc {
                            x: *x,
                            y: *y,
                            s: *s,
                            mat: index(mat),
                            dark: dark(mat),
                            profile: resolved.profile(&theme.profiles.disc, part)?,
                            glyph: glyph.clone(),
                        },
                        states: directions(),
                    });
                }
                Part::Key {
                    x,
                    y,
                    w,
                    h,
                    r,
                    rad,
                    slot,
                    ht,
                    cyl,
                    mat,
                    ..
                } => {
                    let profile: KeyProfile = resolved.profile(&theme.profiles.key, part)?;
                    let (hw, hh) = (w / 2.0, h / 2.0);
                    let slot = slot.unwrap_or(profile.slot);
                    let ext = hw + slot + 6.0;
                    let (c, s) = rot(*r);
                    owners.push(Owner {
                        id: id.to_owned(),
                        bounds: Bounds {
                            x0: x - ext,
                            y0: y - ext,
                            x1: x + ext,
                            y1: y + ext,
                        },
                        shape: Shape::Key {
                            x: *x,
                            y: *y,
                            hw,
                            hh,
                            rad: rad.unwrap_or(hh),
                            slot,
                            ht: ht.unwrap_or(profile.rest),
                            cyl: cyl.filter(|c| *c != 0.0),
                            cos: c,
                            sin: s,
                            mat: index(mat),
                            profile,
                        },
                        states: vec![State::Down],
                    });
                }
                Part::Hinge {
                    x,
                    y,
                    w,
                    h,
                    mat,
                    end_mat,
                    segs,
                    top,
                    mic,
                    ..
                } => {
                    let profile: HingeProfile = resolved.profile(&theme.profiles.hinge, part)?;
                    owners.push(Owner {
                        id: id.to_owned(),
                        bounds: Bounds {
                            x0: x - 2.0,
                            y0: y - 2.0,
                            x1: x + w + 2.0,
                            y1: y + h + 2.0,
                        },
                        shape: Shape::Hinge {
                            x: *x,
                            y: *y,
                            w: *w,
                            h: *h,
                            segs: segs.clone().unwrap_or_else(|| vec![0.2, 0.8]),
                            top: top.filter(|t| *t != 0.0).unwrap_or(profile.top),
                            mic: mic.as_ref().is_some_and(truthy),
                            mat: index(mat),
                            end: index(end_mat.as_deref().unwrap_or("shell")),
                            profile,
                        },
                        states: Vec::new(),
                    });
                }
                Part::Speaker { x, y, r, n, .. } => {
                    let profile: SpeakerProfile =
                        resolved.profile(&theme.profiles.speaker, part)?;
                    let n = n.filter(|n| *n > 0).unwrap_or(profile.count).max(1);
                    let ext = f64::from(n - 1) * profile.pitch / 2.0 + 8.0;
                    let (c, s) = rot(*r);
                    owners.push(Owner {
                        id: id.to_owned(),
                        bounds: Bounds {
                            x0: x - ext,
                            y0: y - ext,
                            x1: x + ext,
                            y1: y + ext,
                        },
                        shape: Shape::Speaker {
                            x: *x,
                            y: *y,
                            n,
                            cos: c,
                            sin: s,
                            profile,
                        },
                        states: Vec::new(),
                    });
                }
                Part::Brand { .. } => {}
            }
        }
        Ok(Scene {
            materials,
            panels,
            owners,
            light: theme.light.clone(),
            frame: layout.frame,
        })
    }
    pub fn frame(&self) -> [f64; 2] {
        self.frame
    }
}
fn truthy(value: &serde_json::Value) -> bool {
    match value {
        serde_json::Value::Bool(b) => *b,
        serde_json::Value::Number(n) => n.as_f64().is_some_and(|v| v != 0.0),
        serde_json::Value::Null => false,
        _ => true,
    }
}
fn directions() -> Vec<State> {
    let mut list = Vec::new();
    for dx in -1..=1 {
        for dy in -1..=1 {
            if dx != 0 || dy != 0 {
                list.push(State::Dir(dx, dy));
            }
        }
    }
    list
}

/// Maps device pixels to design points: x = (i + 0.5 - origin_x) / density.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Grid {
    pub density: f64,
    pub origin_x: f64,
    pub origin_y: f64,
}
impl Grid {
    pub fn x(&self, i: i64) -> f64 {
        (i as f64 + 0.5 - self.origin_x) / self.density
    }
    pub fn y(&self, j: i64) -> f64 {
        (j as f64 + 0.5 - self.origin_y) / self.density
    }
    /// The device-pixel column a design point falls in.
    pub fn column(&self, x: f64) -> f64 {
        x * self.density + self.origin_x
    }
    pub fn row(&self, y: f64) -> f64 {
        y * self.density + self.origin_y
    }
}

/// Tightly packed RGBA8 pixels placed at (x, y) in the full render.
#[derive(Clone, Debug, PartialEq)]
pub struct Image {
    pub x: i64,
    pub y: i64,
    pub width: usize,
    pub height: usize,
    pub rgba: Vec<u8>,
}

fn box_blur(src: &[f32], w: usize, h: usize, r: usize) -> Vec<f32> {
    if r == 0 {
        return src.to_vec();
    }
    let n = (2 * r + 1) as f64;
    let mut tmp = vec![0f32; src.len()];
    let mut out = vec![0f32; src.len()];
    let ri = r as i64;
    let cl = |v: i64, max: usize| v.clamp(0, max as i64 - 1) as usize;
    for j in 0..h {
        let row = j * w;
        let mut acc = 0.0f64;
        for i in -ri..=ri {
            acc += f64::from(src[row + cl(i, w)]);
        }
        for i in 0..w as i64 {
            tmp[row + i as usize] = (acc / n) as f32;
            acc += f64::from(src[row + cl(i + ri + 1, w)]) - f64::from(src[row + cl(i - ri, w)]);
        }
    }
    for i in 0..w {
        let mut acc = 0.0f64;
        for j in -ri..=ri {
            acc += f64::from(tmp[cl(j, h) * w + i]);
        }
        for j in 0..h as i64 {
            out[j as usize * w + i] = (acc / n) as f32;
            acc +=
                f64::from(tmp[cl(j + ri + 1, h) * w + i]) - f64::from(tmp[cl(j - ri, h) * w + i]);
        }
    }
    out
}

fn threads() -> usize {
    std::thread::available_parallelism()
        .map_or(1, |n| n.get())
        .clamp(1, 16)
}
/// Runs `work(row, out_row)` over rows in parallel.
fn rows<T: Send>(data: &mut [T], width: usize, work: impl Fn(usize, &mut [T]) + Sync) {
    let height = data.len() / width.max(1);
    let n = threads().min(height.max(1));
    let chunk = height.div_ceil(n).max(1);
    std::thread::scope(|scope| {
        for (c, block) in data.chunks_mut(chunk * width).enumerate() {
            let work = &work;
            scope.spawn(move || {
                for (k, row) in block.chunks_mut(width).enumerate() {
                    work(c * chunk + k, row);
                }
            });
        }
    });
}

impl Scene {
    /// Renders device pixels [px0, px1) x [py0, py1) with the given part states.
    pub fn render(
        &self,
        grid: Grid,
        px0: i64,
        py0: i64,
        px1: i64,
        py1: i64,
        states: &[(usize, State)],
    ) -> Image {
        let l = &self.light;
        let d = grid.density;
        let mg = (l.margin_pt * d).ceil() as i64;
        let (ex0, ey0, ex1, ey1) = (px0 - mg, py0 - mg, px1 + mg, py1 + mg);
        let (w, h) = ((ex1 - ex0) as usize, (ey1 - ey0) as usize);
        let state_of = |owner: usize| {
            states
                .iter()
                .find(|(o, _)| *o == owner)
                .map_or(State::Up, |(_, s)| *s)
        };
        // Height field, cavity depth and material per extended pixel.
        let mut field = vec![(0f32, 0f32, 0u8); w * h];
        rows(&mut field, w, |j, row| {
            let gj = ey0 + j as i64;
            let y = grid.y(gj);
            for (i, cell) in row.iter_mut().enumerate() {
                let gi = ex0 + i as i64;
                let x = grid.x(gi);
                let (mut z, mut z0, mut bm) = (0.0, 0.0, 0u8);
                for p in &self.panels {
                    if p.bounds.contains(x, y) {
                        if let Some((pz, pz0, pm)) = p.eval(x, y) {
                            z = pz;
                            z0 = pz0;
                            bm = pm;
                        }
                    }
                }
                let (mut rel, mut m, mut cav) = (0.0, bm, 0.0);
                for (o, owner) in self.owners.iter().enumerate() {
                    if owner.bounds.contains(x, y) {
                        if let Some((hh, mr)) = owner.shape.eval(x, y, state_of(o)) {
                            rel = hh;
                            // Parts sit on the stripe-free panel height.
                            z = z0;
                            match mr {
                                MatRef::Index(mi) => m = mi,
                                MatRef::Base => cav = rel.min(0.0),
                            }
                            break;
                        }
                    }
                }
                let grain = (hash(gi, gj) - 0.5) * l.grain_pt;
                *cell = ((z + rel + grain) as f32, cav as f32, m);
            }
        });
        let hf: Vec<f32> = field.iter().map(|c| c.0).collect();
        let radius = js_round(l.ao.radius_pt * d).max(0.0) as usize;
        let mut bl = hf.clone();
        for _ in 0..l.ao.passes {
            bl = box_blur(&bl, w, h, radius);
        }
        let bs = box_blur(&hf, w, h, l.normal_blur_px as usize);
        let lk = normalize(l.key);
        let ls = normalize(l.shadow_caster);
        let sl = ls[0].hypot(ls[1]);
        let (stx, sty, tan_e) = (ls[0] / sl, ls[1] / sl, ls[2] / sl);
        let hk = normalize([lk[0], lk[1], lk[2] + 1.0]);
        let hb = normalize(l.softbox);
        let (ow, oh) = ((px1 - px0) as usize, (py1 - py0) as usize);
        let mut rgba = vec![0u8; ow * oh * 4];
        let step = l.shadow.step_pt * d;
        let frame_h = self.frame[1];
        rows(&mut rgba, ow * 4, |j, row| {
            let gj = (py0 - ey0) as usize + j;
            for i in 0..ow {
                let gi = (px0 - ex0) as usize + i;
                let k = gj * w + gi;
                let (h0f, cv, m) = field[k];
                let mat = &self.materials[m as usize];
                let at = |kk: usize| f64::from(bs[kk.min(bs.len() - 1)]);
                let mut nx = -(at(k + 1) - at(k.saturating_sub(1))) * d / 2.0;
                let mut ny = -(at(k + w) - at(k.saturating_sub(w))) * d / 2.0;
                let mut nz = 1.0;
                let nl = (nx * nx + ny * ny + nz * nz).sqrt();
                nx /= nl;
                ny /= nl;
                nz /= nl;
                let h0 = f64::from(h0f);
                let mut sh = 1.0f64;
                for s in 1..=l.shadow.steps {
                    let dd = f64::from(s) * step;
                    let si = js_round(gi as f64 + stx * dd);
                    let sj = js_round(gj as f64 + sty * dd);
                    if si < 0.0 || sj < 0.0 || si >= w as f64 || sj >= h as f64 {
                        break;
                    }
                    let ray = h0 + (dd / d) * tan_e;
                    let hs = f64::from(hf[sj as usize * w + si as usize]);
                    if hs > ray {
                        sh = sh.min(
                            clamp(1.0 - (hs - ray) * l.shadow.hardness, 0.0, 1.0)
                                * clamp(l.shadow.near + (dd / d) * l.shadow.ramp, 0.0, 1.0),
                        );
                    }
                }
                let occl = (f64::from(bl[k]) - h0).max(0.0);
                let ao = clamp(1.0 / (1.0 + l.ao.strength * occl), l.ao.floor, 1.0);
                let ndl = (nx * lk[0] + ny * lk[1] + nz * lk[2]).max(0.0);
                let amb = (l.ambient.base - l.ambient.sky * ny + l.ambient.front * nz) * ao;
                let vg = 1.0
                    - l.body_falloff * (((ey0 + gj as i64) as f64 - grid.origin_y) / d) / frame_h;
                let nhk = (nx * hk[0] + ny * hk[1] + nz * hk[2]).max(0.0);
                let nhb = (nx * hb[0] + ny * hb[1] + nz * hb[2]).max(0.0);
                let spark = if mat.sp != 0.0 {
                    l.sparkle.base
                        + l.sparkle.range * hash(ex0 + gi as i64 + 7, ey0 + gj as i64 + 3)
                } else {
                    1.0
                };
                let spec =
                    (mat.ks * nhk.powf(mat.sh) * spark * sh + mat.kb * nhb.powf(mat.kbx)) * ao;
                let fr = mat.kf
                    * (1.0 - nz).powf(l.fresnel.power)
                    * (l.fresnel.base - l.fresnel.sky * ny)
                    * ao;
                let cv = f64::from(cv);
                let cav = if cv < 0.0 {
                    clamp(1.0 + cv * l.cavity, l.cavity_floor, 1.0).powi(2)
                } else {
                    1.0
                };
                let amax = mat.a[0].max(mat.a[1]).max(mat.a[2]);
                for q in 0..3 {
                    let a = mat.a[q] * cav;
                    let tint = if mat.sp != 0.0 {
                        l.metal_tint + (1.0 - l.metal_tint) * mat.a[q] / amax
                    } else {
                        1.0
                    };
                    let v = a * (amb + l.key_strength * ndl * sh) * vg
                        + (spec + fr) * tint * (if cav < 1.0 { cav } else { 1.0 });
                    row[i * 4 + q] = linear_to_srgb(v);
                }
                row[i * 4 + 3] = 255;
            }
        });
        Image {
            x: px0,
            y: py0,
            width: ow,
            height: oh,
            rgba,
        }
    }

    /// The device-pixel box a part's pressed render covers, clipped to the image.
    pub fn owner_pixels(
        &self,
        grid: Grid,
        owner: usize,
        width: i64,
        height: i64,
    ) -> Option<(i64, i64, i64, i64)> {
        let (x0, y0, x1, y1) = self.owners[owner].bounds();
        let px0 = grid.column(x0).floor().max(0.0) as i64;
        let py0 = grid.row(y0).floor().max(0.0) as i64;
        let px1 = (grid.column(x1).ceil() as i64).min(width);
        let py1 = (grid.row(y1).ceil() as i64).min(height);
        (px1 > px0 && py1 > py0).then_some((px0, py0, px1, py1))
    }
}
