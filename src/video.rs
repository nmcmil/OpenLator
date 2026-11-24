// SPDX-License-Identifier: BSD-3-Clause
//! Borrow RGBA directly; reuse one packed buffer for crops and other formats.
use crate::{
    Result,
    core::{PixelFormat, VideoFrame},
    invalid,
};
#[derive(Default)]
pub struct Converter {
    pixels: Vec<u8>,
}
pub struct Rgba<'a> {
    pub pixels: &'a [u8],
    pub width: u32,
    pub height: u32,
    pub stride: usize,
    pub aspect: f64,
}
impl Converter {
    pub fn convert<'a>(&'a mut self, frame: &'a VideoFrame<'_>) -> Result<Rgba<'a>> {
        let d = frame.descriptor;
        let bpp = if d.format == PixelFormat::Rgb565 {
            2
        } else {
            4
        };
        let row = d
            .width
            .checked_mul(bpp)
            .ok_or_else(|| invalid("Invalid source width."))?;
        let source_size = d
            .stride
            .checked_mul(d.height)
            .filter(|n| *n <= 64 * 1024 * 1024)
            .ok_or_else(|| invalid("Invalid video size."))?;
        if d.width == 0
            || d.height == 0
            || d.visible_width == 0
            || d.visible_height == 0
            || d.stride < row
            || frame.pixels.len() < source_size
            || d.x.checked_add(d.visible_width).is_none_or(|n| n > d.width)
            || d.y
                .checked_add(d.visible_height)
                .is_none_or(|n| n > d.height)
            || !d.aspect.is_finite()
            || d.aspect <= 0.0
        {
            return Err(invalid("Invalid video rectangle or pixels."));
        }
        let width = u32::try_from(d.visible_width)?;
        let height = u32::try_from(d.visible_height)?;
        if d.format == PixelFormat::Rgba
            && d.x == 0
            && d.y == 0
            && d.visible_width == d.width
            && d.visible_height == d.height
        {
            return Ok(Rgba {
                pixels: &frame.pixels[..source_size],
                width,
                height,
                stride: d.stride,
                aspect: d.aspect,
            });
        }
        let stride = d
            .visible_width
            .checked_mul(4)
            .ok_or_else(|| invalid("Invalid output width."))?;
        let size = stride
            .checked_mul(d.visible_height)
            .filter(|n| *n <= 64 * 1024 * 1024)
            .ok_or_else(|| invalid("Converted frame is too large."))?;
        self.pixels.resize(size, 0);
        for y in 0..d.visible_height {
            let start = (d.y + y) * d.stride + d.x * bpp;
            let source = &frame.pixels[start..start + d.visible_width * bpp];
            let target = &mut self.pixels[y * stride..(y + 1) * stride];
            match d.format {
                PixelFormat::Rgba => target.copy_from_slice(source),
                PixelFormat::Bgra => {
                    for (input, output) in source.chunks_exact(4).zip(target.chunks_exact_mut(4)) {
                        output.copy_from_slice(&[input[2], input[1], input[0], input[3]]);
                    }
                }
                PixelFormat::Rgb565 => {
                    for (input, output) in source.chunks_exact(2).zip(target.chunks_exact_mut(4)) {
                        // Preserve the existing Linux core contract's little-endian pixels.
                        let pixel = u16::from_le_bytes([input[0], input[1]]);
                        let r = ((pixel >> 11) & 31) as u8;
                        let g = ((pixel >> 5) & 63) as u8;
                        let b = (pixel & 31) as u8;
                        output.copy_from_slice(&[
                            (r << 3) | (r >> 2),
                            (g << 2) | (g >> 4),
                            (b << 3) | (b >> 2),
                            255,
                        ]);
                    }
                }
            }
        }
        Ok(Rgba {
            pixels: &self.pixels,
            width,
            height,
            stride,
            aspect: d.aspect,
        })
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use crate::core::VideoDescriptor;
    fn descriptor(format: PixelFormat) -> VideoDescriptor {
        VideoDescriptor {
            width: 2,
            height: 2,
            x: 0,
            y: 0,
            visible_width: 2,
            visible_height: 2,
            aspect: 1.0,
            stride: 8,
            format,
            required_bytes: 16,
        }
    }
    #[test]
    fn rgba_is_borrowed_and_padding_is_retained_without_a_conversion_allocation() {
        let pixels = [3; 16];
        let frame = VideoFrame {
            descriptor: descriptor(PixelFormat::Rgba),
            pixels: &pixels,
            sequence: 1,
        };
        let mut converter = Converter::default();
        let converted = converter.convert(&frame).unwrap();
        assert_eq!(converted.pixels.as_ptr(), pixels.as_ptr());
        assert_eq!(converter.pixels.capacity(), 0);
    }
    #[test]
    fn crops_bgra_and_reuses_storage() {
        let pixels = [1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255, 10, 11, 12, 255];
        let mut d = descriptor(PixelFormat::Bgra);
        d.x = 1;
        d.visible_width = 1;
        let frame = VideoFrame {
            descriptor: d,
            pixels: &pixels,
            sequence: 1,
        };
        let mut converter = Converter::default();
        assert_eq!(
            converter.convert(&frame).unwrap().pixels,
            &[6, 5, 4, 255, 12, 11, 10, 255]
        );
        let pointer = converter.pixels.as_ptr();
        converter.convert(&frame).unwrap();
        assert_eq!(pointer, converter.pixels.as_ptr());
    }
    #[test]
    fn rgb565_and_bad_rectangles() {
        let pixels = [0, 248, 224, 7, 31, 0, 255, 255];
        let mut d = descriptor(PixelFormat::Rgb565);
        d.stride = 4;
        d.required_bytes = 8;
        let mut converter = Converter::default();
        let frame = VideoFrame {
            descriptor: d,
            pixels: &pixels,
            sequence: 1,
        };
        assert_eq!(
            converter.convert(&frame).unwrap().pixels,
            &[
                255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255
            ]
        );
        let mut bad = d;
        bad.x = usize::MAX;
        assert!(
            converter
                .convert(&VideoFrame {
                    descriptor: bad,
                    pixels: &pixels,
                    sequence: 2
                })
                .is_err()
        );
        assert!(
            converter
                .convert(&VideoFrame {
                    descriptor: d,
                    pixels: &pixels[..2],
                    sequence: 3
                })
                .is_err()
        );
    }
}
