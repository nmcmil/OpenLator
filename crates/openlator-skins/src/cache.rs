// SPDX-License-Identifier: BSD-3-Clause
//! Renders a resolved skin once per (orientation, pixel size, scale) with its
//! pressed states, and keeps the result in memory and on disk. The disk key is
//! the resolved document's hash, so any theme, skin or override change misses.
use crate::catalog::{Resolved, Result};
use crate::model::Orientation;
use crate::render::{Grid, Image, Scene, State};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Instant;

#[derive(Clone, Debug, PartialEq)]
pub struct Pressed {
    pub id: String,
    pub state: State,
    pub image: Image,
}
#[derive(Clone, Debug, PartialEq)]
pub struct Rendering {
    pub orientation: Orientation,
    pub width: usize,
    pub height: usize,
    pub grid: Grid,
    pub base: Image,
    pub pressed: Vec<Pressed>,
    /// Wall time of the base render and of base plus pressed states (0 when cached).
    pub base_ms: f64,
    pub total_ms: f64,
    pub from_disk: bool,
    /// The pressed states are rendered too (a base-only render leaves them out).
    pub complete: bool,
}

/// Uniform fit of the design frame to a window, centred.
pub fn fit(frame: [f64; 2], width: usize, height: usize, device_scale: f64) -> Grid {
    let (lw, lh) = (width as f64 / device_scale, height as f64 / device_scale);
    let s = (lw / frame[0]).min(lh / frame[1]);
    let density = s * device_scale;
    Grid {
        density,
        origin_x: (width as f64 - frame[0] * density) / 2.0,
        origin_y: (height as f64 - frame[1] * density) / 2.0,
    }
}

pub struct Renderer {
    resolved: Resolved,
    portrait: Scene,
    landscape: Scene,
    disk: Option<PathBuf>,
    memory: Mutex<Vec<(String, Arc<Rendering>)>>,
    /// An editor change: the previous renderer and the design boxes that changed.
    seed: Option<(Arc<Renderer>, Vec<Dirty>)>,
}

const MEMORY_ENTRIES: usize = 4;
const DISK_ENTRIES: usize = 32;
const MAGIC: &[u8; 4] = b"OLR1";
/// A design-space box an edit changed, per orientation.
pub type Dirty = (Orientation, [f64; 4]);

impl Renderer {
    pub fn new(resolved: Resolved, disk: Option<&Path>) -> Result<Renderer> {
        let portrait = Scene::new(&resolved, Orientation::Portrait)?;
        let landscape = Scene::new(&resolved, Orientation::Landscape)?;
        Ok(Renderer {
            resolved,
            portrait,
            landscape,
            disk: disk.map(Path::to_owned),
            memory: Mutex::new(Vec::new()),
            seed: None,
        })
    }
    /// A renderer for an edited skin that re-renders only the windows the edit
    /// touched, reusing `previous`'s renders of the same size for the rest.
    pub fn seeded(
        resolved: Resolved,
        disk: Option<&Path>,
        previous: Arc<Renderer>,
        dirty: Vec<Dirty>,
    ) -> Result<Renderer> {
        let mut renderer = Renderer::new(resolved, disk)?;
        renderer.seed = Some((previous, dirty));
        Ok(renderer)
    }
    fn cached(
        &self,
        orientation: Orientation,
        width: usize,
        height: usize,
        device_scale: f64,
    ) -> Option<Arc<Rendering>> {
        let suffix = format!(
            "-{}-{width}x{height}@{}",
            orientation.name(),
            (device_scale * 100.0).round() as u32
        );
        let memory = self.memory.lock().unwrap_or_else(|e| e.into_inner());
        memory
            .iter()
            .rev()
            .find(|(n, _)| n.ends_with(&suffix))
            .map(|(_, r)| r.clone())
    }
    /// The design-space reach of one changed box: blur, shadows and normals.
    fn reach(&self) -> f64 {
        let l = &self.resolved.theme.light;
        l.ao.radius_pt * f64::from(l.ao.passes) + l.shadow.step_pt * f64::from(l.shadow.steps) + 2.0
    }
    fn splice(
        &self,
        orientation: Orientation,
        previous: &Rendering,
        dirty: &[[f64; 4]],
        device_scale: f64,
    ) -> Rendering {
        let started = Instant::now();
        let scene = self.scene(orientation);
        let grid = fit(scene.frame(), previous.width, previous.height, device_scale);
        let mut base = previous.base.clone();
        let reach = self.reach();
        let (w, h) = (previous.width as i64, previous.height as i64);
        let mut boxes = Vec::new();
        for b in dirty {
            let x0 = (grid.column(b[0] - reach).floor() as i64).clamp(0, w);
            let y0 = (grid.row(b[1] - reach).floor() as i64).clamp(0, h);
            let x1 = (grid.column(b[2] + reach).ceil() as i64).clamp(0, w);
            let y1 = (grid.row(b[3] + reach).ceil() as i64).clamp(0, h);
            if x1 <= x0 || y1 <= y0 {
                continue;
            }
            let image = scene.render(grid, x0, y0, x1, y1, &[]);
            for j in 0..image.height {
                let row = (y0 as usize + j) * previous.width + x0 as usize;
                base.rgba[row * 4..(row + image.width) * 4]
                    .copy_from_slice(&image.rgba[j * image.width * 4..(j + 1) * image.width * 4]);
            }
            boxes.push((x0, y0, x1, y1));
        }
        let base_ms = started.elapsed().as_secs_f64() * 1000.0;
        let overlaps = |a: (i64, i64, i64, i64)| {
            boxes
                .iter()
                .any(|b| a.0 < b.2 && b.0 < a.2 && a.1 < b.3 && b.1 < a.3)
        };
        let mut pressed = Vec::new();
        for (index, owner) in scene.owners.iter().enumerate() {
            let Some(area) = scene.owner_pixels(grid, index, w, h) else {
                continue;
            };
            for state in &owner.states {
                let old = previous
                    .pressed
                    .iter()
                    .find(|p| p.id == owner.id && p.state == *state);
                let reuse = old.filter(|p| {
                    !overlaps(area)
                        && (
                            p.image.x,
                            p.image.y,
                            p.image.width as i64,
                            p.image.height as i64,
                        ) == (area.0, area.1, area.2 - area.0, area.3 - area.1)
                });
                let image = match reuse {
                    Some(p) => p.image.clone(),
                    None => scene.render(grid, area.0, area.1, area.2, area.3, &[(index, *state)]),
                };
                pressed.push(Pressed {
                    id: owner.id.clone(),
                    state: *state,
                    image,
                });
            }
        }
        let total_ms = started.elapsed().as_secs_f64() * 1000.0;
        Rendering {
            orientation,
            width: previous.width,
            height: previous.height,
            grid,
            base,
            pressed,
            base_ms,
            total_ms,
            from_disk: false,
            complete: true,
        }
    }
    pub fn resolved(&self) -> &Resolved {
        &self.resolved
    }
    pub fn scene(&self, orientation: Orientation) -> &Scene {
        match orientation {
            Orientation::Portrait => &self.portrait,
            Orientation::Landscape => &self.landscape,
        }
    }
    fn name(
        &self,
        orientation: Orientation,
        width: usize,
        height: usize,
        device_scale: f64,
    ) -> String {
        format!(
            "{}-{}-{width}x{height}@{}",
            self.resolved.key,
            orientation.name(),
            (device_scale * 100.0).round() as u32
        )
    }
    /// The cached rendering, or a fresh one (also written to the disk cache).
    /// The cached rendering, or a fresh one. With `pressed` false the base comes
    /// back as soon as it is drawn (the UI shows it at once) and the pressed states
    /// follow from a second call; complete renders are kept on disk too.
    pub fn render(
        &self,
        orientation: Orientation,
        width: usize,
        height: usize,
        device_scale: f64,
        pressed: bool,
    ) -> Arc<Rendering> {
        let name = self.name(orientation, width, height, device_scale);
        let cached = self
            .memory
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .iter()
            .find(|(n, _)| *n == name)
            .map(|(_, r)| r.clone());
        if let Some(found) = &cached {
            if found.complete || !pressed {
                return found.clone();
            }
        }
        let seeded = self.seed.as_ref().and_then(|(previous, dirty)| {
            let boxes: Vec<[f64; 4]> = dirty
                .iter()
                .filter(|(o, _)| *o == orientation)
                .map(|(_, b)| *b)
                .collect();
            previous
                .cached(orientation, width, height, device_scale)
                .map(|old| self.splice(orientation, &old, &boxes, device_scale))
        });
        let rendering = Arc::new(match (seeded, cached) {
            (Some(spliced), _) => {
                self.store(&name, &spliced);
                spliced
            }
            (None, Some(base)) => {
                let full = self.add_pressed(&base, device_scale);
                self.store(&name, &full);
                full
            }
            (None, None) => match self.load(&name, orientation, width, height) {
                Some(found) => found,
                None => {
                    let fresh = self.render_now(orientation, width, height, device_scale, pressed);
                    if fresh.complete {
                        self.store(&name, &fresh);
                    }
                    fresh
                }
            },
        });
        let mut memory = self.memory.lock().unwrap_or_else(|e| e.into_inner());
        memory.retain(|(n, _)| *n != name);
        memory.push((name, rendering.clone()));
        if memory.len() > MEMORY_ENTRIES {
            memory.remove(0);
        }
        rendering
    }
    /// A base-only rendering with its pressed states added.
    fn add_pressed(&self, base: &Rendering, device_scale: f64) -> Rendering {
        let started = Instant::now();
        let scene = self.scene(base.orientation);
        let grid = fit(scene.frame(), base.width, base.height, device_scale);
        let mut list = Vec::new();
        for (index, owner) in scene.owners.iter().enumerate() {
            let Some((x0, y0, x1, y1)) =
                scene.owner_pixels(grid, index, base.width as i64, base.height as i64)
            else {
                continue;
            };
            for state in &owner.states {
                let image = scene.render(grid, x0, y0, x1, y1, &[(index, *state)]);
                list.push(Pressed {
                    id: owner.id.clone(),
                    state: *state,
                    image,
                });
            }
        }
        let mut full = base.clone();
        full.pressed = list;
        full.total_ms = base.base_ms + started.elapsed().as_secs_f64() * 1000.0;
        full.complete = true;
        full
    }
    /// Renders without any cache; `pressed` also pre-renders every pressed state.
    pub fn render_now(
        &self,
        orientation: Orientation,
        width: usize,
        height: usize,
        device_scale: f64,
        pressed: bool,
    ) -> Rendering {
        let scene = self.scene(orientation);
        let grid = fit(scene.frame(), width, height, device_scale);
        let started = Instant::now();
        let base = scene.render(grid, 0, 0, width as i64, height as i64, &[]);
        let base_ms = started.elapsed().as_secs_f64() * 1000.0;
        let mut list = Vec::new();
        if pressed {
            for (index, owner) in scene.owners.iter().enumerate() {
                let Some((x0, y0, x1, y1)) =
                    scene.owner_pixels(grid, index, width as i64, height as i64)
                else {
                    continue;
                };
                for state in &owner.states {
                    let image = scene.render(grid, x0, y0, x1, y1, &[(index, *state)]);
                    list.push(Pressed {
                        id: owner.id.clone(),
                        state: *state,
                        image,
                    });
                }
            }
        }
        let total_ms = started.elapsed().as_secs_f64() * 1000.0;
        Rendering {
            orientation,
            width,
            height,
            grid,
            base,
            pressed: list,
            base_ms,
            total_ms,
            from_disk: false,
            complete: pressed,
        }
    }

    fn load(
        &self,
        name: &str,
        orientation: Orientation,
        width: usize,
        height: usize,
    ) -> Option<Rendering> {
        let path = self.disk.as_ref()?.join(format!("{name}.olrender"));
        let mut file = std::fs::File::open(&path).ok()?;
        let mut bytes = Vec::new();
        file.read_to_end(&mut bytes).ok()?;
        let rendering = decode(&bytes, orientation, width, height);
        if rendering.is_none() {
            let _ = std::fs::remove_file(&path);
        } else {
            // Touch it so pruning keeps recently used renders.
            let _ = std::fs::File::options()
                .append(true)
                .open(&path)
                .and_then(|f| f.set_modified(std::time::SystemTime::now()));
        }
        rendering
    }
    fn store(&self, name: &str, rendering: &Rendering) {
        let Some(folder) = self.disk.as_ref() else {
            return;
        };
        if std::fs::create_dir_all(folder).is_err() {
            return;
        }
        let temporary = folder.join(format!(".{name}.{}.tmp", std::process::id()));
        let written = std::fs::File::create(&temporary)
            .and_then(|mut file| file.write_all(&encode(rendering)));
        if written.is_ok() {
            let _ = std::fs::rename(&temporary, folder.join(format!("{name}.olrender")));
        } else {
            let _ = std::fs::remove_file(&temporary);
        }
        prune(folder);
    }
}

fn prune(folder: &Path) {
    let Ok(entries) = std::fs::read_dir(folder) else {
        return;
    };
    let mut files: Vec<(std::time::SystemTime, PathBuf)> = entries
        .filter_map(|e| e.ok())
        .filter(|e| e.path().extension().is_some_and(|x| x == "olrender"))
        .filter_map(|e| Some((e.metadata().ok()?.modified().ok()?, e.path())))
        .collect();
    files.sort();
    while files.len() > DISK_ENTRIES {
        let _ = std::fs::remove_file(files.remove(0).1);
    }
}

fn put_image(out: &mut Vec<u8>, image: &Image) {
    for v in [image.x, image.y, image.width as i64, image.height as i64] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    out.extend_from_slice(&image.rgba);
}
fn encode(r: &Rendering) -> Vec<u8> {
    let mut out = Vec::with_capacity(r.base.rgba.len() + 1024);
    out.extend_from_slice(MAGIC);
    for v in [r.width as u64, r.height as u64, r.pressed.len() as u64] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    for v in [r.grid.density, r.grid.origin_x, r.grid.origin_y] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    put_image(&mut out, &r.base);
    for p in &r.pressed {
        out.extend_from_slice(&(p.id.len() as u64).to_le_bytes());
        out.extend_from_slice(p.id.as_bytes());
        out.extend_from_slice(&p.state.code().to_le_bytes());
        put_image(&mut out, &p.image);
    }
    out
}
struct Cursor<'a>(&'a [u8]);
impl Cursor<'_> {
    fn take(&mut self, n: usize) -> Option<&[u8]> {
        if self.0.len() < n {
            return None;
        }
        let (head, tail) = self.0.split_at(n);
        self.0 = tail;
        Some(head)
    }
    fn u64(&mut self) -> Option<u64> {
        Some(u64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
    fn i64(&mut self) -> Option<i64> {
        Some(i64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
    fn f64(&mut self) -> Option<f64> {
        Some(f64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
    fn u32(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
    fn image(&mut self) -> Option<Image> {
        let (x, y, w, h) = (self.i64()?, self.i64()?, self.i64()?, self.i64()?);
        let (w, h) = (usize::try_from(w).ok()?, usize::try_from(h).ok()?);
        let rgba = self.take(w.checked_mul(h)?.checked_mul(4)?)?.to_vec();
        Some(Image {
            x,
            y,
            width: w,
            height: h,
            rgba,
        })
    }
}
fn state_from(code: u32) -> Option<State> {
    match code {
        0 => Some(State::Down),
        1..=9 => {
            let c = code as i8 - 1;
            Some(State::Dir(c / 3 - 1, c % 3 - 1))
        }
        _ => None,
    }
}
fn decode(
    bytes: &[u8],
    orientation: Orientation,
    width: usize,
    height: usize,
) -> Option<Rendering> {
    let mut c = Cursor(bytes);
    if c.take(4)? != MAGIC {
        return None;
    }
    let (w, h, n) = (c.u64()? as usize, c.u64()? as usize, c.u64()? as usize);
    if w != width || h != height || n > 64 {
        return None;
    }
    let grid = Grid {
        density: c.f64()?,
        origin_x: c.f64()?,
        origin_y: c.f64()?,
    };
    let base = c.image()?;
    if base.width != w || base.height != h {
        return None;
    }
    let mut pressed = Vec::new();
    for _ in 0..n {
        let len = c.u64()? as usize;
        let id = String::from_utf8(c.take(len.min(256))?.to_vec()).ok()?;
        let state = state_from(c.u32()?)?;
        pressed.push(Pressed {
            id,
            state,
            image: c.image()?,
        });
    }
    c.0.is_empty().then_some(Rendering {
        orientation,
        width,
        height,
        grid,
        base,
        pressed,
        base_ms: 0.0,
        total_ms: 0.0,
        from_disk: true,
        complete: true,
    })
}
