use super::{Layer, LayeredDrawing};
use crate::{Key, Rect};
use retinue_render::{
    CacheHint, CachePolicy, OptimizationContext, PaintFrame, PaintGroup, PaintInstance, PaintKey,
    PaintProgram, PaintUpdate, PlacementUpdate, ProgramStore, damage::Damage,
};
use rustc_hash::FxHashMap;

#[derive(Default)]
pub(crate) struct PixelFrame {
    pub frame: PaintFrame,
    previous: LayeredDrawing,
    programs: ProgramStore,
    fading: FxHashMap<
        Key,
        (
            retinue_render::ProgramId,
            std::sync::Arc<retinue_render::OpacityGroup>,
        ),
    >,
}

fn same_content(a: &Layer, b: &Layer) -> bool {
    a.bounds.width == b.bounds.width && a.bounds.height == b.bounds.height && a.drawing == b.drawing
}

impl PixelFrame {
    pub fn update(
        &mut self,
        mut next: LayeredDrawing,
        size: (u32, u32),
    ) -> Result<Damage, &'static str> {
        if next.size != size {
            return Err("pixel recording size differs from surface");
        }
        let surface = Rect {
            width: size.0,
            height: size.1,
            ..Rect::default()
        };
        let clip = next.clip.map_or(surface, |r| surface.intersection(r));
        let effective_clip =
            |layer: &Layer| layer.clip.map_or(clip, |local| clip.intersection(local));
        if self.frame.size() == size {
            // The last published frame already owns the program. Reuse that same layer
            // and key in painter order; subsequent ticks change only its placement clip.
            for departure in next.departures.drain(..).rev() {
                if let Some((old, instance)) = self
                    .previous
                    .layers
                    .iter()
                    .zip(self.frame.instances())
                    .find(|(l, _)| l.key == departure.key)
                    && !instance.program.analysis().effects.barrier
                {
                    let mut layer = old.clone();
                    (layer.bounds.x, layer.bounds.y) = departure.origin;
                    layer.clip = Some(departure.clip);
                    layer.alpha = departure.alpha;
                    next.layers.insert(departure.index, layer);
                }
            }
        } else {
            next.departures.clear();
        }
        let same_topology = self.frame.size() == size
            && next.layers.len() == self.previous.layers.len()
            && next
                .layers
                .iter()
                .zip(&self.previous.layers)
                .all(|(a, b)| a.key == b.key && a.hint == b.hint);
        let generation = self.frame.generation() + 1;
        self.fading
            .retain(|key, _| next.layers.iter().any(|l| l.key == *key && l.alpha < 255));
        let mut compile = |layer: &Layer| -> Result<PaintProgram, &'static str> {
            let key = PaintKey::new(layer.key, generation);
            let size = (layer.bounds.width as f32, layer.bounds.height as f32);
            let source = self.programs.compile(
                PaintKey::new(layer.key, generation),
                (layer.bounds.width as f32, layer.bounds.height as f32),
                1.0,
                layer.drawing.0.clone(),
            );
            if layer.alpha == 255 {
                return Ok(source);
            }
            let group = match self.fading.get(&layer.key) {
                Some((id, group)) if *id == source.id() => group.clone(),
                _ => {
                    let id = source.id();
                    let group = retinue_render::OpacityGroup::new(source)?;
                    self.fading.insert(layer.key, (id, group.clone()));
                    group
                }
            };
            Ok(self.programs.compile(
                key,
                size,
                1.,
                std::sync::Arc::new(vec![retinue_render::Command::Composite {
                    group,
                    alpha: layer.alpha,
                }]),
            ))
        };
        let origin = |layer: &Layer| -> Result<_, &'static str> {
            Ok((
                i32::try_from(layer.bounds.x).map_err(|_| "layer x exceeds paint coordinates")?,
                i32::try_from(layer.bounds.y).map_err(|_| "layer y exceeds paint coordinates")?,
            ))
        };
        let damage = if same_topology {
            let mut paints = Vec::new();
            let mut moves = Vec::new();
            for (index, (old, layer)) in self.previous.layers.iter().zip(&next.layers).enumerate() {
                if !same_content(old, layer) || layer.alpha != old.alpha {
                    paints.push(PaintUpdate {
                        index,
                        program: compile(layer)?,
                        cache: CachePolicy::Never,
                    });
                }
                let clip = effective_clip(layer);
                if self.frame.instances()[index].clip() != clip
                    || (old.bounds.x, old.bounds.y) != (layer.bounds.x, layer.bounds.y)
                {
                    moves.push(PlacementUpdate {
                        index,
                        origin: origin(layer)?,
                        clip,
                    });
                }
            }
            if paints.is_empty() && moves.is_empty() {
                return Ok(Damage::None);
            }
            self.frame.patch_resolved(paints, moves, [])?
        } else {
            let prior: FxHashMap<_, _> = self
                .previous
                .layers
                .iter()
                .zip(self.frame.instances())
                .map(|(l, i)| (l.key, (l, &i.program)))
                .collect();
            let mut instances = Vec::with_capacity(next.layers.len());
            let mut groups = Vec::new();
            for (index, layer) in next.layers.iter().enumerate() {
                let program = prior
                    .get(&layer.key)
                    .filter(|(old, _)| same_content(old, layer) && old.alpha == layer.alpha)
                    .map_or_else(|| compile(layer), |(_, p)| Ok(PaintProgram::clone(p)))?;
                instances.push(PaintInstance::new(
                    layer.key,
                    program,
                    origin(layer)?,
                    effective_clip(layer),
                ));
                if layer.hint != CacheHint::Dynamic {
                    groups.push(PaintGroup {
                        key: layer.key,
                        instances: index..index + 1,
                        context: OptimizationContext::default().with(layer.hint),
                    });
                }
            }
            self.frame.replace(size, 1.0, instances, groups)?
        };
        self.previous = next;
        Ok(damage)
    }
}
