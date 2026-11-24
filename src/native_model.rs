// SPDX-License-Identifier: BSD-3-Clause
//! Owned view models: no C pointer survives a setter call.
use super::{Ui, raw};
use crate::{Result, invalid};
use std::ffi::{CString, c_char};

#[derive(Default, Clone, Debug)]
pub struct SidebarRow {
    pub id: String,
    pub title: String,
    pub icon: Option<String>,
    pub count: u32,
}
#[derive(Default, Clone, Debug)]
pub struct GameRow {
    pub id: String,
    pub title: String,
    pub system: String,
    pub artwork: Option<String>,
    pub rating: u32,
    pub favorite: bool,
    pub last_played: Option<String>,
    pub last_played_timestamp: f64,
}
#[derive(Default, Clone, Debug)]
pub struct SaveRow {
    pub id: String,
    pub name: String,
    pub timestamp: String,
}
#[derive(Default, Clone, Debug)]
pub struct ScreenshotRow {
    pub id: String,
    pub path: String,
    pub title: String,
    pub description: String,
}
#[derive(Default, Clone, Debug)]
pub struct SavedSessionRow {
    pub id: String,
    pub title: String,
    pub description: String,
    pub preview: Option<String>,
}
#[derive(Default, Clone, Debug)]
pub struct CoreRow {
    pub id: String,
    pub name: String,
    pub version: String,
    pub systems: String,
}
#[derive(Default, Clone, Debug)]
pub struct BiosRow {
    pub id: String,
    pub description: String,
    pub system: String,
    pub filename: String,
    pub status: String,
    pub installed: bool,
}
#[derive(Default, Clone, Debug)]
pub struct DeviceRow {
    pub id: String,
    pub name: String,
    pub kind: i32,
    pub player: u32,
    /// Shown above the device's buttons; empty for none.
    pub detail: String,
}
#[derive(Default, Clone, Debug)]
pub struct ControlRow {
    pub system: String,
    pub system_name: String,
    pub control: String,
    pub label: String,
    pub image: Option<String>,
    pub device: String,
    pub device_kind: i32,
    pub binding_label: String,
    pub default_label: String,
    pub player_count: u32,
    pub player: u32,
    pub key: u32,
    pub default_key: u32,
    pub x: f64,
    pub y: f64,
}
#[derive(Default)]
struct Arena(Vec<CString>);
impl Arena {
    fn text(&mut self, value: &str) -> Result<*const c_char> {
        self.0.push(CString::new(value)?);
        Ok(self.0.last().unwrap().as_ptr())
    }
    fn optional(&mut self, value: &Option<String>) -> Result<*const c_char> {
        value
            .as_deref()
            .map(|s| self.text(s))
            .transpose()
            .map(|p| p.unwrap_or(std::ptr::null()))
    }
}
fn accepted(result: i32) -> Result<()> {
    if result == 0 {
        Err(invalid("Native view model update failed."))
    } else {
        Ok(())
    }
}
impl Ui {
    pub fn set_systems(&self, rows: &[SidebarRow]) -> Result<()> {
        self.set_sidebar(rows, true)
    }
    pub fn set_collections(&self, rows: &[SidebarRow]) -> Result<()> {
        self.set_sidebar(rows, false)
    }
    fn set_sidebar(&self, rows: &[SidebarRow], systems: bool) -> Result<()> {
        let mut arena = Arena::default();
        let values: Vec<raw::OELinuxUISidebarItem> = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUISidebarItem {
                    identifier: arena.text(&r.id)?,
                    name: arena.text(&r.title)?,
                    icon_name: arena.optional(&r.icon)?,
                    game_count: r.count,
                })
            })
            .collect::<Result<_>>()?;
        // SAFETY: facade setters deep-copy every string, owner is GTK-confined.
        accepted(unsafe {
            if systems {
                raw::oe_linux_ui_set_systems(self.pointer.as_ptr(), values.as_ptr(), values.len())
            } else {
                raw::oe_linux_ui_set_collections(
                    self.pointer.as_ptr(),
                    values.as_ptr(),
                    values.len(),
                )
            }
        })
    }
    pub fn set_games(&self, rows: &[GameRow]) -> Result<()> {
        self.update_games(rows, None)
    }
    pub fn append_games(&self, rows: &[GameRow], expected_count: usize) -> Result<()> {
        self.update_games(rows, Some(expected_count))
    }
    pub fn set_paging(&self, total: u64, more: bool) {
        // SAFETY: live UI-thread owner; callback delivery always defers.
        unsafe { raw::oe_linux_ui_set_paging(self.pointer.as_ptr(), total, i32::from(more)) };
    }
    pub fn set_sort(&self, mode: u32) {
        // SAFETY: live UI-thread owner; C validates mode and updates action state.
        unsafe { raw::oe_linux_ui_set_sort(self.pointer.as_ptr(), mode) };
    }
    fn update_games(&self, rows: &[GameRow], expected_count: Option<usize>) -> Result<()> {
        let mut arena = Arena::default();
        let values: Vec<raw::OELinuxUIGame> = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUIGame {
                    identifier: arena.text(&r.id)?,
                    title: arena.text(&r.title)?,
                    system_name: arena.text(&r.system)?,
                    artwork_path: arena.optional(&r.artwork)?,
                    rating: r.rating.min(5),
                    favorite: i32::from(r.favorite),
                    last_played: arena.optional(&r.last_played)?,
                    last_played_timestamp: r.last_played_timestamp,
                })
            })
            .collect::<Result<_>>()?;
        // SAFETY: all model strings and the array live through the copying setter.
        accepted(unsafe {
            if let Some(expected) = expected_count {
                raw::oe_linux_ui_append_games(
                    self.pointer.as_ptr(),
                    values.as_ptr(),
                    values.len(),
                    expected,
                )
            } else {
                raw::oe_linux_ui_set_games(self.pointer.as_ptr(), values.as_ptr(), values.len())
            }
        })
    }
    pub fn set_saved_sessions(
        &self,
        rows: &[SavedSessionRow],
        offset: u64,
        total: u64,
    ) -> Result<()> {
        let mut arena = Arena::default();
        let values = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUISavedSession {
                    identifier: arena.text(&r.id)?,
                    title: arena.text(&r.title)?,
                    description: arena.text(&r.description)?,
                    preview_path: arena.optional(&r.preview)?,
                })
            })
            .collect::<Result<Vec<_>>>()?;
        // SAFETY: the page and arena outlive this synchronous copying setter.
        accepted(unsafe {
            raw::oe_linux_ui_set_saved_sessions(
                self.pointer.as_ptr(),
                values.as_ptr(),
                values.len(),
                offset,
                total,
            )
        })
    }
    pub fn set_screenshots(&self, rows: &[ScreenshotRow], offset: u64, total: u64) -> Result<()> {
        let mut arena = Arena::default();
        let values = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUIScreenshot {
                    identifier: arena.text(&r.id)?,
                    path: arena.text(&r.path)?,
                    title: arena.text(&r.title)?,
                    description: arena.text(&r.description)?,
                })
            })
            .collect::<Result<Vec<_>>>()?;
        // SAFETY: the page and arena outlive this synchronous copying setter.
        accepted(unsafe {
            raw::oe_linux_ui_set_screenshots(
                self.pointer.as_ptr(),
                values.as_ptr(),
                values.len(),
                offset,
                total,
            )
        })
    }
    /// Diagnostics: how many screenshots the Screenshots view shows.
    pub fn screenshot_count(&self) -> u64 {
        // SAFETY: GTK-owner query of the live facade.
        unsafe { raw::oe_linux_ui_screenshot_count(self.pointer.as_ptr()) }
    }
    pub fn set_save_states(&self, rows: &[SaveRow]) -> Result<()> {
        let mut arena = Arena::default();
        let values: Vec<raw::OELinuxUISaveState> = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUISaveState {
                    identifier: arena.text(&r.id)?,
                    name: arena.text(&r.name)?,
                    timestamp: arena.text(&r.timestamp)?,
                })
            })
            .collect::<Result<_>>()?;
        // SAFETY: array and arena outlive the synchronous copying setter.
        accepted(unsafe {
            raw::oe_linux_ui_set_save_states(self.pointer.as_ptr(), values.as_ptr(), values.len())
        })
    }
    pub fn set_cores(&self, rows: &[CoreRow]) -> Result<()> {
        let mut arena = Arena::default();
        let values: Vec<raw::OELinuxUICore> = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUICore {
                    identifier: arena.text(&r.id)?,
                    name: arena.text(&r.name)?,
                    version: arena.text(&r.version)?,
                    systems: arena.text(&r.systems)?,
                })
            })
            .collect::<Result<_>>()?;
        // SAFETY: array and arena outlive the synchronous copying setter.
        accepted(unsafe {
            raw::oe_linux_ui_set_cores(self.pointer.as_ptr(), values.as_ptr(), values.len())
        })
    }
    pub fn set_bios(&self, rows: &[BiosRow]) -> Result<()> {
        let mut arena = Arena::default();
        let values: Vec<raw::OELinuxUISystemFile> = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUISystemFile {
                    identifier: arena.text(&r.id)?,
                    description: arena.text(&r.description)?,
                    system_name: arena.text(&r.system)?,
                    file_name: arena.text(&r.filename)?,
                    status: arena.text(&r.status)?,
                    installed: i32::from(r.installed),
                })
            })
            .collect::<Result<_>>()?;
        // SAFETY: array and arena outlive the synchronous copying setter.
        accepted(unsafe {
            raw::oe_linux_ui_set_system_files(self.pointer.as_ptr(), values.as_ptr(), values.len())
        })
    }
    pub fn set_devices(&self, rows: &[DeviceRow]) -> Result<()> {
        let mut arena = Arena::default();
        let values: Vec<raw::OELinuxUIInputDevice> = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUIInputDevice {
                    identifier: arena.text(&r.id)?,
                    name: arena.text(&r.name)?,
                    kind: r.kind,
                    player: r.player,
                    detail: if r.detail.is_empty() {
                        std::ptr::null()
                    } else {
                        arena.text(&r.detail)?
                    },
                })
            })
            .collect::<Result<_>>()?;
        // SAFETY: array and arena outlive the synchronous copying setter.
        accepted(unsafe {
            raw::oe_linux_ui_set_input_devices(self.pointer.as_ptr(), values.as_ptr(), values.len())
        })
    }
    pub fn set_controls(&self, rows: &[ControlRow]) -> Result<()> {
        let mut arena = Arena::default();
        let values: Vec<raw::OELinuxUIControl> = rows
            .iter()
            .map(|r| {
                Ok(raw::OELinuxUIControl {
                    system_identifier: arena.text(&r.system)?,
                    system_name: arena.text(&r.system_name)?,
                    control_identifier: arena.text(&r.control)?,
                    control_label: arena.text(&r.label)?,
                    controller_image_path: arena.optional(&r.image)?,
                    device_identifier: arena.text(&r.device)?,
                    device_kind: r.device_kind,
                    binding_label: arena.text(&r.binding_label)?,
                    default_binding_label: arena.text(&r.default_label)?,
                    player_count: r.player_count,
                    player: r.player,
                    keyval: r.key,
                    default_keyval: r.default_key,
                    position_x: r.x,
                    position_y: r.y,
                })
            })
            .collect::<Result<_>>()?;
        // SAFETY: array and arena outlive the synchronous copying setter.
        accepted(unsafe {
            raw::oe_linux_ui_set_controls(self.pointer.as_ptr(), values.as_ptr(), values.len())
        })
    }
    pub fn set_locations(&self, paths: &crate::paths::Paths) -> Result<()> {
        let text = |path: std::path::PathBuf| CString::new(path.to_string_lossy().into_owned());
        let (library, games, saves, screenshots) = (
            text(paths.data.clone())?,
            text(paths.roms())?,
            text(paths.saves())?,
            text(paths.screenshots())?,
        );
        // SAFETY: owning GTK thread; C copies each string before returning.
        unsafe {
            raw::oe_linux_ui_set_locations(
                self.pointer.as_ptr(),
                library.as_ptr(),
                games.as_ptr(),
                saves.as_ptr(),
                screenshots.as_ptr(),
            )
        };
        Ok(())
    }
    /// The player's save sheet: quick save before the game closes (or the app quits)?
    pub fn ask_quick_save(&self, title: &str, detail: &str, quitting: bool) -> Result<()> {
        let (title, detail) = (CString::new(title)?, CString::new(detail)?);
        // SAFETY: GTK-owner call; both strings outlive it and are copied by the sheet.
        unsafe {
            raw::oe_linux_ui_ask_quick_save(
                self.pointer.as_ptr(),
                title.as_ptr(),
                detail.as_ptr(),
                i32::from(quitting),
            )
        };
        Ok(())
    }
    /// The library's sheet: continue from the quick save or the game's own save?
    pub fn ask_continue(
        &self,
        game: &str,
        title: &str,
        detail: &str,
        preview: Option<&std::path::Path>,
    ) -> Result<()> {
        let mut arena = Arena::default();
        let game = arena.text(game)?;
        let title = arena.text(title)?;
        let detail = arena.text(detail)?;
        let preview = arena.optional(&preview.and_then(|p| p.to_str()).map(str::to_owned))?;
        // SAFETY: GTK-owner call; the arena outlives it and the sheet copies what it keeps.
        unsafe {
            raw::oe_linux_ui_ask_continue(self.pointer.as_ptr(), game, title, detail, preview)
        };
        Ok(())
    }
    pub fn show_undo_toast(&self, message: &str) -> Result<()> {
        let message = CString::new(message)?;
        // SAFETY: GTK-owner call; the toast copies the message.
        unsafe { raw::oe_linux_ui_show_undo_toast(self.pointer.as_ptr(), message.as_ptr()) };
        Ok(())
    }
    pub fn set_preference(&self, kind: i32, active: bool) {
        // SAFETY: main-thread-only facade update; unknown enum values are ignored.
        unsafe { raw::oe_linux_ui_set_preference(self.pointer.as_ptr(), kind, i32::from(active)) };
    }
    pub fn set_counts(&self, all: u64, recent: u64, favorites: u64) {
        let count = |v: u64| u32::try_from(v).unwrap_or(u32::MAX);
        // SAFETY: main-thread-only facade update, count overflow is clamped.
        unsafe {
            raw::oe_linux_ui_set_library_counts(
                self.pointer.as_ptr(),
                count(all),
                count(recent),
                count(favorites),
            )
        };
    }
    pub fn set_binding_label(
        &self,
        system: &str,
        device: &str,
        control: &str,
        label: &str,
    ) -> Result<()> {
        let system = CString::new(system)?;
        let device = CString::new(device)?;
        let control = CString::new(control)?;
        let label = CString::new(label)?;
        // SAFETY: owning thread; C consumes/copies all strings within this call.
        unsafe {
            raw::oe_linux_ui_set_control_binding_label(
                self.pointer.as_ptr(),
                system.as_ptr(),
                device.as_ptr(),
                control.as_ptr(),
                label.as_ptr(),
            )
        };
        Ok(())
    }
}

/// A single explicitly requested core image. Its size follows the emulator,
/// never the desktop's resolution; no screenshot is retained per video frame.
pub struct Capture {
    pub pixels: Vec<u8>,
    pub width: u32,
    pub height: u32,
    pub aspect: f64,
}
impl Ui {
    pub fn capture(&self) -> Result<Capture> {
        let mut width = 0;
        let mut height = 0;
        let mut aspect = 0.0;
        // SAFETY: owning thread; NULL destination is an explicit size query.
        let mut required = unsafe {
            raw::oe_linux_ui_copy_frame(
                self.pointer.as_ptr(),
                std::ptr::null_mut(),
                0,
                &mut width,
                &mut height,
                &mut aspect,
            )
        };
        let mut pixels = Vec::new();
        for _ in 0..3 {
            if required == 0 || required > 64 * 1024 * 1024 {
                return Err(invalid("No game image is available to capture."));
            }
            pixels.resize(required, 0);
            // SAFETY: destination has the given capacity; C refuses partial writes
            // if a concurrent core resolution change makes it too small.
            required = unsafe {
                raw::oe_linux_ui_copy_frame(
                    self.pointer.as_ptr(),
                    pixels.as_mut_ptr(),
                    pixels.len(),
                    &mut width,
                    &mut height,
                    &mut aspect,
                )
            };
            if required != 0 && required <= pixels.len() {
                pixels.truncate(required);
                return Ok(Capture {
                    pixels,
                    width,
                    height,
                    aspect,
                });
            }
        }
        Err(invalid(
            "The game's image size changed during capture. Please try again.",
        ))
    }
}
impl Capture {
    /// Encode on an application worker, where filesystem/image work belongs.
    /// Stages privately and publishes the complete encoded file after fsync.
    pub fn write_png(&self, path: &std::path::Path) -> Result<()> {
        use std::os::fd::AsRawFd;
        let expected = (self.width as usize)
            .checked_mul(self.height as usize)
            .and_then(|n| n.checked_mul(4));
        if self.width == 0 || self.height == 0 || expected != Some(self.pixels.len()) {
            return Err(invalid("Invalid captured image."));
        }
        let mut output = crate::storage::AtomicFile::new(path)?;
        let mut error = [0 as c_char; 512];
        // SAFETY: checked packed RGBA covers the complete image; the borrowed
        // descriptor and error storage live through encoding. C never closes
        // the descriptor or accesses GTK widgets in this operation.
        let success = unsafe {
            raw::oe_linux_platform_write_rgba_png_fd(
                self.pixels.as_ptr(),
                self.width,
                self.height,
                self.width as usize * 4,
                output.writer().as_raw_fd(),
                error.as_mut_ptr(),
                error.len(),
            )
        };
        if success == 0 {
            let message: Vec<u8> = error
                .iter()
                .take_while(|v| **v != 0)
                .map(|v| *v as u8)
                .collect();
            return Err(invalid(format!(
                "Could not encode screenshot: {}",
                String::from_utf8_lossy(&message)
            )));
        }
        output.publish()
    }
}
