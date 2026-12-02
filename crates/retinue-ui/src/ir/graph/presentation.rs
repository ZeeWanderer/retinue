use super::*;
use crate::{
    Bounds, Rect,
    authoring::View,
    environment::Environment,
    input::HitRegion,
    motion::{PresentationScope, Presented},
};
use retinue_render::{
    Command, OpacityGroup, PaintFrame, PaintInstance, PaintKey, PaintProgram, ProgramStore,
};
use std::{sync::Arc, time::Instant};

/// Opt-in final projection. The accepted scene stays the sole owner of layout,
/// handlers and observations. Unanimated graphs never construct this state.
#[derive(Default)]
struct Ink {
    sources: Map<Key, PaintProgram>,
    images: Map<Key, (retinue_render::ProgramId, Arc<OpacityGroup>)>,
    store: ProgramStore,
}
pub(super) struct Presentation {
    pub scope: PresentationScope,
    output: PaintFrame,
    active: bool,
    targets: crate::motion::Targets,
    parents: Map<Key, Option<Key>>,
    ink: Ink,
}
impl InstanceGraph {
    pub(crate) fn published_topology(&self) -> u64 {
        self.published_topology
    }

    /// Walk published mount edges, including roots temporarily hidden from the
    /// scene. Static descendants already inherit the placement of their root.
    pub(crate) fn replacement_origins(&self, out: &mut Map<Key, Key>) -> Result<()> {
        out.clear();
        for (&instance, &outlet) in &self.parents {
            let mut next = Some(outlet);
            let mut inner = None;
            while let Some(parent) = next {
                let pool = self.pool(parent.instance)?;
                let kind = pool.structure(parent.instance)?.nodes[parent.local.0 as usize].kind;
                if kind.materialized() {
                    break;
                }
                if kind == Kind::Replacement {
                    let slot = pool.key(parent.instance, parent.local)?;
                    if let Some(inner) = inner.replace(slot) {
                        out.insert(inner, slot);
                    } else {
                        let child = self.pool(instance)?;
                        let structure = child.structure(instance)?;
                        for &root in structure.roots() {
                            if structure.nodes[root.0 as usize].kind.materialized() {
                                out.insert(child.key(instance, root)?, slot);
                            }
                        }
                    }
                }
                next = self.parent(parent);
            }
        }
        Ok(())
    }

    pub(crate) fn presentation_revision(&self) -> (u64, u64, u64) {
        (
            self.published,
            self.scene.input_revision(),
            self.scene.frame().generation(),
        )
    }
    pub(crate) fn capture_presentation(&self, cx: &crate::authoring::ViewContext<'_>) {
        if let Some(p) = &self.presentation {
            p.scope.capture(cx);
        }
    }
    pub(crate) fn capture_presentation_name(
        &self,
        key: Key,
        cx: &crate::authoring::ViewContext<'_>,
    ) {
        if let Some(p) = &self.presentation {
            p.scope.capture_name(key, cx);
        }
    }
    /// Animate named ink groups and the placement of surviving views, independent
    /// of the layout algorithm. Names passed here must be unique in this graph.
    pub fn with_structural_view(
        view: impl View,
        environment: Environment,
        groups: impl IntoIterator<Item = Key>,
    ) -> Result<Self> {
        Self::with_presentation(view, environment, PresentationScope::new(groups))
    }
    /// Mount ordinary authored content with explicit ink effects.
    pub fn with_presentation(
        view: impl View,
        environment: Environment,
        scope: PresentationScope,
    ) -> Result<Self> {
        let mut graph = Self::with_root_view(view, environment)?;
        graph.presentation = Some(Box::new(Presentation {
            scope,
            output: Default::default(),
            active: false,
            targets: Default::default(),
            parents: Default::default(),
            ink: Default::default(),
        }));
        Ok(graph)
    }
    pub(super) fn advance_presented(
        &mut self,
        size: (u32, u32),
        scale: f32,
        time: Option<FrameTime>,
        execution: Option<&LayoutExecution>,
    ) -> Result<Update> {
        let mut update = self.advance_inner(size, scale, time, execution)?;
        if let Ok(Poll::Ready(logical)) = &mut update.completion
            && let Some(mut p) = self.presentation.take()
        {
            let result = p.update(self, time.map_or_else(Instant::now, |t| t.instant));
            self.presentation = Some(p);
            let (damage, input) = result?;
            *logical = std::mem::take(logical).union(damage);
            update.work.input_updates += usize::from(input);
        }
        Ok(update)
    }
}
impl Presentation {
    pub fn frame(&self) -> Option<&PaintFrame> {
        self.active.then_some(&self.output)
    }
    fn update(&mut self, graph: &mut InstanceGraph, now: Instant) -> Result<(Damage, bool)> {
        let scene = graph.scene();
        let frame = scene.frame();
        let size = frame.size();
        let scale = frame.scale();
        let changed = self.targets.refresh(graph, true)?;
        if !changed && !self.active {
            return Ok((Damage::None, false));
        }
        let targets = &self.targets.geometry;
        let nodes = self.scope.project_targets(
            &self.targets,
            now,
            graph.clock.as_ref().is_none_or(|c| c.motion),
        );
        let live: Map<_, _> = nodes
            .iter()
            .filter(|n| n.live)
            .map(|n| (n.key, n))
            .collect();
        let keyed: Map<_, _> = nodes.iter().map(|n| (n.key, n)).collect();
        let mut children: Map<Option<Key>, Vec<Key>> = Map::default();
        for n in &nodes {
            // An unnamed structural parent may itself have been unmounted.
            // Its nearest surviving (or already retained) ancestor owns this exit.
            let mut parent = n.parent;
            while let Some(p) = parent
                && !keyed.contains_key(&p)
            {
                parent = self.parents.get(&p).copied().flatten();
            }
            children.entry(parent).or_default().push(n.key);
        }
        let mut regions = Vec::with_capacity(targets.len());
        let mut enabled = Map::default();
        for g in targets {
            let n = live[&g.key];
            let visible = n.opacity != 0 && g.parent.is_none_or(|k| enabled[&k]);
            enabled.insert(g.key, visible);
            regions.push(HitRegion {
                bounds: n.bounds,
                clip: if visible { n.clip } else { Bounds::default() },
            });
        }
        let mut paints = Map::default();
        for source in frame.instances() {
            let key = *self
                .targets
                .names
                .get(&source.key)
                .ok_or("paint instance lacks structural geometry")?;
            let n = live[&key];
            let pos = n.bounds.pixels(scale);
            let (_, clip) = n.pixels(size, scale);
            let mut instance = source.clone();
            instance.set_pixels((pos.x, pos.y), clip);
            paints.insert(key, instance);
        }
        let mut forest = Forest {
            children: &children,
            nodes: &keyed,
            paints: &mut paints,
            scale,
            size,
            scope: &self.scope,
            changed,
            generation: frame.generation(),
            ink: &mut self.ink,
        };
        let mut projected = Vec::new();
        forest.emit(None, &mut projected)?;
        let moving = self.scope.next_deadline().is_some();
        let damage = if moving {
            self.output.replace(size, scale, projected, vec![])?
        } else if self.active {
            self.output.replace(
                size,
                scale,
                frame.instances().to_vec(),
                frame.groups().to_vec(),
            )?
        } else {
            Damage::None
        };
        // No duplicate frame or raster stays resident at rest. Keep only the
        // inexpensive source programs needed if a selected group is removed.
        if !moving {
            self.output = PaintFrame::default();
            self.ink.images.clear();
        }
        self.ink.sources.retain(|k, _| keyed.contains_key(k));
        self.ink
            .images
            .retain(|k, _| keyed.get(k).is_some_and(|n| n.opacity < 255));
        let mut parents: Map<_, _> = targets.iter().map(|g| (g.key, g.parent)).collect();
        for n in nodes.iter().filter(|n| !n.live) {
            let mut next = Some(n.key);
            while let Some(key) = next
                && !parents.contains_key(&key)
            {
                next = self.parents.get(&key).copied().flatten();
                parents.insert(key, next);
            }
        }
        self.parents = parents;
        self.active = moving;
        Ok((damage, graph.present_input(&regions, &self.targets.slots)))
    }
}
struct Forest<'a> {
    children: &'a Map<Option<Key>, Vec<Key>>,
    nodes: &'a Map<Key, &'a Presented>,
    paints: &'a mut Map<Key, PaintInstance>,
    scale: f32,
    size: (u32, u32),
    scope: &'a PresentationScope,
    changed: bool,
    generation: u64,
    ink: &'a mut Ink,
}
impl Forest<'_> {
    fn emit(&mut self, parent: Option<Key>, out: &mut Vec<PaintInstance>) -> Result<()> {
        let Some(keys) = self.children.get(&parent) else {
            return Ok(());
        };
        for &key in keys {
            let n = *self.nodes[&key];
            let start = out.len();
            if n.live {
                if let Some(own) = self.paints.remove(&key) {
                    out.push(own);
                }
                self.emit(Some(key), out)?;
            }
            if !self.scope.is_group(key) {
                continue;
            }
            let b = n.bounds.pixels(self.scale);
            let (_, clip) = n.pixels(self.size, self.scale);
            let local = |x: i32, y: i32| {
                (
                    (x as f32 - b.x as f32) / self.scale,
                    (y as f32 - b.y as f32) / self.scale,
                )
            };
            let id = PaintKey::new(key, self.generation);
            if n.live && (self.changed || n.opacity < 255 || !self.ink.sources.contains_key(&key)) {
                let mut commands = Vec::new();
                for layer in &out[start..] {
                    if layer.program.analysis().effects.barrier {
                        return Err("structural opacity cannot contain external ink");
                    }
                    let placed = Command::Translate {
                        offset: local(layer.origin().0, layer.origin().1),
                        commands: layer.program.commands().clone(),
                    };
                    if layer.clip() == clip {
                        commands.push(placed);
                    } else {
                        let Rect {
                            x,
                            y,
                            width,
                            height,
                        } = layer.clip();
                        let (x, y) = local(x as i32, y as i32);
                        commands.push(Command::Clip {
                            bounds: Bounds::new(
                                x,
                                y,
                                width as f32 / self.scale,
                                height as f32 / self.scale,
                            ),
                            commands: vec![placed].into(),
                        });
                    }
                }
                let source = self.ink.store.compile(
                    id,
                    (n.bounds.width, n.bounds.height),
                    self.scale,
                    Arc::new(commands),
                );
                self.ink.sources.insert(key, source);
            }
            if !n.live || n.opacity < 255 {
                out.truncate(start);
                let Some(source) = self.ink.sources.get(&key) else {
                    continue;
                };
                let program = if n.opacity == 255 {
                    source.clone()
                } else {
                    if self
                        .ink
                        .images
                        .get(&key)
                        .is_none_or(|(id, _)| *id != source.id())
                    {
                        self.ink
                            .images
                            .insert(key, (source.id(), OpacityGroup::new(source.clone())?));
                    }
                    let group = self.ink.images[&key].1.clone();
                    self.ink.store.compile(
                        id,
                        source.size(),
                        self.scale,
                        Arc::new(vec![Command::Composite {
                            group,
                            alpha: n.opacity,
                        }]),
                    )
                };
                out.push(PaintInstance::new(key, program, (b.x, b.y), clip));
            }
        }
        Ok(())
    }
}
