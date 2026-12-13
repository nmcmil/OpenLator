// SPDX-License-Identifier: BSD-3-Clause
//! What the touch layer draws and hit-tests on top of the render: LCD rects,
//! touch areas (derived from part fields, as the prototype sizes its `hit`
//! elements) and crisp prints. All in design points.
use crate::catalog::Resolved;
use crate::model::*;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HitKind {
    /// A round button: an ellipse the size of the touch box.
    Round,
    /// A key: a rounded rectangle, possibly rotated.
    Key,
    /// The D-pad, disc or a stick: a radial pad with a dead zone.
    Pad,
    /// A part nothing presses (panel, hinge, speaker, brand): the editor can still pick it.
    Inert,
}
#[derive(Clone, Debug, PartialEq)]
pub struct Hit {
    pub id: String,
    pub kind: HitKind,
    pub x: f64,
    pub y: f64,
    pub w: f64,
    pub h: f64,
    pub rotation: f64,
    pub radius: f64,
    /// A stick's gate radius (design points); 0 for everything else.
    pub gate: f64,
}
#[derive(Clone, Debug, PartialEq)]
pub struct Lcd {
    pub screen: u32,
    pub x: f64,
    pub y: f64,
    pub w: f64,
    pub h: f64,
    pub led: Option<(f64, f64)>,
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PrintKind {
    Text,
    /// OPENLATOR plus the model word, laid out as two runs.
    Brand,
    /// Letters on a key, with a deboss shadow.
    OnKey,
    /// A shape glyph on a key (△ □ ○ ✕), set in a symbol face.
    Glyph,
    /// Vertical text reading upward (the LED label).
    Vertical,
}
#[derive(Clone, Debug, PartialEq)]
pub struct Print {
    pub kind: PrintKind,
    pub text: String,
    pub detail: String,
    pub x: f64,
    pub y: f64,
    /// 0 anchors the left edge at x, 0.5 the centre, 1 the right edge.
    pub anchor: f64,
    pub rotation: f64,
    pub size: f64,
    pub weight: u32,
    pub italic: bool,
    pub tracking: f64,
    pub color: [u8; 3],
}
#[derive(Clone, Debug, PartialEq)]
pub struct Overlay {
    pub frame: [f64; 2],
    pub lcds: Vec<Lcd>,
    pub hits: Vec<Hit>,
    pub prints: Vec<Print>,
    pub dots: bool,
    pub home_light: bool,
    pub dead_zone: f64,
    pub diagonal: f64,
    pub font: String,
    pub model: ModelStyle,
    pub led_diameter: f64,
}

fn color(text: Option<&str>, fallback: &str) -> [u8; 3] {
    text.and_then(parse_color)
        .or_else(|| parse_color(fallback))
        .unwrap_or([0, 0, 0])
}
fn truthy(value: &Option<serde_json::Value>) -> bool {
    match value {
        Some(serde_json::Value::Bool(b)) => *b,
        Some(serde_json::Value::Number(n)) => n.as_f64().is_some_and(|v| v != 0.0),
        Some(serde_json::Value::Null) | None => false,
        Some(_) => true,
    }
}

pub fn overlay(resolved: &Resolved, orientation: Orientation) -> Overlay {
    let skin = &resolved.skin;
    let theme = &resolved.theme;
    let print = &theme.print;
    let touch = &theme.touch;
    let layout = skin.layout(orientation);
    let scale = skin.lcd_scale(orientation);
    let (lw, lh) = (
        f64::from(skin.screen.width) * scale,
        f64::from(skin.screen.height) * scale,
    );
    let mut lcds = Vec::new();
    let mut prints = Vec::new();
    for b in &layout.screens {
        let led = b.led.map(|led| (b.x + led.x, b.y + led.y));
        let (w, h) = b.res.map_or((lw, lh), |r| (r[0] * r[2], r[1] * r[2]));
        lcds.push(Lcd {
            screen: b.screen,
            x: b.x + b.lcd.x,
            y: b.y + b.lcd.y,
            w,
            h,
            led,
        });
        if let Some((x, y)) = led {
            // The prototype's vertical label box starts 10 pt under the LED.
            prints.push(Print {
                kind: PrintKind::Vertical,
                text: print.led.label.clone(),
                detail: String::new(),
                x: x - 4.0,
                y: y + 10.0,
                anchor: 0.0,
                rotation: -90.0,
                size: print.led.size,
                weight: print.led.weight,
                italic: false,
                tracking: print.led.tracking,
                color: color(Some(&print.led.ink), "#9a9ca4"),
            });
        }
    }
    let ink = skin.print.as_str();
    let text =
        |kind, text: &str, x, y, anchor, rotation, style: (f64, u32, bool, f64), rgb| Print {
            kind,
            text: text.to_owned(),
            detail: String::new(),
            x,
            y,
            anchor,
            rotation,
            size: style.0,
            weight: style.1,
            italic: style.2,
            tracking: style.3,
            color: rgb,
        };
    let onkey_style = |small: bool| {
        (
            if small {
                print.onkey.small_size
            } else {
                print.onkey.size
            },
            print.onkey.weight,
            false,
            0.0,
        )
    };
    let letter_style = (
        print.letter.size,
        print.letter.weight,
        print.letter.italic,
        print.letter.tracking,
    );
    let label_style = (
        print.label.size,
        print.label.weight,
        false,
        print.label.tracking,
    );
    let mut hits = Vec::new();
    for id in layout.stacking() {
        let part = &layout.parts[id];
        match part {
            Part::Brand {
                x,
                y,
                align,
                ink: part_ink,
                ..
            } => {
                let anchor = match align.as_str() {
                    "left" => 0.0,
                    "right" => 1.0,
                    _ => 0.5,
                };
                // An estimate of the printed width, for picking it in the editor.
                let width = print.brand.size * 0.68 * 9.0
                    + print.brand.model.gap
                    + print.brand.model.size * 0.9 * skin.wordmark.chars().count() as f64;
                hits.push(Hit {
                    id: id.into(),
                    kind: HitKind::Inert,
                    x: x + (0.5 - anchor) * width,
                    y: *y,
                    w: width,
                    h: print.brand.size * 1.4,
                    rotation: 0.0,
                    radius: 3.0,
                    gate: 0.0,
                });
                prints.push(Print {
                    kind: PrintKind::Brand,
                    text: "OPENLATOR".into(),
                    detail: skin.wordmark.clone(),
                    x: *x,
                    y: *y,
                    anchor,
                    rotation: 0.0,
                    size: print.brand.size,
                    weight: print.brand.weight,
                    italic: print.brand.italic,
                    tracking: print.brand.tracking,
                    color: color(part_ink.as_deref(), ink),
                });
            }
            Part::Stick { x, y, radius, .. } => {
                let size = radius * 2.0 + touch.stick_pad;
                hits.push(Hit {
                    id: id.into(),
                    kind: HitKind::Pad,
                    x: *x,
                    y: *y,
                    w: size,
                    h: size,
                    rotation: 0.0,
                    radius: size / 2.0,
                    gate: *radius,
                });
            }
            Part::Dpad { x, y, s, .. } | Part::Disc { x, y, s, .. } => {
                let size = s + touch.dpad_pad;
                hits.push(Hit {
                    id: id.into(),
                    kind: HitKind::Pad,
                    x: *x,
                    y: *y,
                    w: size,
                    h: size,
                    rotation: 0.0,
                    radius: size / 2.0,
                    gate: 0.0,
                });
            }
            Part::Btn {
                x,
                y,
                s,
                dome,
                onkey,
                key_ink,
                onkey_small,
                glyph,
                letter,
                letter_at,
                sq,
                ink: part_ink,
                ..
            } => {
                let size = s + touch.button_pad;
                hits.push(Hit {
                    id: id.into(),
                    kind: HitKind::Round,
                    x: *x,
                    y: *y,
                    w: size,
                    h: size,
                    rotation: 0.0,
                    radius: size / 2.0,
                    gate: 0.0,
                });
                if let Some(label) = onkey {
                    let lift = if *dome > 0.0 { -1.0 } else { 0.0 };
                    let (kind, style) = if truthy(glyph) {
                        (
                            PrintKind::Glyph,
                            (print.glyph.size, print.glyph.weight, false, 0.0),
                        )
                    } else {
                        (PrintKind::OnKey, onkey_style(truthy(onkey_small)))
                    };
                    prints.push(text(
                        kind,
                        label,
                        *x,
                        y + lift,
                        0.5,
                        0.0,
                        style,
                        color(key_ink.as_deref(), ink),
                    ));
                }
                if let Some(letter) = letter {
                    let (lx, ly) = match letter_at.as_deref() {
                        Some("sqright") => (x + sq / 2.0 - 4.0, y + sq / 2.0 + 12.0),
                        Some("belowright") => (x + s * 0.5 - 1.0, y + s * 0.5 + 20.0),
                        Some("under") => (*x, y + s * 0.5 + 16.0),
                        _ => (x + s * 0.44, y + s * 0.66),
                    };
                    prints.push(text(
                        PrintKind::Text,
                        letter,
                        lx,
                        ly,
                        0.5,
                        0.0,
                        letter_style,
                        color(part_ink.as_deref(), ink),
                    ));
                }
            }
            Part::Key {
                x,
                y,
                w,
                h,
                r,
                onkey,
                key_ink,
                onkey_small,
                label,
                label_at,
                ink: part_ink,
                ..
            } => {
                let (hw, hh) = (
                    (w + touch.key_pad_x).max(touch.key_min),
                    (h + touch.key_pad_y).max(touch.key_min),
                );
                hits.push(Hit {
                    id: id.into(),
                    kind: HitKind::Key,
                    x: *x,
                    y: *y,
                    w: hw,
                    h: hh,
                    rotation: *r,
                    radius: touch.key_radius,
                    gate: 0.0,
                });
                if let Some(label) = onkey {
                    prints.push(text(
                        PrintKind::OnKey,
                        label,
                        *x,
                        *y,
                        0.5,
                        0.0,
                        onkey_style(truthy(onkey_small)),
                        color(key_ink.as_deref(), &print.onkey.ink),
                    ));
                }
                if let Some(label) = label {
                    let rgb = color(part_ink.as_deref(), ink);
                    let offset = print.label.offset;
                    let entry = match label_at.as_deref() {
                        Some("left") => text(
                            PrintKind::Text,
                            label,
                            x - w / 2.0 - offset,
                            *y,
                            1.0,
                            0.0,
                            label_style,
                            rgb,
                        ),
                        Some("right") => text(
                            PrintKind::Text,
                            label,
                            x + w / 2.0 + offset,
                            *y,
                            0.0,
                            0.0,
                            label_style,
                            rgb,
                        ),
                        Some("above") => text(
                            PrintKind::Text,
                            label,
                            *x,
                            y - print.label.above,
                            0.5,
                            0.0,
                            label_style,
                            rgb,
                        ),
                        _ => {
                            let a = r.to_radians();
                            let off = h / 2.0 + print.label.below;
                            text(
                                PrintKind::Text,
                                label,
                                x - a.sin() * off,
                                y + a.cos() * off,
                                0.5,
                                *r,
                                label_style,
                                rgb,
                            )
                        }
                    };
                    prints.push(entry);
                }
            }
            Part::Panel {
                shape,
                x,
                y,
                w,
                h,
                radius,
                rad,
                r,
                ..
            } => {
                let hit = if shape == "circle" {
                    Hit {
                        id: id.into(),
                        kind: HitKind::Inert,
                        x: *x,
                        y: *y,
                        w: radius * 2.0,
                        h: radius * 2.0,
                        rotation: 0.0,
                        radius: *radius,
                        gate: 0.0,
                    }
                } else {
                    Hit {
                        id: id.into(),
                        kind: HitKind::Inert,
                        x: x + w / 2.0,
                        y: y + h / 2.0,
                        w: *w,
                        h: *h,
                        rotation: *r,
                        radius: *rad,
                        gate: 0.0,
                    }
                };
                hits.insert(0, hit);
            }
            Part::Hinge { x, y, w, h, .. } => {
                hits.push(Hit {
                    id: id.into(),
                    kind: HitKind::Inert,
                    x: x + w / 2.0,
                    y: y + h / 2.0,
                    w: *w,
                    h: *h,
                    rotation: 0.0,
                    radius: 2.0,
                    gate: 0.0,
                });
            }
            Part::Speaker { x, y, r, n, .. } => {
                let n = n.filter(|n| *n > 0).unwrap_or(theme.profiles.speaker.count);
                let size = f64::from(n.saturating_sub(1)) * theme.profiles.speaker.pitch
                    + 2.0 * theme.profiles.speaker.hole_radius
                    + 4.0;
                hits.push(Hit {
                    id: id.into(),
                    kind: HitKind::Inert,
                    x: *x,
                    y: *y,
                    w: size,
                    h: size,
                    rotation: *r,
                    radius: 4.0,
                    gate: 0.0,
                });
            }
        }
    }
    Overlay {
        frame: layout.frame,
        lcds,
        hits,
        prints,
        dots: skin.screen.lcd_dots,
        home_light: skin.home_indicator.as_deref() == Some("light"),
        dead_zone: touch.dead_zone,
        diagonal: touch.diagonal,
        font: print.font.clone(),
        model: print.brand.model.clone(),
        led_diameter: print.led.diameter,
    }
}

/// A proportional stick's half-axes [up, down, left, right] in 0..=1 for a
/// finger at (x, y) in the gate (-1..1 each way, clamped to the unit circle):
/// a radial dead zone, then a smoothstep curve so small moves stay fine and the
/// rim reaches full travel.
pub fn stick_axes(x: f64, y: f64, dead_zone: f64) -> [f64; 4] {
    let r = x.hypot(y);
    if !r.is_finite() || r <= dead_zone || dead_zone >= 1.0 {
        return [0.0; 4];
    }
    let t = ((r.min(1.0) - dead_zone) / (1.0 - dead_zone)).clamp(0.0, 1.0);
    let m = t * t * (3.0 - 2.0 * t);
    let (ux, uy) = (x / r * m, y / r * m);
    [(-uy).max(0.0), uy.max(0.0), (-ux).max(0.0), ux.max(0.0)]
}

/// Which pad directions a touch at (x, y) presses: the prototype's radial pad
/// (dead zone, and a diagonal only when the minor axis is at least
/// 1/diagonal of the major). Returns (dx, dy) in -1..=1.
pub fn pad_direction(hit: &Hit, x: f64, y: f64, dead_zone: f64, diagonal: f64) -> (i8, i8) {
    let dx = (x - hit.x) / (hit.w / 2.0);
    let dy = (y - hit.y) / (hit.h / 2.0);
    let mut h = if dx < -dead_zone {
        -1
    } else if dx > dead_zone {
        1
    } else {
        0
    };
    let mut v = if dy < -dead_zone {
        -1
    } else if dy > dead_zone {
        1
    } else {
        0
    };
    if dx.abs() > dy.abs() * diagonal {
        v = 0;
    }
    if dy.abs() > dx.abs() * diagonal {
        h = 0;
    }
    (h, v)
}
