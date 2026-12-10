use super::*;
use retinue_frame::surface::{
    Drawn,
    repair::{Plan, Revision},
};
use retinue_render::{damage::Damage, work::Executor};
use std::num::NonZeroUsize;

impl Epoch {
    pub(super) fn changes(&self, next: &Self) -> Damage {
        if self.window != next.window
            || self.scale != next.scale
            || self.chrome != next.chrome
            || self.dialog != next.dialog
            || self.modal != next.modal
            || self.placement.chrome() != next.placement.chrome()
            || self.placement.0.map(|l| l.source) != next.placement.0.map(|l| l.source)
        {
            return Damage::Full;
        }
        let viewport = self.placement.viewport();
        let mut damage = Damage::None;
        if self.content != next.content || viewport != next.placement.viewport() {
            damage =
                Damage::rect(viewport.clip).union(Damage::rect(next.placement.viewport().clip));
            for scene in [self, next] {
                if let Some(thumb) = scene.chrome_layout().thumb() {
                    damage = damage.union(Damage::rect(scene.placement.chrome().visible(thumb)));
                }
            }
        }
        if self.interaction != next.interaction {
            let mut include = |action, enabled, bounds| {
                if self.interaction.button_state(action, enabled)
                    != next.interaction.button_state(action, enabled)
                {
                    damage = std::mem::take(&mut damage).union(Damage::rect(bounds));
                }
            };
            if self.content == next.content && viewport == next.placement.viewport() {
                for b in &self.content.0.controls {
                    include(b.action, b.enabled, viewport.visible(b.bounds.rect()));
                }
            }
            if self.modal.is_some() {
                for (action, bounds, enabled) in self.modal_buttons() {
                    include(action, enabled, self.placement.chrome().visible(bounds));
                }
            }
        }
        damage
    }
}

pub(super) fn draw(
    pool: &Executor,
    lanes: NonZeroUsize,
    plan: Plan<Epoch, Vec<u8>>,
) -> Drawn<Revision<Epoch>, Vec<u8>> {
    retinue_frame::control::joined(pool, lanes, plan, |epoch, region, bytes, workers| {
        let (w, h) = epoch.window.size;
        let mut p = Painter::hosted(&mut bytes[..w as usize * h as usize * 4], w, h, workers)?;
        p.repair(region);
        p.clear();
        epoch.paint(&mut p)?;
        p.finish()
    })
    .0
}
