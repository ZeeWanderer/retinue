use super::*;
#[cfg(test)]
mod tests;
use retinue_frame::sections::Sections;
use retinue_render::ink::text::FontBindings;
use retinue_ui::motion::{MotionBox, PresentationScope};
use std::time::{Duration, Instant};

pub(crate) struct Direct {
    fonts: FontBindings,
    inputs: Option<EvaluateView>,
    viewport: (u32, u32),
    boxes: Vec<MotionBox>,
    motion: PresentationScope,
}
impl Default for Direct {
    fn default() -> Self {
        Self {
            fonts: Default::default(),
            inputs: None,
            viewport: (0, 0),
            boxes: Vec::new(),
            motion: PresentationScope::new([Node::SearchBranch.into(), Node::ResultsBranch.into()]),
        }
    }
}
#[derive(Default)]
pub(crate) struct Page {
    pub sections: std::sync::Arc<Sections>,
    #[cfg(test)]
    hits: Vec<Hit>,
}
impl Page {
    #[cfg(test)]
    pub fn hit(&self, x: f64, y: f64) -> Option<Target> {
        self.hits
            .iter()
            .rev()
            .find(|h| h.rect.contains(x, y))
            .map(|h| h.target)
    }
}
impl Direct {
    pub(super) fn layout(
        &mut self,
        next: EvaluateView,
        size: (u32, u32),
        clock: Option<Instant>,
        animate: bool,
    ) -> Layout {
        let animation = next.animation(self.inputs.as_ref().is_some_and(|v| v.expanded));
        if self.viewport != size || self.inputs.as_ref() != Some(&next) {
            self.viewport = size;
            let clip = retinue_ui::Bounds::new(0., 0., size.0 as f32, size.1 as f32);
            self.boxes.clear();
            next.direct_body().visit(&mut |key, parent, layout| {
                self.boxes.push(MotionBox {
                    key,
                    parent,
                    layout,
                    clip,
                    clip_axes: (false, false),
                })
            });
            self.inputs = Some(next);
        }
        let t = retinue_ui::state::Transaction {
            animation,
            disables_animations: clock.is_none() || !animate,
        };
        Layout(
            self.motion.sample_layout(
                &self.boxes,
                t,
                clock.unwrap_or_else(Instant::now),
                Duration::from_millis(16),
            ),
            size,
        )
    }
    pub(super) fn dismiss(&mut self, art: &mut PanelArtwork) -> Page {
        self.inputs = None;
        self.boxes.clear();
        self.motion.reset();
        art.reveal = Default::default();
        art.prediction_since = None;
        Page::default()
    }
    #[cfg(test)]
    pub(super) fn resolve(
        &mut self,
        art: &mut PanelArtwork,
        render: Frame,
        model: &EvaluateModel,
        input: &Interaction,
        now: Instant,
        displayed: Option<&Page>,
    ) -> Result<Page, String> {
        self.resolve_at(art, render, model, input, Some(now), displayed)
    }
    /// With no animation clock, produce settled geometry for still captures.
    pub(crate) fn resolve_at(
        &mut self,
        art: &mut PanelArtwork,
        render: Frame,
        model: &EvaluateModel,
        input: &Interaction,
        clock: Option<Instant>,
        displayed: Option<&Page>,
    ) -> Result<Page, String> {
        let size = render.size;
        let drawing = if input.settings.is_some()
            || input.has_modal()
            || input.hud_visible()
            || input.notice.is_some()
        {
            if self.inputs.is_some() {
                self.dismiss(art);
            }
            art.record_quick(render, input, model)
        } else {
            let (s, origin) = render.placement(
                input.position,
                model.action == ItemAction::Inspect || model.finder.is_some(),
            );
            let rows = art.rows(model, s);
            let two = model
                .item()
                .is_some_and(|item| !item.name.is_empty() && item.name != item.base);
            let next = art.describe(
                size,
                origin,
                s,
                &rows,
                input.item_offset(rows.len()),
                two,
                model,
            );
            let animate = (model.evaluation.is_some() || model.catalog().is_some())
                && art.reveal.has_item_on(size, s);
            let layout = self.layout(next, size, clock, animate);
            art.record_artwork(render, model, input, s, &rows, &layout, clock)?
        };
        Ok(Page {
            sections: std::sync::Arc::new(Sections::resolve(
                drawing,
                displayed.map(|p| p.sections.as_ref()),
                &mut self.fonts,
            )),
            #[cfg(test)]
            hits: Vec::new(),
        })
    }
}

/// Geometry and input advance against the last panel the
/// compositor accepted, never a prepared frame lost to resize or unmapping.
#[derive(Default)]
pub(crate) struct Live {
    direct: Direct,
    accepted: Option<Page>,
    pending: Option<Page>,
    geometry: CandidateGeometry,
}

/// Candidate geometry stays off the input path until surface acceptance.
/// Swap the hit vectors rather than cloning them for every pointer update.
#[derive(Default)]
struct CandidateGeometry {
    hits: Vec<Hit>,
    panel: Rect,
    bounds: Rect,
    editor_bounds: Option<Rect>,
    item_rows: usize,
    visible_listings: usize,
    visible_options: usize,
    listing_bar: Option<results::ListingBar>,
    listing_actions: Vec<(Target, String)>,
    offer_window: Option<(crate::presentation::offers::List, usize, usize)>,
    offer_placement: Option<crate::presentation::offers::window::Placement>,
    note_scroll_max: usize,
    scale: f32,
}
impl CandidateGeometry {
    fn swap(&mut self, art: &mut PanelArtwork) {
        use std::mem::swap;
        swap(&mut self.hits, &mut art.hits);
        swap(&mut self.bounds, &mut art.bounds);
        swap(&mut self.panel, &mut art.panel);
        swap(&mut self.editor_bounds, &mut art.editor_bounds);
        swap(&mut self.item_rows, &mut art.item_rows);
        swap(&mut self.visible_listings, &mut art.visible_listings);
        swap(&mut self.visible_options, &mut art.visible_options);
        swap(&mut self.listing_bar, &mut art.listing_bar);
        swap(&mut self.listing_actions, &mut art.listing_actions);
        swap(&mut self.offer_window, &mut art.offer_window);
        swap(&mut self.offer_placement, &mut art.offer_placement);
        swap(&mut self.note_scroll_max, &mut art.note_scroll_max);
        swap(&mut self.scale, &mut art.scale);
    }
}
impl Live {
    #[cfg(test)]
    pub fn prepare(
        &mut self,
        art: &mut PanelArtwork,
        frame: Frame,
        model: &EvaluateModel,
        input: &Interaction,
        now: Instant,
    ) -> Result<Damage, String> {
        self.prepare_scene(art, frame, model, input, now)?;
        let page = self.pending.as_ref().unwrap();
        Ok(self
            .accepted
            .as_ref()
            .map_or(Damage::Full, |p| p.sections.changes(&page.sections)))
    }
    pub fn prepare_scene(
        &mut self,
        art: &mut PanelArtwork,
        frame: Frame,
        model: &EvaluateModel,
        input: &Interaction,
        now: Instant,
    ) -> Result<(), String> {
        self.prepare_scene_at(art, frame, model, input, Some(now))
    }
    pub(super) fn prepare_scene_at(
        &mut self,
        art: &mut PanelArtwork,
        frame: Frame,
        model: &EvaluateModel,
        input: &Interaction,
        clock: Option<Instant>,
    ) -> Result<(), String> {
        self.geometry.swap(art);
        let page = self
            .direct
            .resolve_at(art, frame, model, input, clock, self.accepted.as_ref());
        self.geometry.swap(art);
        let page = page?;
        self.pending = Some(page);
        Ok(())
    }
    pub fn scene(&self) -> Result<std::sync::Arc<Sections>, String> {
        self.pending
            .as_ref()
            .map(|p| p.sections.clone())
            .ok_or_else(|| "Evaluate frame was not prepared".into())
    }
    #[cfg(test)]
    pub(super) fn accepted_sections(&self) -> Option<&std::sync::Arc<Sections>> {
        self.accepted.as_ref().map(|page| &page.sections)
    }
    pub fn has_pending_effects(&self) -> bool {
        self.pending.is_some() && self.accepted.is_some()
    }
    pub fn pointer_regions(&self, art: &PanelArtwork) -> Vec<Rect> {
        if self.pending.is_some() {
            std::iter::once(self.geometry.panel)
                .chain(self.geometry.hits.iter().map(|h| h.rect))
                .filter(|rect| rect.width > 0 && rect.height > 0)
                .collect()
        } else {
            art.pointer_regions()
        }
    }
    pub fn presented(&mut self, art: &mut PanelArtwork) {
        if let Some(page) = self.pending.take() {
            let changed = art.input_scale != self.geometry.scale || art.hits != self.geometry.hits;
            self.geometry.swap(art);
            if changed {
                art.publish_hits(art.scale);
            }
            self.accepted = Some(page);
        }
    }
    pub fn deadline(&self, art: &PanelArtwork) -> Option<Instant> {
        art.reveal
            .next
            .into_iter()
            .chain(self.direct.motion.next_deadline())
            .min()
    }
    pub fn clear(&mut self, art: &mut PanelArtwork) {
        if self.accepted.is_some() || self.pending.is_some() {
            self.direct.dismiss(art);
            self.accepted = None;
            self.pending = None;
            self.geometry = CandidateGeometry {
                scale: art.scale,
                ..Default::default()
            };
            self.geometry.swap(art);
            art.publish_hits(art.scale);
        }
    }
}
