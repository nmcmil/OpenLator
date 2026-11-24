// SPDX-License-Identifier: BSD-3-Clause
//! Worker-owned media output. Native PipeWire's real-time consumer remains
//! allocation-free; format conversion and volume work happen on the producer.
use crate::{
    Result,
    core::{AudioDescriptor, AudioFrame, Output, VideoFrame},
    invalid,
    native::Sink,
    native_raw as raw,
    video::Converter,
};
use std::{
    ffi::c_char,
    ptr::NonNull,
    sync::{
        Arc,
        atomic::{AtomicU32, Ordering},
    },
};

/// Player ports that can rumble; matches the libretro bridge's port count.
pub const RUMBLE_PORTS: usize = 8;
pub struct Playback {
    volume: AtomicU32,
    /// Per port: strong << 16 | weak. Written by the emulation thread.
    rumble: [AtomicU32; RUMBLE_PORTS],
}
impl Default for Playback {
    fn default() -> Self {
        Self {
            volume: AtomicU32::new(1.0f32.to_bits()),
            rumble: Default::default(),
        }
    }
}
impl Playback {
    pub fn set_volume(&self, value: f64) -> Result<()> {
        if !value.is_finite() {
            return Err(invalid("Invalid volume."));
        }
        self.volume
            .store((value.clamp(0.0, 1.0) as f32).to_bits(), Ordering::Relaxed);
        Ok(())
    }
    pub fn volume(&self) -> f32 {
        f32::from_bits(self.volume.load(Ordering::Relaxed))
    }
    pub fn set_rumble(&self, port: u32, strong: u16, weak: u16) {
        if let Some(slot) = self.rumble.get(port as usize) {
            slot.store(u32::from(strong) << 16 | u32::from(weak), Ordering::Release);
        }
    }
    /// Current (strong, weak) motor state of one port.
    pub fn rumble(&self, port: u32) -> (u16, u16) {
        self.rumble.get(port as usize).map_or((0, 0), |slot| {
            let value = slot.load(Ordering::Acquire);
            ((value >> 16) as u16, value as u16)
        })
    }
    /// No game: every motor off, so the next one starts still.
    pub fn clear_rumble(&self) {
        for slot in &self.rumble {
            slot.store(0, Ordering::Release);
        }
    }
}
struct AudioDevice {
    pointer: NonNull<raw::oe_pipewire_output>,
    descriptor: AudioDescriptor,
}
impl AudioDevice {
    fn open(descriptor: AudioDescriptor) -> Result<Self> {
        let rate = descriptor.rate.round() as u32;
        let config = raw::oe_pipewire_output_config {
            sample_rate: rate,
            channels: u32::try_from(descriptor.channels)?,
            ring_capacity_frames: (rate as usize / 10).clamp(1024, 16384),
            stream_name: c"OpenLator".as_ptr(),
        };
        let mut error = [0 as c_char; 512];
        // SAFETY: validated config, live error buffer; C copies the stream name.
        let pointer = NonNull::new(unsafe {
            raw::oe_pipewire_output_create(&config, error.as_mut_ptr(), error.len())
        });
        let pointer = pointer.ok_or_else(|| {
            let bytes: Vec<u8> = error
                .iter()
                .take_while(|c| **c != 0)
                .map(|c| *c as u8)
                .collect();
            invalid(format!(
                "Audio unavailable: {}",
                String::from_utf8_lossy(&bytes)
            ))
        })?;
        Ok(Self {
            pointer,
            descriptor,
        })
    }
}
impl Drop for AudioDevice {
    fn drop(&mut self) {
        // SAFETY: worker owns this device; producer has stopped, C joins its consumer.
        unsafe { raw::oe_pipewire_output_destroy(self.pointer.as_ptr()) };
    }
}

pub struct NativeOutput {
    sink: Sink,
    converter: Converter,
    playback: Arc<Playback>,
    audio: Option<AudioDevice>,
    audio_enabled: bool,
    failed_descriptor: Option<(u64, usize)>,
    scaled: Vec<f32>,
    paused: bool,
}
impl NativeOutput {
    pub fn new(sink: Sink, playback: Arc<Playback>, audio_enabled: bool) -> Self {
        Self {
            sink,
            converter: Converter::default(),
            playback,
            audio: None,
            audio_enabled,
            failed_descriptor: None,
            scaled: Vec::new(),
            paused: false,
        }
    }
}
impl Output for NativeOutput {
    fn rumble(&mut self, port: u32, strong: u16, weak: u16) {
        self.playback.set_rumble(port, strong, weak);
    }
    fn video(&mut self, frame: VideoFrame<'_>) -> Result<()> {
        let rgba = self.converter.convert(&frame)?;
        self.sink.frame(
            rgba.pixels,
            rgba.width,
            rgba.height,
            rgba.stride,
            rgba.aspect,
        )
    }
    fn audio(&mut self, frame: AudioFrame<'_>) -> Result<()> {
        if !self.audio_enabled {
            return Ok(());
        }
        let descriptor = frame.descriptor;
        if !descriptor.rate.is_finite()
            || descriptor.rate < 1.0
            || descriptor.rate > 768_000.0
            || descriptor.channels == 0
            || descriptor.channels > 32
            || frame
                .frame_count
                .checked_mul(descriptor.channels)
                .is_none_or(|n| n > frame.samples.len() || n > 8 * 1024 * 1024)
        {
            return Err(invalid("Invalid audio buffer."));
        }
        let identity = (descriptor.rate.to_bits(), descriptor.channels);
        if self.failed_descriptor == Some(identity) {
            return Ok(());
        }
        if self.audio.as_ref().is_none_or(|audio| {
            audio.descriptor.rate != descriptor.rate
                || audio.descriptor.channels != descriptor.channels
        }) {
            self.audio = None;
            match AudioDevice::open(descriptor) {
                Ok(audio) => {
                    // SAFETY: exclusively worker-owned stream, synchronous atomic pause.
                    unsafe {
                        raw::oe_pipewire_output_set_paused(audio.pointer.as_ptr(), self.paused)
                    };
                    self.audio = Some(audio);
                }
                Err(error) => {
                    self.failed_descriptor = Some(identity);
                    let _ = self.sink.error(&error.to_string());
                    return Ok(());
                }
            }
        }
        let device = self.audio.as_ref().unwrap();
        // SAFETY: live worker-owned output; state query is an atomic native read.
        if unsafe { raw::oe_pipewire_output_get_state(device.pointer.as_ptr()) }
            == raw::OE_PIPEWIRE_OUTPUT_STATE_ERROR
        {
            self.failed_descriptor = Some(identity);
            self.audio = None;
            let _ = self
                .sink
                .error("Audio playback disconnected. Reopen the game to reconnect.");
            return Ok(());
        }
        let volume = self.playback.volume();
        let count = frame.frame_count * descriptor.channels;
        let samples = if volume == 1.0 {
            &frame.samples[..count]
        } else {
            self.scaled.resize(count, 0.0);
            for (target, source) in self.scaled.iter_mut().zip(&frame.samples[..count]) {
                *target = *source * volume;
            }
            &self.scaled[..]
        };
        // SAFETY: samples contains frame_count * configured channels; bounded
        // native SPSC write copies before returning and deliberately never blocks.
        unsafe {
            raw::oe_pipewire_output_write(
                device.pointer.as_ptr(),
                samples.as_ptr(),
                frame.frame_count,
            )
        };
        Ok(())
    }
    fn set_paused(&mut self, paused: bool) -> Result<()> {
        self.paused = paused;
        if let Some(audio) = &self.audio {
            // SAFETY: live stream, worker is the only producer/controller.
            unsafe { raw::oe_pipewire_output_set_paused(audio.pointer.as_ptr(), paused) };
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn volume_rejects_non_finite_values_and_clamps_finite_values() {
        let volume = Playback::default();
        assert_eq!(volume.volume(), 1.0);
        volume.set_volume(-1.0).unwrap();
        assert_eq!(volume.volume(), 0.0);
        volume.set_volume(3.0).unwrap();
        assert_eq!(volume.volume(), 1.0);
        assert!(volume.set_volume(f64::NAN).is_err());
        assert_eq!(volume.volume(), 1.0);
    }
    #[test]
    fn rumble_is_kept_per_port_and_cleared_between_games() {
        let playback = Playback::default();
        playback.set_rumble(1, 0xffff, 0x1234);
        playback.set_rumble(RUMBLE_PORTS as u32, 1, 1);
        assert_eq!(playback.rumble(0), (0, 0));
        assert_eq!(playback.rumble(1), (0xffff, 0x1234));
        assert_eq!(playback.rumble(RUMBLE_PORTS as u32), (0, 0));
        playback.clear_rumble();
        assert_eq!(playback.rumble(1), (0, 0));
    }
}
