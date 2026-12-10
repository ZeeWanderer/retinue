//! Owner-local text preparation. An epoch leases glyphs, not the paragraph
//! that can be re-laid out for the next width. Paint color and world origin
//! are inputs to issue and are not part of shaping identity.
use crate::drawing::text::{Paragraph, TextAlignment, TextStyle};
use retinue_render::{
    Key,
    ink::text::{BoundRun, FontBindings},
    painter::PainterError,
    text::{Font, GlyphRun, TextError},
};
use std::{collections::HashMap, sync::Arc};

struct Slot {
    text: Arc<str>,
    face: Font,
    size: f32,
    paragraph: Paragraph,
    native: Option<(Arc<[GlyphRun]>, Arc<[BoundRun]>)>,
    seen: bool,
}

#[derive(Default)]
pub struct TextSlots {
    slots: HashMap<Key, Slot>,
}

pub struct TextPass<'a> {
    slots: &'a mut TextSlots,
    fonts: &'a mut FontBindings,
}

pub struct MeasuredText {
    pub height: f32,
    pub runs: Result<Arc<[BoundRun]>, PainterError>,
}

impl TextSlots {
    /// Called when the authored collection is measured, not on every frame.
    pub fn measure<'a>(&'a mut self, fonts: &'a mut FontBindings) -> TextPass<'a> {
        TextPass { slots: self, fonts }
    }
}

impl Drop for TextPass<'_> {
    fn drop(&mut self) {
        self.slots.slots.retain(|_, s| std::mem::take(&mut s.seen));
    }
}

impl TextPass<'_> {
    pub fn layout(
        &mut self,
        key: Key,
        text: &Arc<str>,
        style: &TextStyle,
        width: f32,
        align: TextAlignment,
    ) -> Result<MeasuredText, TextError> {
        let face = style.font.native();
        let create = || Slot {
            text: text.clone(),
            face: face.clone(),
            size: style.size,
            paragraph: Paragraph::new(text.clone(), style, None),
            native: None,
            seen: false,
        };
        let slot = self.slots.slots.entry(key).or_insert_with(create);
        if slot.face != face || slot.size != style.size || slot.text != *text {
            *slot = create();
        }
        slot.seen = true;
        let layout = slot.paragraph.layout(width, align)?;
        let runs = layout.shaped().shared_runs();
        let height = layout.size.height;
        if let Some((prior, bound)) = &slot.native
            && (Arc::ptr_eq(prior, &runs) || prior == &runs)
        {
            return Ok(MeasuredText {
                height,
                runs: Ok(bound.clone()),
            });
        }
        let bound: Result<Arc<[_]>, _> = runs.iter().map(|r| self.fonts.bind(r)).collect();
        if let Ok(lease) = &bound {
            slot.native = Some((runs, lease.clone()));
        }
        Ok(MeasuredText {
            height,
            runs: bound,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn proposals_retain_glyphs_but_wrap_and_replacement_publish_new_ink() {
        let mut slots = TextSlots::default();
        let mut fonts = FontBindings::default();
        let mut style = TextStyle::default();
        let key = Key::new("label", 7);
        let text: Arc<str> = "a row of words that wraps".into();
        let layout = |slots: &mut TextSlots,
                      fonts: &mut FontBindings,
                      value: &Arc<str>,
                      s: &TextStyle,
                      width| {
            let measured = slots
                .measure(fonts)
                .layout(key, value, s, width, TextAlignment::Leading)
                .unwrap();
            (measured.height, measured.runs.unwrap())
        };
        let (h, wide) = layout(&mut slots, &mut fonts, &text, &style, 600.);
        style.color = retinue_render::Color::rgb(0x112233);
        let (_, near) = layout(&mut slots, &mut fonts, &text, &style, 590.);
        assert!(Arc::ptr_eq(&wide, &near));
        let (wrapped, narrow) = layout(&mut slots, &mut fonts, &text, &style, 35.);
        assert!(wrapped > h && !Arc::ptr_eq(&wide, &narrow));
        let (_, other) = layout(&mut slots, &mut fonts, &"replacement".into(), &style, 590.);
        assert!(!Arc::ptr_eq(&near, &other));
        drop(slots.measure(&mut fonts));
        assert!(slots.slots.is_empty());
        assert!(!wide.is_empty(), "old accepted epoch still owns its run");
    }
}
