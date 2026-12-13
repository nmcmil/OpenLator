// SPDX-License-Identifier: BSD-3-Clause
//! CSS custom-property tokens: `--material-<name>-color|finish`,
//! `--print-color` and `--profile-<type>-<field-in-kebab-case>`. Parsing is
//! deliberately minimal: custom properties only; anything else is ignored.
use crate::catalog::Resolved;
use serde_json::{Map, Value, json};

pub fn kebab(name: &str) -> String {
    let mut out = String::new();
    for c in name.chars() {
        if c.is_ascii_uppercase() {
            out.push('-');
            out.push(c.to_ascii_lowercase());
        } else {
            out.push(c);
        }
    }
    out
}
pub fn camel(name: &str) -> String {
    let mut out = String::new();
    let mut up = false;
    for c in name.chars() {
        if c == '-' {
            up = true;
        } else if up {
            out.push(c.to_ascii_uppercase());
            up = false;
        } else {
            out.push(c);
        }
    }
    out
}
fn number(value: &Value) -> Option<String> {
    let n = value.as_f64()?;
    Some(if n.fract() == 0.0 && n.abs() < 1e15 {
        format!("{}", n as i64)
    } else {
        format!("{n}")
    })
}

/// The skin's materials, print colour and every theme profile number.
pub fn export(resolved: &Resolved) -> String {
    let mut lines = vec![":root {".to_owned()];
    for (name, material) in &resolved.skin.materials {
        lines.push(format!(
            "  --material-{name}-color: {};  --material-{name}-finish: {};",
            material.color, material.finish
        ));
    }
    lines.push(format!("  --print-color: {};", resolved.skin.print));
    let profiles = serde_json::to_value(&resolved.theme.profiles).expect("profiles");
    for (kind, fields) in profiles.as_object().into_iter().flatten() {
        for (field, value) in fields.as_object().into_iter().flatten() {
            if let Some(text) = number(value) {
                lines.push(format!("  --profile-{kind}-{}: {text};", kebab(field)));
            }
        }
    }
    lines.push("}".into());
    lines.join("\n") + "\n"
}

/// Custom properties in source order; comments are skipped.
pub fn properties(css: &str) -> Vec<(String, String)> {
    let mut text = String::new();
    let mut rest = css;
    while let Some(start) = rest.find("/*") {
        text.push_str(&rest[..start]);
        rest = rest[start + 2..]
            .find("*/")
            .map_or("", |end| &rest[start + 2 + end + 2..]);
    }
    text.push_str(rest);
    let mut found = Vec::new();
    for declaration in text.split([';', '{', '}']) {
        let Some((name, value)) = declaration.split_once(':') else {
            continue;
        };
        let name = name.trim();
        if let Some(name) = name.strip_prefix("--") {
            let value = value.trim();
            if !name.is_empty() && !value.is_empty() {
                found.push((name.to_ascii_lowercase(), value.to_owned()));
            }
        }
    }
    found
}

/// A merge patch for a skin (materials, print, `theme.profiles`). Unknown
/// properties, unknown profile fields and values of the wrong kind are ignored.
/// Returns the patch and how many tokens it applied.
pub fn import(css: &str, resolved: &Resolved) -> (Value, usize) {
    let profiles = serde_json::to_value(&resolved.theme.profiles).expect("profiles");
    let finishes = &resolved.theme.finishes;
    let mut materials = Map::new();
    let mut profile_patch = Map::new();
    let mut print = None;
    let mut count = 0;
    for (name, value) in properties(css) {
        if name == "print-color" {
            if crate::model::parse_color(&value).is_some() {
                print = Some(value);
                count += 1;
            }
        } else if let Some(rest) = name.strip_prefix("material-") {
            let (material, field) = if let Some(m) = rest.strip_suffix("-color") {
                (m, "color")
            } else if let Some(m) = rest.strip_suffix("-finish") {
                (m, "finish")
            } else {
                continue;
            };
            let valid = match field {
                "color" => crate::model::parse_color(&value).is_some(),
                _ => finishes.contains_key(&value),
            };
            if valid && !material.is_empty() {
                let entry = materials
                    .entry(material.to_owned())
                    .or_insert_with(|| json!({}));
                entry[field] = Value::String(value);
                count += 1;
            }
        } else if let Some(rest) = name.strip_prefix("profile-") {
            let Some((kind, field)) = rest.split_once('-') else {
                continue;
            };
            let field = camel(field);
            let Some(current) = profiles.get(kind).and_then(|p| p.get(&field)) else {
                continue;
            };
            let Ok(parsed) = value.parse::<f64>() else {
                continue;
            };
            if !parsed.is_finite() {
                continue;
            }
            let value = if current.is_u64() {
                json!(parsed.max(0.0).round() as u64)
            } else {
                json!(parsed)
            };
            profile_patch
                .entry(kind.to_owned())
                .or_insert_with(|| json!({}))[&field] = value;
            count += 1;
        }
    }
    let mut patch = Map::new();
    if !materials.is_empty() {
        // A colour for a material the skin lacks needs a finish to be valid; borrow the shell's.
        for (name, entry) in materials.iter_mut() {
            if !resolved.skin.materials.contains_key(name) {
                let shell = &resolved.skin.materials["shell"];
                if entry.get("color").is_none() {
                    entry["color"] = Value::String(shell.color.clone());
                }
                if entry.get("finish").is_none() {
                    entry["finish"] = Value::String(shell.finish.clone());
                }
            }
        }
        patch.insert("materials".into(), Value::Object(materials));
    }
    if let Some(print) = print {
        patch.insert("print".into(), Value::String(print));
    }
    if !profile_patch.is_empty() {
        patch.insert("theme".into(), json!({ "profiles": profile_patch }));
    }
    (Value::Object(patch), count)
}

/// The same tokens as a theme patch (profiles only): restyles every skin.
pub fn import_theme(css: &str, resolved: &Resolved) -> (Value, usize) {
    let (patch, _) = import(css, resolved);
    let profiles = patch.get("theme").cloned().unwrap_or_else(|| json!({}));
    let count = profiles
        .get("profiles")
        .and_then(Value::as_object)
        .map_or(0, |p| {
            p.values().filter_map(Value::as_object).map(Map::len).sum()
        });
    (profiles, count)
}
