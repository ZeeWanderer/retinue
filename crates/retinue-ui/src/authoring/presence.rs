use super::{Body, Canvas, Compiler, Frame, NodeSchema, Resolution, Select, ViewContext, ViewExt};
use crate::{
    Bounds, Key,
    drawing::DrawList,
    ir::{Handle, Kind, Local, Property, Result, Value},
    layout::{
        Available, Layout, LayoutAlgorithm, LayoutError, LayoutSize, Proposal, Subviews,
        clip::{Axis, ClipAxis},
    },
    runtime::ViewId,
    scene::Algorithm,
    transition::{Animation, Tween},
};
use rustc_hash::FxHashMap as Map;
use std::{cell::RefCell, rc::Rc};

// Ordinary decoration preserves the transition of the structural child.
macro_rules! forward_transition {
    ($child:ty, $field:ident) => {
        const TRANSITIONING: bool = <$child as Body>::TRANSITIONING;
        fn branch_transition(&self) -> Option<super::Transition> {
            self.$field.branch_transition()
        }
    };
}
pub(super) use forward_transition;

/// A layout transition for an inserted or removed child. The siblings see its
/// presented extent; its content is measured at natural size throughout.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Transition {
    effect: Effect,
    animation: Option<Animation>,
    name: Option<Key>,
}

#[derive(Clone, Copy, Debug, PartialEq)]
struct Effect {
    reveal: Option<Axis>,
    offset: (f32, f32),
}

impl Transition {
    pub const IDENTITY: Self = Self {
        effect: Effect {
            reveal: None,
            offset: (0., 0.),
        },
        animation: None,
        name: None,
    };
    pub const VERTICAL: Self = Self::reveal(Axis::Vertical);
    pub const HORIZONTAL: Self = Self::reveal(Axis::Horizontal);

    const fn reveal(axis: Axis) -> Self {
        Self {
            effect: Effect {
                reveal: Some(axis),
                ..Self::IDENTITY.effect
            },
            ..Self::IDENTITY
        }
    }
    /// Translate the content without changing the slot's reveal axis or extent.
    pub const fn offset(mut self, x: f32, y: f32) -> Self {
        self.effect.offset = (x, y);
        self
    }
    /// Override the timing inherited from the state mutation's transaction.
    pub const fn animation(mut self, animation: Animation) -> Self {
        self.animation = Some(animation);
        self
    }
    fn timing(self, inherited: Option<Animation>) -> Option<Animation> {
        if self.effect == Self::IDENTITY.effect {
            return None;
        }
        self.animation.or(inherited)
    }
    /// Publish the presentation slot for hosts that record their own ink.
    pub fn named(mut self, name: Key) -> Self {
        self.name = Some(name);
        self
    }
}

pub struct Transitioned<C>(pub(super) C, pub(super) Transition);
impl<C: Body> Body for Transitioned<C> {
    const TRANSITIONING: bool = true;
    fn branch_transition(&self) -> Option<Transition> {
        Some(self.1)
    }
    type Values = C::Values;
    const SCHEMA: NodeSchema = C::SCHEMA;
    const NODES: usize = C::NODES;
    fn bind<P: 'static, S: Select<P, Value = Self::Values>>(c: &mut Compiler<P>) {
        C::bind::<P, S>(c);
    }
    fn resolve(
        self,
        cx: &mut ViewContext<'_>,
        id: ViewId,
        r: &mut Resolution<'_>,
    ) -> Result<Self::Values> {
        self.0.resolve(cx, id, r)
    }
}

#[derive(Clone, Copy, PartialEq)]
struct Aperture {
    effect: Effect,
    progress: f32,
    name: Option<Key>,
}
impl Aperture {
    fn natural(self, p: Proposal) -> Proposal {
        match self.effect.reveal {
            Some(Axis::Vertical) => Proposal {
                height: Available::Ideal,
                ..p
            },
            Some(Axis::Horizontal) => Proposal {
                width: Available::Ideal,
                ..p
            },
            _ => p,
        }
    }
}
impl Layout for Aperture {
    type Cache = ();
    fn measure(
        &self,
        p: Proposal,
        children: &mut Subviews<'_, '_>,
        _: &mut (),
    ) -> std::result::Result<LayoutSize, LayoutError> {
        let mut natural = children.measure(0, self.natural(p))?;
        match self.effect.reveal {
            Some(Axis::Vertical) => natural.height *= self.progress,
            Some(Axis::Horizontal) => natural.width *= self.progress,
            _ => {}
        }
        Ok(natural)
    }
    fn place(
        &self,
        b: Bounds,
        children: &mut Subviews<'_, '_>,
        _: &mut (),
    ) -> std::result::Result<(), LayoutError> {
        let n = children.measure(0, self.natural(Proposal::bounded(b.width, b.height)))?;
        children.place(0, Bounds::new(b.x, b.y, n.width, n.height))
    }
}
impl Body for Aperture {
    type Values = Self;
    const SCHEMA: NodeSchema = NodeSchema {
        kind: Kind::Layout,
        children: &[NodeSchema {
            kind: Kind::Layout,
            children: &[NodeSchema {
                kind: Kind::Slot,
                children: &[],
            }],
        }],
    };
    const NODES: usize = 3;
    fn bind<P: 'static, S: Select<P, Value = Self>>(c: &mut Compiler<P>) {
        let node = c.node();
        c.bind::<S>(node, Property::Layout, |v, _, _| {
            Value::Layout(
                taffy::Style {
                    flex_shrink: 0.0,
                    ..Default::default()
                },
                Algorithm::Custom(LayoutAlgorithm::new(*v)),
            )
        });
        c.bind::<S>(node, Property::Clip, |v, _, _| {
            Value::Clip(v.effect.reveal.is_some() && v.progress < 1.0)
        });
        c.bind::<S>(node, Property::LayoutValues, |v, _, _| {
            Value::LayoutValues(match v.effect.reveal {
                Some(a) => crate::layout::values::LayoutValues::default().with::<ClipAxis>(Some(a)),
                _ => Default::default(),
            })
        });
        let natural = c.node();
        c.bind::<S>(natural, Property::Offset, |v, _, _| {
            let (x, y) = v.effect.offset;
            Value::Offset(((1.0 - v.progress) * x, (1.0 - v.progress) * y))
        });
        c.bind::<S>(natural, Property::Name, |v, _, _| Value::Name(v.name));
        c.node();
    }
    fn resolve(self, _: &mut ViewContext<'_>, _: ViewId, _: &mut Resolution<'_>) -> Result<Self> {
        Ok(self)
    }
}

struct Child {
    spec: Option<Transition>,
    track: Tween<f32>,
    shell: Option<Handle>,
    // Set only on a live-to-removed edge. Geometry-only hosts have no local ink.
    exit: Option<(Option<DrawList>, LayoutSize)>,
}
#[derive(Default)]
struct Slot {
    mounted: bool,
    revision: u64,
    order: Vec<Key>,
    children: Map<Key, Child>,
}

impl Resolution<'_> {
    pub(super) fn reconcile<B: Body>(
        &mut self,
        cx: &mut ViewContext<'_>,
        id: ViewId,
        children: Vec<(Key, B)>,
        participating: bool,
    ) -> Result<()> {
        if !participating {
            return if children.is_empty() {
                self.clear(id)
            } else {
                self.children(cx, id, children)
            };
        }
        self.present(cx, id, children, |r, cx, port, _, body| {
            let spec = body.branch_transition();
            r.children(cx, port, vec![(Key::from("presence.live"), body)])?;
            Ok(spec)
        })
    }

    pub(super) fn present<T>(
        &mut self,
        cx: &mut ViewContext<'_>,
        id: ViewId,
        children: Vec<(Key, T)>,
        mount: impl FnMut(
            &mut Resolution<'_>,
            &mut ViewContext<'_>,
            ViewId,
            Key,
            T,
        ) -> Result<Option<Transition>>,
    ) -> Result<()> {
        let slot = cx.scoped(id, |cx| {
            cx.owned_property::<Slot, _>("presentation", || Rc::new(RefCell::new(Slot::default())))
        });
        slot.borrow_mut().resolve(self, cx, id, children, mount)
    }
}

impl Slot {
    fn resolve<T>(
        &mut self,
        r: &mut Resolution<'_>,
        cx: &mut ViewContext<'_>,
        id: ViewId,
        children: Vec<(Key, T)>,
        mut mount_live: impl FnMut(
            &mut Resolution<'_>,
            &mut ViewContext<'_>,
            ViewId,
            Key,
            T,
        ) -> Result<Option<Transition>>,
    ) -> Result<()> {
        if self.revision != r.graph.discard_revision {
            *self = Self {
                revision: r.graph.discard_revision,
                ..Default::default()
            };
        }
        let mut live = Map::default();
        let mut keys = Vec::with_capacity(children.len());
        for (key, body) in children {
            keys.push(key);
            if live.insert(key, body).is_some() {
                return Err("duplicate collection key");
            }
        }
        // Keep departures immediately before their next surviving old sibling.
        // Reordering live keys alone never constitutes an insertion.
        let mut before: Map<Option<Key>, Vec<Key>> = Map::default();
        let mut next = None;
        for key in self.order.drain(..).rev() {
            if live.contains_key(&key) {
                next = Some(key)
            } else {
                before.entry(next).or_default().push(key);
            }
        }
        let mut samples = Vec::new();
        for key in keys.into_iter().map(Some).chain([None]) {
            for gone in before.remove(&key).into_iter().flatten().rev() {
                let child = self.children.get_mut(&gone).unwrap();
                let progress = cx.sample_track(&mut child.track, 0.0, |t| {
                    child.spec.and_then(|s| s.timing(t))
                });
                if progress == 0.0 {
                    self.children.remove(&gone);
                    continue;
                }
                if child.exit.is_none() {
                    let natural = r.graph.key(child.shell.unwrap(), Local(1))?;
                    child.exit = r.graph.scene().departing_ink(natural);
                    if child.exit.is_none() {
                        self.children.remove(&gone);
                        continue;
                    }
                }
                self.order.push(gone);
                samples.push(Some(progress));
            }
            if let Some(key) = key {
                let child = self.children.entry(key).or_insert_with(|| Child {
                    spec: None,
                    track: Tween::new(if self.mounted { 0.0 } else { 1.0 }),
                    shell: None,
                    exit: None,
                });
                child.exit = None;
                samples.push(None);
                self.order.push(key);
            }
        }
        self.mounted = true;
        let template = r.graph.body_template::<Aperture>()?;
        let handles = r.graph.instances(
            r.owner,
            Local((id.0 - r.base.0) as u32),
            &self.order,
            template,
            || None,
        )?;
        for ((&key, progress), handle) in self.order.iter().zip(samples).zip(handles) {
            let child = self.children.get_mut(&key).unwrap();
            child.shell = Some(handle);
            let base = ViewId(r.graph.key(handle, Local(0))?.value);
            let mut mount = Resolution {
                graph: r.graph,
                owner: handle,
                base,
                hit_testing: r.hit_testing,
            };
            let port = ViewId(base.0 + 2);
            let progress = if let Some(body) = live.remove(&key) {
                child.spec = mount_live(&mut mount, cx, port, key, body)?;
                if !child.track.moving() && *child.track.target() == 1.0 {
                    1.0
                } else {
                    cx.sample_track(&mut child.track, 1.0, |t| {
                        child.spec.and_then(|s| s.timing(t))
                    })
                }
            } else {
                let (ink, size) = child.exit.as_ref().unwrap();
                let ghost = ink
                    .clone()
                    .map(Canvas)
                    .frame(Frame::new().width(size.width).height(size.height))
                    .hit_testing(false);
                mount.children(cx, port, vec![(Key::from("presence.ink"), ghost)])?;
                progress.unwrap()
            };
            r.graph.stage(
                handle,
                Some(Aperture {
                    effect: child.spec.unwrap_or(Transition::IDENTITY).effect,
                    progress,
                    name: child.spec.and_then(|s| s.name),
                }),
            )?;
        }
        Ok(())
    }
}
