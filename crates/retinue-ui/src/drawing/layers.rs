use super::{DrawList, PixelCanvas};
use crate::Rect;
use retinue_frame::sections::{LocalSection, SectionSource};
use retinue_render::Key;
use std::ops::{Deref, DerefMut};

#[cfg(test)]
mod tests;

/// Named local drawings for custom pixel-layout content. Layout and painter order
/// remain visible to the SDK; unchanged layers retain their recordings.
pub struct PixelLayers {
    canvas: PixelCanvas,
    size: (u32, u32),
    current: (Key, Rect),
    clip: Option<Rect>,
    alpha: u8,
    layers: Vec<Layer>,
    departures: Vec<Departure>,
}

#[derive(Clone, PartialEq)]
struct Layer {
    key: Key,
    bounds: Rect,
    drawing: DrawList,
    alpha: u8,
    clip: Option<Rect>,
}

#[derive(PartialEq)]
struct Departure {
    index: usize,
    key: Key,
    origin: (u32, u32),
    clip: Rect,
    alpha: u8,
}

#[derive(Default, PartialEq)]
pub struct LayeredDrawing {
    size: (u32, u32),
    layers: Vec<Layer>,
    clip: Option<Rect>,
    departures: Vec<Departure>,
}

impl SectionSource for LayeredDrawing {
    fn visit_sections(&self, mut visit: impl FnMut(LocalSection<'_>)) {
        let surface = Rect {
            width: self.size.0,
            height: self.size.1,
            ..Rect::default()
        };
        let clip = self.clip.map_or(surface, |c| surface.intersection(c));
        let mut exits = self.departures.iter().peekable();
        for index in 0..=self.layers.len() {
            while let Some(exit) = exits.next_if(|e| e.index == index) {
                visit(LocalSection {
                    key: exit.key,
                    origin: (exit.origin.0 as i32, exit.origin.1 as i32),
                    clip: clip.intersection(exit.clip),
                    opacity: exit.alpha,
                    ink: None,
                });
            }
            if let Some(l) = self.layers.get(index) {
                visit(LocalSection {
                    key: l.key,
                    origin: (l.bounds.x as i32, l.bounds.y as i32),
                    clip: l.clip.map_or(clip, |c| clip.intersection(c)),
                    opacity: l.alpha,
                    ink: Some(&l.drawing.0),
                });
            }
        }
    }
}

impl LayeredDrawing {
    /// Surface-space viewport. Changing it only updates placement, not layer programs.
    pub fn with_clip(mut self, clip: Option<Rect>) -> Self {
        self.clip = clip;
        self
    }
}

impl PixelLayers {
    pub fn new(size: (u32, u32)) -> Self {
        Self {
            canvas: PixelCanvas::new(1.0),
            size,
            current: (
                Key::new("canvas.background", 0),
                Rect {
                    width: size.0,
                    height: size.1,
                    ..Rect::default()
                },
            ),
            layers: Vec::new(),
            alpha: 255,
            clip: None,
            departures: Vec::new(),
        }
    }
    pub fn width(&self) -> u32 {
        self.size.0
    }
    pub fn height(&self) -> u32 {
        self.size.1
    }

    pub fn section(&mut self, key: Key, bounds: Rect) {
        self.flush();
        self.current = (key, bounds);
        self.alpha = 255;
        self.clip = None;
        self.canvas = PixelCanvas::at((bounds.x, bounds.y), 1.0);
    }

    /// Record at natural size, with the same presentation clip used for input.
    pub fn clipped_section(&mut self, key: Key, bounds: Rect, clip: Rect) {
        self.section(key, bounds);
        self.clip = Some(clip);
    }

    /// Place a previously published section without invoking its removed view.
    pub fn departing_section(&mut self, key: Key, origin: (u32, u32), clip: Rect) {
        self.departing_section_alpha(key, origin, clip, 255)
    }

    /// Composite all ink in the current section with one opacity.
    pub fn section_alpha(&mut self, alpha: u8) {
        self.alpha = alpha;
    }

    /// Record live ink or reuse the last recording for an exit. Returns the
    /// same screen clip for hit testing; an invisible entry has no live hits.
    pub fn presented_section(
        &mut self,
        key: Key,
        node: crate::motion::Presented,
        scale: f32,
        draw: impl FnOnce(&mut Self, Rect, Rect),
    ) {
        let bounds = node.recording_bounds(scale);
        let (_, clip) = node.pixels(self.size, scale);
        if node.live {
            self.clipped_section(key, bounds, clip);
            self.section_alpha(node.opacity);
            draw(
                self,
                bounds,
                if node.opacity == 0 {
                    Rect::default()
                } else {
                    clip
                },
            );
        } else {
            self.departing_section_alpha(key, (bounds.x, bounds.y), clip, node.opacity);
        }
    }

    pub fn departing_section_alpha(&mut self, key: Key, origin: (u32, u32), clip: Rect, alpha: u8) {
        self.flush();
        if !clip.is_empty() {
            self.departures.push(Departure {
                index: self.layers.len(),
                key,
                origin,
                clip,
                alpha,
            });
        }
    }

    fn flush(&mut self) {
        if !self.canvas.commands.is_empty() {
            self.layers.push(Layer {
                key: self.current.0,
                bounds: self.current.1,
                drawing: std::mem::take(&mut self.canvas.commands).into(),
                alpha: self.alpha,
                clip: self.clip,
            });
        }
    }

    pub fn finish(mut self) -> LayeredDrawing {
        self.flush();
        LayeredDrawing {
            size: self.size,
            layers: self.layers,
            clip: None,
            departures: self.departures,
        }
    }
}

impl Deref for PixelLayers {
    type Target = PixelCanvas;
    fn deref(&self) -> &Self::Target {
        &self.canvas
    }
}
impl DerefMut for PixelLayers {
    fn deref_mut(&mut self) -> &mut Self::Target {
        &mut self.canvas
    }
}
