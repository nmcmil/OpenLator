// SPDX-License-Identifier: BSD-3-Clause
use crate::{Result, core_registry::InstalledCore, invalid};
use std::{
    ffi::{CStr, CString, c_char, c_void},
    mem::size_of,
    ptr::NonNull,
};

pub const MAX_STATE_BYTES: usize = 256 * 1024 * 1024;
/// Larger than any cartridge save or memory card the bundled cores expose.
pub const MAX_HARDWARE_SAVE_BYTES: usize = 64 * 1024 * 1024;
const UNSUPPORTED: i32 = 5;
const MAX_VIDEO_BYTES: usize = 64 * 1024 * 1024;

pub(crate) mod raw {
    use super::*;
    #[repr(C)]
    pub struct Api {
        _private: [u8; 0],
    }
    #[repr(C)]
    pub struct ApiHeader {
        pub size: u32,
        pub abi: u32,
        pub identifier: *const c_char,
        pub name: *const c_char,
        pub version: *const c_char,
    }
    #[repr(C)]
    #[derive(Debug, Clone, Copy, Default)]
    pub struct Size {
        pub width: i32,
        pub height: i32,
    }
    #[repr(C)]
    #[derive(Debug, Clone, Copy, Default)]
    pub struct Rect {
        pub x: i32,
        pub y: i32,
        pub width: i32,
        pub height: i32,
    }
    #[repr(C)]
    #[derive(Debug, Clone, Copy, Default)]
    pub struct Video {
        pub size: u32,
        pub render_mode: i32,
        pub buffer: Size,
        pub visible: Rect,
        pub aspect: Size,
        pub format: i32,
        pub stride: u32,
    }
    #[repr(C)]
    #[derive(Debug, Clone, Copy)]
    pub struct Frame {
        pub size: u32,
        pub pixels: *const c_void,
        pub byte_count: usize,
        pub descriptor: Video,
        pub sequence: u64,
    }
    #[repr(C)]
    #[derive(Debug, Clone, Copy, Default)]
    pub struct Audio {
        pub size: u32,
        pub rate: f64,
        pub channels: u32,
        pub format: i32,
    }
    #[repr(C)]
    #[derive(Debug, Clone, Copy)]
    pub struct Samples {
        pub size: u32,
        pub samples: *const c_void,
        pub frame_count: u32,
        pub descriptor: Audio,
    }
    #[repr(C)]
    pub struct Callbacks {
        pub size: u32,
        pub context: *mut c_void,
        pub video: Option<unsafe extern "C" fn(*mut c_void, *const Frame)>,
        pub audio: Option<unsafe extern "C" fn(*mut c_void, *const Samples)>,
        pub log: Option<unsafe extern "C" fn(*mut c_void, u32, *const c_char, *const c_char)>,
        pub rumble: Option<unsafe extern "C" fn(*mut c_void, u32, u16, u16)>,
    }
    unsafe extern "C" {
        pub fn oe_test_pattern_core_get_api(version: u32) -> *const Api;
        pub fn oe_core_api_validate(api: *const Api, error: *mut c_char, capacity: usize) -> i32;
        pub fn oe_core_api_create(
            api: *const Api,
            callbacks: *const Callbacks,
            core: *mut *mut c_void,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_destroy(api: *const Api, core: *mut c_void);
        pub fn oe_core_api_load_rom(
            api: *const Api,
            core: *mut c_void,
            path: *const c_char,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_start(
            api: *const Api,
            core: *mut c_void,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_stop(
            api: *const Api,
            core: *mut c_void,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_reset(
            api: *const Api,
            core: *mut c_void,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_execute_frame(
            api: *const Api,
            core: *mut c_void,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_set_paused(
            api: *const Api,
            core: *mut c_void,
            paused: u8,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_set_rate(
            api: *const Api,
            core: *mut c_void,
            rate: f64,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_frame_rate(api: *const Api, core: *const c_void) -> f64;
        pub fn oe_core_api_video_descriptor(
            api: *const Api,
            core: *const c_void,
            descriptor: *mut Video,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_audio_descriptor(
            api: *const Api,
            core: *const c_void,
            descriptor: *mut Audio,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_set_input(
            api: *const Api,
            core: *mut c_void,
            player: u32,
            control: *const c_char,
            value: f32,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_serialize_state(
            api: *const Api,
            core: *mut c_void,
            buffer: *mut c_void,
            size: *mut usize,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_deserialize_state(
            api: *const Api,
            core: *mut c_void,
            buffer: *const c_void,
            size: usize,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_read_hardware_save(
            api: *const Api,
            core: *mut c_void,
            buffer: *mut c_void,
            size: *mut usize,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
        pub fn oe_core_api_write_hardware_save(
            api: *const Api,
            core: *mut c_void,
            buffer: *const c_void,
            size: usize,
            error: *mut c_char,
            capacity: usize,
        ) -> i32;
    }
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum PixelFormat {
    Rgba,
    Bgra,
    Rgb565,
}

#[derive(Debug, Clone, Copy)]
pub struct VideoDescriptor {
    pub width: usize,
    pub height: usize,
    pub x: usize,
    pub y: usize,
    pub visible_width: usize,
    pub visible_height: usize,
    pub aspect: f64,
    pub stride: usize,
    pub format: PixelFormat,
    pub required_bytes: usize,
}

impl VideoDescriptor {
    pub(crate) fn validate(value: raw::Video) -> Result<Self> {
        if value.size < (size_of::<raw::Video>() as u32) || value.render_mode != 1 {
            return Err(invalid("Invalid or unsupported video descriptor."));
        }
        let format = match value.format {
            1 => PixelFormat::Rgba,
            2 => PixelFormat::Bgra,
            3 => PixelFormat::Rgb565,
            _ => return Err(invalid("Unsupported pixel format.")),
        };
        let (width, height) = (value.buffer.width, value.buffer.height);
        let rect = value.visible;
        if width <= 0
            || height <= 0
            || width > 8192
            || height > 8192
            || rect.x < 0
            || rect.y < 0
            || rect.width <= 0
            || rect.height <= 0
            || i64::from(rect.x) + i64::from(rect.width) > i64::from(width)
            || i64::from(rect.y) + i64::from(rect.height) > i64::from(height)
        {
            return Err(invalid("Video dimensions or crop rectangle are invalid."));
        }
        let bytes_per_pixel = if format == PixelFormat::Rgb565 { 2 } else { 4 };
        let stride = value.stride as usize;
        let required = stride
            .checked_mul(height as usize)
            .filter(|n| *n > 0 && *n <= MAX_VIDEO_BYTES)
            .ok_or_else(|| invalid("Video buffer is too large."))?;
        if stride < (width as usize) * bytes_per_pixel {
            return Err(invalid("Video row stride is too small."));
        }
        let aspect = match (value.aspect.width, value.aspect.height) {
            (0, 0) => f64::from(rect.width) / f64::from(rect.height),
            (w, h) if w > 0 && h > 0 && w <= 8192 && h <= 8192 => f64::from(w) / f64::from(h),
            _ => return Err(invalid("Invalid display aspect ratio.")),
        };
        Ok(Self {
            width: width as usize,
            height: height as usize,
            x: rect.x as usize,
            y: rect.y as usize,
            visible_width: rect.width as usize,
            visible_height: rect.height as usize,
            aspect,
            stride,
            format,
            required_bytes: required,
        })
    }
}

#[derive(Debug, Clone, Copy)]
pub struct AudioDescriptor {
    pub rate: f64,
    pub channels: usize,
}
impl AudioDescriptor {
    pub(crate) fn validate(value: raw::Audio) -> Result<Self> {
        if value.size < size_of::<raw::Audio>() as u32
            || value.format != 1
            || !value.rate.is_finite()
            || value.rate <= 0.0
            || value.rate > 768_000.0
            || value.channels == 0
            || value.channels > 32
        {
            return Err(invalid("Invalid audio descriptor."));
        }
        Ok(Self {
            rate: value.rate,
            channels: value.channels as usize,
        })
    }
}

pub struct VideoFrame<'a> {
    pub descriptor: VideoDescriptor,
    pub pixels: &'a [u8],
    pub sequence: u64,
}
pub struct AudioFrame<'a> {
    pub descriptor: AudioDescriptor,
    pub samples: &'a [f32],
    pub frame_count: usize,
}

pub trait Output {
    fn set_paused(&mut self, _paused: bool) -> Result<()> {
        Ok(())
    }
    fn video(&mut self, _frame: VideoFrame<'_>) -> Result<()> {
        Ok(())
    }
    fn audio(&mut self, _frame: AudioFrame<'_>) -> Result<()> {
        Ok(())
    }
    /// Motor intensities for one player port; both zero stops it.
    fn rumble(&mut self, _port: u32, _strong: u16, _weak: u16) {}
}
pub struct NullOutput;
impl Output for NullOutput {}

struct CallbackState {
    output: Box<dyn Output>,
    failure: Option<String>,
}

fn finish_callback(state: &mut CallbackState, result: std::thread::Result<Result<()>>) {
    match result {
        Ok(Ok(())) => {}
        Ok(Err(error)) => state.failure = Some(error.to_string()),
        Err(_) => state.failure = Some("A core output handler crashed.".into()),
    }
}

unsafe extern "C" fn video_callback(context: *mut c_void, frame: *const raw::Frame) {
    if context.is_null() || frame.is_null() {
        return;
    }
    // SAFETY: context is the stable CallbackState box kept alive through destroy.
    let state = unsafe { &mut *context.cast::<CallbackState>() };
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| -> Result<()> {
        // SAFETY: ABI promises a readable size prefix even for a truncated frame.
        if unsafe { frame.cast::<u32>().read_unaligned() } < size_of::<raw::Frame>() as u32 {
            return Err(invalid("Truncated video frame."));
        }
        // SAFETY: size was checked above; the ABI owns this frame until callback returns.
        let frame = unsafe { frame.read_unaligned() };
        let descriptor = VideoDescriptor::validate(frame.descriptor)?;
        if frame.pixels.is_null() || frame.byte_count < descriptor.required_bytes {
            return Err(invalid("Truncated video pixels."));
        }
        // SAFETY: validated length is bounded; ABI guarantees the borrowed pixel region.
        let pixels = unsafe {
            std::slice::from_raw_parts(frame.pixels.cast::<u8>(), descriptor.required_bytes)
        };
        state.output.video(VideoFrame {
            descriptor,
            pixels,
            sequence: frame.sequence,
        })
    }));
    finish_callback(state, result);
}

unsafe extern "C" fn audio_callback(context: *mut c_void, samples: *const raw::Samples) {
    if context.is_null() || samples.is_null() {
        return;
    }
    // SAFETY: context is the stable callback box; ABI callbacks are synchronous.
    let state = unsafe { &mut *context.cast::<CallbackState>() };
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| -> Result<()> {
        // SAFETY: ABI promises a readable size prefix for descriptor validation.
        if unsafe { samples.cast::<u32>().read_unaligned() } < size_of::<raw::Samples>() as u32 {
            return Err(invalid("Truncated audio frame."));
        }
        // SAFETY: prefix size validated; sample descriptor belongs to this callback.
        let samples = unsafe { samples.read_unaligned() };
        let descriptor = AudioDescriptor::validate(samples.descriptor)?;
        if samples.frame_count == 0 {
            return Ok(());
        }
        let count = (samples.frame_count as usize)
            .checked_mul(descriptor.channels)
            .ok_or_else(|| invalid("Audio frame count overflow."))?;
        if samples.frame_count > 262_144
            || count > 32 * 1024 * 1024 / size_of::<f32>()
            || samples.samples.is_null()
            || (samples.samples as usize) % std::mem::align_of::<f32>() != 0
        {
            return Err(invalid("Invalid audio buffer."));
        }
        // SAFETY: pointer alignment/size checked and ABI promises a readable interleaved region.
        let values = unsafe { std::slice::from_raw_parts(samples.samples.cast::<f32>(), count) };
        state.output.audio(AudioFrame {
            descriptor,
            samples: values,
            frame_count: samples.frame_count as usize,
        })
    }));
    finish_callback(state, result);
}

unsafe extern "C" fn rumble_callback(context: *mut c_void, port: u32, strong: u16, weak: u16) {
    if context.is_null() {
        return;
    }
    // SAFETY: context is the stable callback box; ABI callbacks are synchronous.
    let state = unsafe { &mut *context.cast::<CallbackState>() };
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        state.output.rumble(port, strong, weak);
        Ok(())
    }));
    finish_callback(state, result);
}

pub fn frame_interval(rate: f64) -> Result<std::time::Duration> {
    if !rate.is_finite() || rate <= 0.0 || rate > 1000.0 {
        return Err(invalid("The core returned an invalid frame rate."));
    }
    let nanos = (1_000_000_000.0 / rate).round();
    if !nanos.is_finite() || nanos < 1.0 || nanos >= i64::MAX as f64 {
        return Err(invalid("The core frame interval is unrepresentable."));
    }
    Ok(std::time::Duration::from_nanos(nanos as u64))
}

/// Thread-confined owner of one native ABI instance. Create it on the emulation
/// worker; no unsafe Send/Sync promise is needed. Core callbacks borrow pixels
/// and samples for the callback only, and cannot unwind across C.
pub struct Instance {
    api: NonNull<raw::Api>,
    handle: NonNull<c_void>,
    state: Box<CallbackState>,
    _callbacks: Box<raw::Callbacks>,
    pub identifier: String,
    pub display_name: String,
    pub version: String,
    _library: Option<libloading::Library>,
}

impl Instance {
    pub fn test_pattern(output: Box<dyn Output>) -> Result<Self> {
        // SAFETY: built-in diagnostic implements the same checked, synchronous ABI.
        let api = unsafe { raw::oe_test_pattern_core_get_api(1) };
        Self::create(api, output, None)
    }

    pub fn load_plugin(core: &InstalledCore, output: Box<dyn Output>) -> Result<Self> {
        let path = core.library_path()?;
        // SAFETY: installed native plugins are executable code, not a sandbox.
        // The library owner stays alive until after its instance is destroyed.
        let library = unsafe { libloading::Library::new(path)? };
        // SAFETY: the named exported entry point has the versioned ABI signature.
        let entry: libloading::Symbol<'_, unsafe extern "C" fn(u32) -> *const raw::Api> =
            unsafe { library.get(b"oe_linux_core_get_api\0")? };
        // SAFETY: pass the supported ABI, validate the returned table before use.
        let api = unsafe { entry(1) };
        let instance = Self::create(api, output, Some(library))?;
        if instance.identifier != core.manifest.id {
            return Err(invalid("Core identity does not match its manifest."));
        }
        Ok(instance)
    }

    fn create(
        api: *const raw::Api,
        output: Box<dyn Output>,
        library: Option<libloading::Library>,
    ) -> Result<Self> {
        let api =
            NonNull::new(api.cast_mut()).ok_or_else(|| invalid("Core does not support ABI 1."))?;
        let mut error = [0 as c_char; 512];
        // SAFETY: only ABI entry points call this private constructor; the C
        // validator checks the complete API table before fields are accessed.
        let status =
            unsafe { raw::oe_core_api_validate(api.as_ptr(), error.as_mut_ptr(), error.len()) };
        check_result(status, &error)?;
        // SAFETY: the validated complete table begins with this stable C prefix.
        let prefix = unsafe { &*api.as_ptr().cast::<raw::ApiHeader>() };
        // SAFETY: ABI metadata strings are terminated and live as long as the library.
        let (identifier, display_name, version) = unsafe {
            (
                metadata(prefix.identifier)?,
                metadata(prefix.name)?,
                if prefix.version.is_null() {
                    "unknown".into()
                } else {
                    metadata(prefix.version)?
                },
            )
        };
        if identifier.is_empty() || display_name.is_empty() {
            return Err(invalid("Core identity is empty."));
        }
        let mut state = Box::new(CallbackState {
            output,
            failure: None,
        });
        let callbacks = Box::new(raw::Callbacks {
            size: size_of::<raw::Callbacks>() as u32,
            context: (&mut *state as *mut CallbackState).cast(),
            video: Some(video_callback),
            audio: Some(audio_callback),
            log: None,
            rumble: Some(rumble_callback),
        });
        let mut handle = std::ptr::null_mut();
        // SAFETY: table is validated; callback boxes remain stable through destroy.
        let status = unsafe {
            raw::oe_core_api_create(
                api.as_ptr(),
                &*callbacks,
                &mut handle,
                error.as_mut_ptr(),
                error.len(),
            )
        };
        check_result(status, &error)?;
        let handle =
            NonNull::new(handle).ok_or_else(|| invalid("Core did not create an instance."))?;
        Ok(Self {
            api,
            handle,
            state,
            _callbacks: callbacks,
            identifier,
            display_name,
            version,
            _library: library,
        })
    }

    fn checked(
        &mut self,
        operation: impl FnOnce(*const raw::Api, *mut c_void, *mut c_char, usize) -> i32,
    ) -> Result<()> {
        let mut error = [0 as c_char; 512];
        let status = operation(
            self.api.as_ptr(),
            self.handle.as_ptr(),
            error.as_mut_ptr(),
            error.len(),
        );
        check_result(status, &error)?;
        if let Some(failure) = self.state.failure.take() {
            return Err(invalid(failure));
        }
        Ok(())
    }

    pub fn load_rom(&mut self, path: Option<&std::path::Path>) -> Result<()> {
        use std::os::unix::ffi::OsStrExt;
        let path = path
            .map(|p| CString::new(p.as_os_str().as_bytes()))
            .transpose()?;
        // SAFETY: instance is exclusively borrowed and the optional path stays live.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_load_rom(
                a,
                h,
                path.as_ref().map_or(std::ptr::null(), |p| p.as_ptr()),
                e,
                n,
            )
        })
    }
    pub fn start(&mut self) -> Result<()> {
        // SAFETY: this unique instance and API table remain live through the call.
        self.checked(|a, h, e, n| unsafe { raw::oe_core_api_start(a, h, e, n) })
    }
    pub fn stop(&mut self) -> Result<()> {
        // SAFETY: this unique instance and API table remain live through the call.
        self.checked(|a, h, e, n| unsafe { raw::oe_core_api_stop(a, h, e, n) })
    }
    pub fn reset(&mut self) -> Result<()> {
        // SAFETY: this unique instance and API table remain live through the call.
        self.checked(|a, h, e, n| unsafe { raw::oe_core_api_reset(a, h, e, n) })
    }
    pub fn execute_frame(&mut self) -> Result<()> {
        // SAFETY: callbacks are synchronous and cannot outlive this unique call.
        self.checked(|a, h, e, n| unsafe { raw::oe_core_api_execute_frame(a, h, e, n) })
    }
    pub fn pause(&mut self, paused: bool) -> Result<()> {
        // SAFETY: the ABI uses a byte boolean; no references escape the unique call.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_set_paused(a, h, u8::from(paused), e, n)
        })?;
        self.state.output.set_paused(paused)
    }
    pub fn set_rate(&mut self, rate: f64) -> Result<()> {
        if !rate.is_finite() || rate <= 0.0 || rate > 16.0 {
            return Err(invalid("Invalid playback rate."));
        }
        // SAFETY: rate validated and this call has exclusive instance access.
        self.checked(|a, h, e, n| unsafe { raw::oe_core_api_set_rate(a, h, rate, e, n) })
    }
    pub fn frame_rate(&mut self) -> Result<f64> {
        // SAFETY: table and const instance pointer remain live and thread-confined.
        let rate = unsafe { raw::oe_core_api_frame_rate(self.api.as_ptr(), self.handle.as_ptr()) };
        frame_interval(rate)?;
        Ok(rate)
    }
    pub fn video_descriptor(&mut self) -> Result<VideoDescriptor> {
        let mut descriptor = raw::Video {
            size: size_of::<raw::Video>() as u32,
            ..Default::default()
        };
        // SAFETY: writable output descriptor has the correct C layout and size.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_video_descriptor(a, h, &mut descriptor, e, n)
        })?;
        VideoDescriptor::validate(descriptor)
    }
    pub fn audio_descriptor(&mut self) -> Result<AudioDescriptor> {
        let mut descriptor = raw::Audio {
            size: size_of::<raw::Audio>() as u32,
            ..Default::default()
        };
        // SAFETY: writable output descriptor has the correct C layout and size.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_audio_descriptor(a, h, &mut descriptor, e, n)
        })?;
        AudioDescriptor::validate(descriptor)
    }
    pub fn set_input(&mut self, player: u32, control: &str, value: f32) -> Result<()> {
        if !value.is_finite() || player >= 32 {
            return Err(invalid("Invalid logical input."));
        }
        let control = CString::new(control)?;
        // SAFETY: terminated control and bounded scalar stay valid for this call.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_set_input(a, h, player, control.as_ptr(), value.clamp(0.0, 1.0), e, n)
        })
    }
    pub fn serialize(&mut self) -> Result<Vec<u8>> {
        let mut size = 0usize;
        // SAFETY: null buffer requests size only; size is writable for the call.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_serialize_state(a, h, std::ptr::null_mut(), &mut size, e, n)
        })?;
        if size == 0 || size > MAX_STATE_BYTES {
            return Err(invalid("Invalid serialized state size."));
        }
        let mut bytes = vec![0u8; size];
        // SAFETY: buffer was allocated to the exact reported, bounded capacity.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_serialize_state(a, h, bytes.as_mut_ptr().cast(), &mut size, e, n)
        })?;
        if size == 0 || size > bytes.len() {
            return Err(invalid("Core changed its serialized state size."));
        }
        bytes.truncate(size);
        Ok(bytes)
    }
    /// The game's own save as the core holds it now. `None` when the core does not
    /// expose it (it then keeps any save itself); an empty vector when the game has none.
    pub fn read_hardware_save(&mut self) -> Result<Option<Vec<u8>>> {
        let mut size = 0usize;
        let mut error = [0 as c_char; 512];
        // SAFETY: null buffer requests size only; size is writable for the call.
        let status = unsafe {
            raw::oe_core_api_read_hardware_save(
                self.api.as_ptr(),
                self.handle.as_ptr(),
                std::ptr::null_mut(),
                &mut size,
                error.as_mut_ptr(),
                error.len(),
            )
        };
        if status == UNSUPPORTED {
            return Ok(None);
        }
        check_result(status, &error)?;
        if size == 0 {
            return Ok(Some(Vec::new()));
        }
        if size > MAX_HARDWARE_SAVE_BYTES {
            return Err(invalid("Invalid hardware save size."));
        }
        let mut bytes = vec![0u8; size];
        // SAFETY: buffer was allocated to the exact reported, bounded capacity.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_read_hardware_save(a, h, bytes.as_mut_ptr().cast(), &mut size, e, n)
        })?;
        if size > bytes.len() {
            return Err(invalid("Core changed its hardware save size."));
        }
        bytes.truncate(size);
        Ok(Some(bytes))
    }
    /// Give the core the game's own save, after `load_rom` and before `start`.
    /// Returns false when the core does not take one from the host.
    pub fn write_hardware_save(&mut self, bytes: &[u8]) -> Result<bool> {
        if bytes.len() > MAX_HARDWARE_SAVE_BYTES {
            return Err(invalid("Invalid hardware save size."));
        }
        let mut error = [0 as c_char; 512];
        // SAFETY: input slice stays live for the synchronous, bounded ABI call.
        let status = unsafe {
            raw::oe_core_api_write_hardware_save(
                self.api.as_ptr(),
                self.handle.as_ptr(),
                bytes.as_ptr().cast(),
                bytes.len(),
                error.as_mut_ptr(),
                error.len(),
            )
        };
        if status == UNSUPPORTED {
            return Ok(false);
        }
        check_result(status, &error)?;
        Ok(true)
    }
    pub fn deserialize(&mut self, bytes: &[u8]) -> Result<()> {
        if bytes.is_empty() || bytes.len() > MAX_STATE_BYTES {
            return Err(invalid("Invalid state size."));
        }
        // SAFETY: input slice stays live for the synchronous, bounded ABI call.
        self.checked(|a, h, e, n| unsafe {
            raw::oe_core_api_deserialize_state(a, h, bytes.as_ptr().cast(), bytes.len(), e, n)
        })
    }
}

impl Drop for Instance {
    fn drop(&mut self) {
        let mut error = [0 as c_char; 512];
        // SAFETY: handle is uniquely owned; callbacks and library drop afterwards.
        unsafe {
            raw::oe_core_api_stop(
                self.api.as_ptr(),
                self.handle.as_ptr(),
                error.as_mut_ptr(),
                error.len(),
            );
            raw::oe_core_api_destroy(self.api.as_ptr(), self.handle.as_ptr());
        }
    }
}

fn check_result(status: i32, error: &[c_char]) -> Result<()> {
    if status == 0 {
        return Ok(());
    }
    let bytes: Vec<_> = error
        .iter()
        .take_while(|c| **c != 0)
        .map(|c| *c as u8)
        .collect();
    let message = String::from_utf8_lossy(&bytes);
    Err(invalid(if message.is_empty() {
        format!("Core operation failed ({status}).")
    } else {
        message.into_owned()
    }))
}

unsafe fn metadata(pointer: *const c_char) -> Result<String> {
    if pointer.is_null() {
        return Err(invalid("Missing core metadata."));
    }
    for length in 0..4096 {
        // SAFETY: caller supplies a terminated ABI string; stop before its NUL.
        if unsafe { *pointer.add(length) } == 0 {
            // SAFETY: the prefix is terminated at the checked offset and still live.
            return Ok(unsafe { CStr::from_ptr(pointer) }.to_str()?.to_string());
        }
    }
    Err(invalid("Core metadata is too long."))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{cell::RefCell, rc::Rc};
    #[derive(Default)]
    struct Counts {
        video: usize,
        audio: usize,
        sequence: u64,
        nonzero_audio: bool,
    }
    struct Recorder(Rc<RefCell<Counts>>);
    impl Output for Recorder {
        fn video(&mut self, frame: VideoFrame<'_>) -> Result<()> {
            let mut counts = self.0.borrow_mut();
            counts.video += 1;
            counts.sequence = frame.sequence;
            assert_eq!(frame.pixels.len(), frame.descriptor.required_bytes);
            Ok(())
        }
        fn audio(&mut self, frame: AudioFrame<'_>) -> Result<()> {
            let mut counts = self.0.borrow_mut();
            counts.audio += 1;
            counts.nonzero_audio |= frame.samples.iter().any(|s| s.abs() > 0.001);
            assert_eq!(
                frame.samples.len(),
                frame.frame_count * frame.descriptor.channels
            );
            Ok(())
        }
    }
    fn valid_video() -> raw::Video {
        raw::Video {
            size: size_of::<raw::Video>() as u32,
            render_mode: 1,
            buffer: raw::Size {
                width: 320,
                height: 180,
            },
            visible: raw::Rect {
                x: 0,
                y: 0,
                width: 320,
                height: 180,
            },
            aspect: raw::Size {
                width: 16,
                height: 9,
            },
            format: 1,
            stride: 320 * 4,
        }
    }
    fn valid_audio() -> raw::Audio {
        raw::Audio {
            size: size_of::<raw::Audio>() as u32,
            rate: 48_000.0,
            channels: 2,
            format: 1,
        }
    }

    #[test]
    fn native_pattern_produces_borrowed_video_and_audio_with_correct_layout() {
        let counts = Rc::new(RefCell::new(Counts::default()));
        let mut core = Instance::test_pattern(Box::new(Recorder(counts.clone()))).unwrap();
        core.load_rom(None).unwrap();
        core.start().unwrap();
        core.execute_frame().unwrap();
        assert_eq!(core.video_descriptor().unwrap().width, 320);
        assert_eq!(core.video_descriptor().unwrap().height, 180);
        let audio = core.audio_descriptor().unwrap();
        assert_eq!(audio.rate, 48_000.0);
        assert_eq!(audio.channels, 2);
        assert_eq!(counts.borrow().video, 1);
        assert_eq!(counts.borrow().audio, 1);
        assert!(counts.borrow().nonzero_audio);
        assert_eq!(core.frame_rate().unwrap(), 60.0);
    }
    #[test]
    fn pattern_state_round_trip_restores_exact_sequence_and_input() {
        let counts = Rc::new(RefCell::new(Counts::default()));
        let mut core = Instance::test_pattern(Box::new(Recorder(counts.clone()))).unwrap();
        core.load_rom(None).unwrap();
        core.start().unwrap();
        core.execute_frame().unwrap();
        let saved = core.serialize().unwrap();
        core.execute_frame().unwrap();
        core.execute_frame().unwrap();
        assert_eq!(counts.borrow().sequence, 2);
        core.deserialize(&saved).unwrap();
        core.execute_frame().unwrap();
        assert_eq!(counts.borrow().sequence, 1);
        let before = core.serialize().unwrap();
        core.set_input(0, "TestButtonA", 1.0).unwrap();
        assert_ne!(core.serialize().unwrap(), before);
        assert!(core.deserialize(b"bad").is_err());
        assert!(core.deserialize(&[]).is_err());
    }
    #[test]
    fn pause_stops_frame_production_and_resume_continues() {
        let counts = Rc::new(RefCell::new(Counts::default()));
        let mut core = Instance::test_pattern(Box::new(Recorder(counts.clone()))).unwrap();
        core.load_rom(None).unwrap();
        core.start().unwrap();
        core.execute_frame().unwrap();
        core.pause(true).unwrap();
        core.execute_frame().unwrap();
        assert_eq!(counts.borrow().video, 1);
        core.pause(false).unwrap();
        core.execute_frame().unwrap();
        assert_eq!(counts.borrow().video, 2);
    }
    #[test]
    fn video_validation_rejects_truncated_and_absurd_descriptors() {
        let descriptor = valid_video();
        assert!(VideoDescriptor::validate(descriptor).is_ok());
        for bad in [
            raw::Video {
                size: 0,
                ..descriptor
            },
            raw::Video {
                buffer: raw::Size {
                    width: i32::MAX,
                    height: 180,
                },
                ..descriptor
            },
            raw::Video {
                visible: raw::Rect {
                    x: i32::MAX,
                    y: 0,
                    width: 320,
                    height: 180,
                },
                ..descriptor
            },
            raw::Video {
                stride: 1,
                ..descriptor
            },
            raw::Video {
                aspect: raw::Size {
                    width: -1,
                    height: 1,
                },
                ..descriptor
            },
            raw::Video {
                format: 99,
                ..descriptor
            },
        ] {
            assert!(VideoDescriptor::validate(bad).is_err());
        }
        let mut state = CallbackState {
            output: Box::new(NullOutput),
            failure: None,
        };
        let pixel = [0u8; 1];
        let raw = raw::Frame {
            size: size_of::<raw::Frame>() as u32,
            pixels: pixel.as_ptr().cast(),
            byte_count: 1,
            descriptor,
            sequence: 0,
        };
        // SAFETY: frame/state are live; the invalid length must be rejected before reading pixels.
        unsafe {
            video_callback((&mut state as *mut CallbackState).cast(), &raw);
        }
        assert!(
            state
                .failure
                .as_deref()
                .unwrap()
                .contains("Truncated video pixels")
        );
    }
    #[test]
    fn audio_validation_rejects_bad_rates_counts_and_pointers() {
        let descriptor = valid_audio();
        assert!(AudioDescriptor::validate(descriptor).is_ok());
        for bad in [
            raw::Audio {
                rate: f64::NAN,
                ..descriptor
            },
            raw::Audio {
                rate: 0.0,
                ..descriptor
            },
            raw::Audio {
                channels: 33,
                ..descriptor
            },
            raw::Audio {
                format: 2,
                ..descriptor
            },
        ] {
            assert!(AudioDescriptor::validate(bad).is_err());
        }
        for (pointer, count) in [
            (std::ptr::null(), 1),
            (std::ptr::without_provenance::<c_void>(1), 1),
            (
                NonNull::<f32>::dangling()
                    .as_ptr()
                    .cast::<c_void>()
                    .cast_const(),
                u32::MAX,
            ),
        ] {
            let mut state = CallbackState {
                output: Box::new(NullOutput),
                failure: None,
            };
            let samples = raw::Samples {
                size: size_of::<raw::Samples>() as u32,
                samples: pointer,
                frame_count: count,
                descriptor,
            };
            // SAFETY: descriptor/state live; invalid counts/pointers are rejected before any sample read.
            unsafe {
                audio_callback((&mut state as *mut CallbackState).cast(), &samples);
            }
            assert!(state.failure.is_some());
        }
    }
    #[test]
    fn frame_rate_validation_precedes_duration_conversion() {
        for rate in [
            0.0,
            -1.0,
            f64::NAN,
            f64::INFINITY,
            f64::MIN_POSITIVE,
            1001.0,
        ] {
            assert!(frame_interval(rate).is_err());
        }
        assert_eq!(frame_interval(60.0).unwrap().as_nanos(), 16_666_667);
    }
    #[test]
    fn callback_panics_are_contained_before_returning_to_c() {
        struct Panics;
        impl Output for Panics {
            fn video(&mut self, _frame: VideoFrame<'_>) -> Result<()> {
                panic!("deliberate output failure");
            }
        }
        let mut core = Instance::test_pattern(Box::new(Panics)).unwrap();
        core.load_rom(None).unwrap();
        core.start().unwrap();
        assert!(
            core.execute_frame()
                .unwrap_err()
                .to_string()
                .contains("crashed")
        );
    }
}
