use super::{
    Activation, Button, Event, EventContext, FocusPolicy, HitShape, Key, Phase, PointerId,
    PointerPhase, Requests, Target,
};
use crate::{Bounds, focus_visible::FocusVisible, runtime::ViewId};
use rustc_hash::{FxHashMap as HashMap, FxHashSet as HashSet};
use std::rc::Rc;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Dispatch {
    pub handled: bool,
    pub focus_changed: bool,
    pub capture_changed: bool,
    /// Physical pointer hit, independent of the control that captured the event.
    pub pointer_hit: Option<ViewId>,
    pub target: Option<ViewId>,
    pub activated: Option<ViewId>,
}

#[derive(Clone, Copy)]
struct Pointer {
    position: (f32, f32),
    hit: Option<ViewId>,
}

#[derive(Clone)]
struct Hit {
    bounds: Bounds,
    target: usize,
}

#[derive(Clone, Default)]
struct Placement {
    targets: Vec<Target>,
    hits: Vec<Hit>,
}

/// A prepared hit map, independent of the pointer, capture and focus state.
/// Geometry can advance without replacing the ordered set of bindings.
#[derive(Clone, Default)]
pub struct RouteSnapshot {
    placement: Rc<Placement>,
    index: Rc<HashMap<ViewId, usize>>,
}

impl RouteSnapshot {
    /// Index in this snapshot's target order. Only snapshots with the same
    /// bindings can share data indexed by these positions.
    pub fn index_of(&self, id: ViewId) -> Option<usize> {
        self.index.get(&id).copied()
    }

    pub fn same_bindings(&self, other: &Self) -> bool {
        Rc::ptr_eq(&self.index, &other.index)
    }

    pub fn same_placement(&self, other: &Self) -> bool {
        Rc::ptr_eq(&self.placement, &other.placement)
    }
}

pub struct Router {
    routes: RouteSnapshot,
    focus: Option<ViewId>,
    capture: HashMap<PointerId, ViewId>,
    pointers: HashMap<PointerId, Pointer>,
    outside: HashSet<PointerId>,
    buttons: HashMap<PointerId, Vec<Button>>,
    pressed: HashMap<(PointerId, Button), ViewId>,
    hovered: HashSet<ViewId>,
    status_dirty: HashSet<ViewId>,
    modality: FocusVisible,
    active: bool,
    #[cfg(test)]
    scans: std::cell::Cell<usize>,
    #[cfg(test)]
    publications: std::cell::Cell<usize>,
}

impl Default for Router {
    fn default() -> Self {
        Self {
            routes: RouteSnapshot::default(),
            focus: None,
            capture: HashMap::default(),
            pointers: HashMap::default(),
            outside: HashSet::default(),
            buttons: HashMap::default(),
            pressed: HashMap::default(),
            hovered: HashSet::default(),
            status_dirty: HashSet::default(),
            modality: FocusVisible::default(),
            active: true,
            #[cfg(test)]
            scans: Default::default(),
            #[cfg(test)]
            publications: Default::default(),
        }
    }
}

impl Router {
    pub fn focused(&self) -> Option<ViewId> {
        self.focus
    }
    pub fn captured(&self, pointer: PointerId) -> Option<ViewId> {
        self.capture.get(&pointer).copied()
    }
    pub fn target(&self, id: ViewId) -> Option<&Target> {
        self.routes.index_of(id).map(|index| &self.targets()[index])
    }
    pub fn targets(&self) -> &[Target] {
        &self.routes.placement.targets
    }

    pub fn snapshot(&self) -> &RouteSnapshot {
        &self.routes
    }

    pub(crate) fn can_patch_handler(
        &self,
        id: ViewId,
        enabled: bool,
        input: &super::InputOptions,
    ) -> bool {
        self.target(id).is_some_and(|target| {
            target.enabled == enabled
                && target.input.focus == input.focus
                && target.input.interaction == input.interaction
                && target.input.shape == input.shape
                && target.input.activation == input.activation
                && target.input.blocks_when_disabled == input.blocks_when_disabled
        })
    }

    pub(crate) fn patch_handler(&mut self, id: ViewId, handler: Option<super::EventHandler>) {
        let placement = Rc::make_mut(&mut self.routes.placement);
        placement.targets[self.routes.index[&id]].input.handler = handler;
    }

    pub fn hit_test(&self, position: (f32, f32)) -> Option<ViewId> {
        if let Some(pointer) = self.pointers.values().find(|p| p.position == position) {
            return pointer.hit;
        }
        #[cfg(test)]
        self.scans.set(self.scans.get() + 1);
        Self::scan(
            &self.routes.placement.targets,
            &self.routes.placement.hits,
            position,
        )
    }

    fn scan(targets: &[Target], hits: &[Hit], position: (f32, f32)) -> Option<ViewId> {
        hits.iter().rev().find_map(|hit| {
            if !HitShape::Rectangle.contains(hit.bounds, position) {
                return None;
            }
            let target = &targets[hit.target];
            (target.input.shape == HitShape::Rectangle || target.contains(position))
                .then_some(target.id)
        })
    }
}

impl Placement {
    fn rebuild_hits(&mut self) {
        self.hits.clear();
        for (index, target) in self.targets.iter().enumerate() {
            if !target.enabled && !target.input.blocks_when_disabled {
                continue;
            }
            let mut append = |bounds: Bounds, clip: Bounds| {
                if ![
                    bounds.x,
                    bounds.y,
                    bounds.width,
                    bounds.height,
                    clip.x,
                    clip.y,
                    clip.width,
                    clip.height,
                ]
                .into_iter()
                .all(f32::is_finite)
                {
                    return;
                }
                let bounds = bounds.intersection(clip);
                if bounds.width > 0.0 && bounds.height > 0.0 {
                    self.hits.push(Hit {
                        bounds,
                        target: index,
                    });
                }
            };
            if let Some(regions) = &target.regions {
                for region in regions.iter() {
                    append(region.bounds, region.clip);
                }
            } else {
                append(target.bounds, target.clip);
            }
        }
        if self.targets.is_empty() {
            self.hits = Vec::new();
        }
    }
}

impl Router {
    pub fn update(&mut self, targets: Vec<Target>) {
        let placement_only = targets.len() == self.targets().len()
            && targets.iter().zip(self.targets()).all(|(new, old)| {
                new.id == old.id
                    && new.parent == old.parent
                    && new.enabled == old.enabled
                    && new.input == old.input
            });
        let index = if placement_only {
            self.routes.index.clone()
        } else {
            let index: HashMap<_, _> = targets.iter().enumerate().map(|(i, t)| (t.id, i)).collect();
            assert_eq!(index.len(), targets.len(), "duplicate input identity");
            Rc::new(index)
        };
        let hits = Rc::get_mut(&mut self.routes.placement)
            .map(|old| std::mem::take(&mut old.hits))
            .unwrap_or_else(|| Vec::with_capacity(targets.len()));
        let mut placement = Placement { targets, hits };
        placement.rebuild_hits();
        self.install(RouteSnapshot {
            placement: Rc::new(placement),
            index,
        });
    }

    /// Adopt prepared geometry on presentation. Never copy in-flight interaction
    /// state from the producer or rebuild its hit map on the presentation path.
    pub fn install(&mut self, routes: RouteSnapshot) {
        if self.routes.same_placement(&routes) {
            return;
        }
        if self.routes.same_bindings(&routes) {
            self.routes = routes;
            self.refresh_hover();
            self.publish_status();
            return;
        }
        let index = &routes.index;
        let targets = &routes.placement.targets;
        let enabled = |id: ViewId| index.get(&id).is_some_and(|&i| targets[i].enabled);
        let lost: Vec<_> = self
            .capture
            .iter()
            .filter(|(_, id)| !enabled(**id))
            .map(|(&pointer, _)| pointer)
            .collect();
        for pointer in lost {
            self.release(pointer);
        }
        self.pressed.retain(|_, id| enabled(*id));
        if self
            .focus
            .is_some_and(|id| !enabled(id) || targets[index[&id]].input.focus == FocusPolicy::None)
        {
            self.set_focus(None);
        }
        for &id in &self.hovered {
            if !enabled(id) {
                self.notify(id, Event::Hovered(false));
            }
        }
        self.hovered.retain(|id| enabled(*id));
        for old in self.targets() {
            let retained_status = index
                .get(&old.id)
                .and_then(|&i| targets[i].input.interaction.as_ref());
            if let Some(status) = &old.input.interaction {
                if Some(status) != retained_status {
                    status.reset();
                }
            }
        }
        self.routes = routes;
        self.refresh_hover();
        for target in self.targets() {
            self.publish_target(target);
        }
        self.status_dirty.clear();
    }

    pub(crate) fn place_targets<I: ExactSizeIterator<Item = super::HitRegion>>(
        &mut self,
        placements: impl Iterator<Item = (usize, I)>,
    ) -> bool {
        let mut placements = placements.peekable();
        if placements.peek().is_none() {
            return false;
        }
        let placement = Rc::make_mut(&mut self.routes.placement);
        for (index, regions) in placements {
            placement.targets[index].place(regions);
        }
        placement.rebuild_hits();
        self.refresh_hover();
        self.publish_status();
        true
    }

    pub fn focus(&mut self, id: Option<ViewId>) -> bool {
        let old = self.focus;
        self.set_focus(id);
        self.publish_status();
        old != self.focus
    }

    pub fn dispatch(&mut self, event: &Event) -> Dispatch {
        let old_focus = self.focus;
        // Handlers can capture only their event pointer; focus loss clears all.
        let old_capture = event.pointer().and_then(|pointer| self.captured(pointer));
        let old_capture_count = self.capture.len();
        let mut delivered = None;
        let mut pointer_hit = None;
        let mut activated = None;
        let handled = match event {
            Event::WindowFocused(active) => {
                self.set_active(*active);
                false
            }
            Event::Pointer {
                id,
                phase,
                position,
                ..
            } if self.active => {
                if !position.0.is_finite() || !position.1.is_finite() {
                    return Dispatch::default();
                }
                match phase {
                    PointerPhase::Leave => {
                        self.outside.insert(*id);
                    }
                    PointerPhase::Move | PointerPhase::Down(_) => {
                        self.outside.remove(id);
                    }
                    _ => {}
                }
                let hit = (!self.outside.contains(id))
                    .then(|| self.hit_test(*position))
                    .flatten();
                if !matches!(phase, PointerPhase::Cancel | PointerPhase::Leave) {
                    pointer_hit = hit;
                }
                let changed = if matches!(phase, PointerPhase::Cancel | PointerPhase::Leave) {
                    self.pointers.remove(id).is_some_and(|p| p.hit.is_some())
                } else if !self.outside.contains(id) {
                    self.pointers
                        .insert(
                            *id,
                            Pointer {
                                position: *position,
                                hit,
                            },
                        )
                        .and_then(|p| p.hit)
                        != hit
                } else {
                    false
                };
                if changed {
                    self.update_hover();
                }
                if let PointerPhase::Down(button) = phase {
                    self.modality.pointer_down();
                    self.status_dirty.extend(self.focus);
                    let buttons = self.buttons.entry(*id).or_default();
                    if !buttons.contains(button) {
                        buttons.push(*button);
                    }
                }
                let target = self.captured(*id).or(hit);
                delivered = target;
                let handled = self.route(target, event);
                if let PointerPhase::Down(Button::Primary) = phase {
                    if let Some(target) = target.filter(|target| {
                        self.target(*target)
                            .is_some_and(|t| t.enabled && t.input.activation != Activation::None)
                    }) {
                        self.pressed.insert((*id, Button::Primary), target);
                        self.capture.entry(*id).or_insert(target);
                        self.status_dirty.insert(target);
                        if self.target(target).unwrap().input.activation == Activation::Press {
                            activated = Some(target);
                        }
                    }
                }
                if matches!(phase, PointerPhase::Down(Button::Primary)) && !handled {
                    let focus = target.and_then(|id| {
                        self.path(id).into_iter().find(|id| {
                            self.target(*id)
                                .is_some_and(|target| target.input.focus != FocusPolicy::None)
                        })
                    });
                    self.set_focus(focus);
                }
                match phase {
                    PointerPhase::Up(button) => {
                        if let Some(pressed) = self.pressed.remove(&(*id, *button)) {
                            if hit == Some(pressed)
                                && self.target(pressed).is_some_and(|t| {
                                    t.enabled && t.input.activation == Activation::Release
                                })
                            {
                                activated = Some(pressed);
                            }
                        }
                        if let Some(buttons) = self.buttons.get_mut(id) {
                            buttons.retain(|b| b != button);
                        }
                        if self.buttons.get(id).is_none_or(Vec::is_empty) {
                            self.buttons.remove(id);
                            self.release(*id);
                        }
                    }
                    PointerPhase::Cancel => {
                        self.outside.remove(id);
                        self.pressed.retain(|(pointer, _), _| pointer != id);
                        self.buttons.remove(id);
                        self.release(*id);
                    }
                    _ => {}
                }
                handled
            }
            Event::Scroll { position, .. } if self.active => {
                self.route(self.hit_test(*position), event)
            }
            Event::Key {
                key,
                pressed,
                modifiers,
                ..
            } if self.active => {
                if *pressed {
                    self.modality.keyboard_input();
                    self.status_dirty.extend(self.focus);
                }
                let handled = self.route(self.focus, event);
                if !handled
                    && *pressed
                    && *key == Key::Tab
                    && !modifiers.control
                    && !modifiers.alt
                    && !modifiers.super_key
                {
                    self.focus_next(modifiers.shift)
                } else {
                    handled
                }
            }
            Event::Text(_) | Event::Preedit { .. } if self.active => self.route(self.focus, event),
            _ => false,
        };
        self.publish_status();
        Dispatch {
            handled,
            focus_changed: old_focus != self.focus,
            capture_changed: old_capture_count != self.capture.len()
                || old_capture != event.pointer().and_then(|pointer| self.captured(pointer)),
            target: delivered,
            pointer_hit,
            activated,
        }
    }

    fn path(&self, mut id: ViewId) -> Vec<ViewId> {
        let mut path = Vec::new();
        while let Some(target) = self.target(id) {
            // Input descriptions are a tree; guard a malformed low-level host graph.
            if path.len() >= self.targets().len() {
                break;
            }
            path.push(id);
            match target.parent {
                Some(parent) => id = parent,
                None => break,
            }
        }
        path
    }

    fn route(&mut self, target: Option<ViewId>, event: &Event) -> bool {
        let Some(target) = target else {
            return false;
        };
        let path = self.path(target);
        let visits = path
            .iter()
            .rev()
            .filter(|id| **id != target)
            .map(|id| (*id, Phase::Capture))
            .chain(std::iter::once((target, Phase::Target)))
            .chain(path.iter().skip(1).map(|id| (*id, Phase::Bubble)));
        let mut handled = false;
        for (id, phase) in visits {
            let Some(node) = self.target(id) else {
                continue;
            };
            if !node.enabled {
                continue;
            }
            let Some(handler) = node.input.handler.clone() else {
                continue;
            };
            let mut context = EventContext {
                target,
                current: id,
                phase,
                bounds: node.bounds,
                position: event.position(),
                pointer: event.pointer(),
                requests: Requests::default(),
            };
            handler.call(event, &mut context);
            handled |= context.requests.handled;
            if let Some(focus) = context.requests.focus {
                self.set_focus(focus);
            }
            if let Some((pointer, capture)) = context.requests.capture {
                if let Some(id) = capture {
                    if self.target(id).is_some_and(|target| target.enabled)
                        && self.captured(pointer) != Some(id)
                    {
                        self.release(pointer);
                        self.capture.insert(pointer, id);
                        self.status_dirty.insert(id);
                    }
                } else if self.captured(pointer) == Some(id) {
                    self.release(pointer);
                }
            }
            if context.requests.stopped {
                break;
            }
        }
        handled
    }

    fn notify(&self, id: ViewId, event: Event) {
        let Some(target) = self.target(id) else {
            return;
        };
        if let Some(handler) = &target.input.handler {
            let mut context = EventContext {
                target: id,
                current: id,
                phase: Phase::Target,
                bounds: target.bounds,
                position: event.position(),
                pointer: event.pointer(),
                requests: Requests::default(),
            };
            // Lifecycle notifications cannot recursively change focus or capture.
            handler.call(&event, &mut context);
        }
    }

    fn release(&mut self, pointer: PointerId) {
        if let Some(id) = self.capture.remove(&pointer) {
            self.status_dirty.insert(id);
            self.notify(id, Event::CaptureLost(pointer));
        }
    }

    fn set_focus(&mut self, id: Option<ViewId>) {
        let id = id.filter(|id| {
            self.target(*id)
                .is_some_and(|t| t.enabled && t.input.focus != FocusPolicy::None)
        });
        if id == self.focus {
            return;
        }
        self.status_dirty.extend(self.focus);
        self.status_dirty.extend(id);
        if self.active {
            if let Some(old) = self.focus {
                self.notify(old, Event::Focused(false));
            }
        }
        self.focus = id;
        if self.active {
            if let Some(id) = id {
                self.notify(id, Event::Focused(true));
            }
        }
    }

    fn focus_next(&mut self, reverse: bool) -> bool {
        let order: Vec<_> = self
            .targets()
            .iter()
            .filter(|t| t.enabled && t.input.focus.tab_stop() && t.visible())
            .map(|t| t.id)
            .collect();
        if order.is_empty() {
            return false;
        }
        let index = order.iter().position(|id| Some(*id) == self.focus);
        let next = match (index, reverse) {
            (Some(i), true) => (i + order.len() - 1) % order.len(),
            (Some(i), false) => (i + 1) % order.len(),
            (None, true) => order.len() - 1,
            (None, false) => 0,
        };
        self.set_focus(Some(order[next]));
        true
    }

    fn set_active(&mut self, active: bool) {
        if active == self.active {
            return;
        }
        self.active = active;
        self.modality.set_active(active);
        self.status_dirty.extend(self.focus);
        if !active {
            let captured: Vec<_> = self.capture.keys().copied().collect();
            for pointer in captured {
                let id = self.capture[&pointer];
                let position = self
                    .pointers
                    .get(&pointer)
                    .map(|p| p.position)
                    .unwrap_or_default();
                self.notify(
                    id,
                    Event::Pointer {
                        id: pointer,
                        phase: PointerPhase::Cancel,
                        position,
                        modifiers: Default::default(),
                    },
                );
                self.release(pointer);
            }
            self.buttons.clear();
            self.pressed.clear();
            self.pointers.clear();
            self.outside.clear();
            self.refresh_hover();
        }
        if let Some(id) = self.focus {
            self.notify(id, Event::Focused(active));
        }
    }

    fn refresh_hover(&mut self) {
        #[cfg(test)]
        self.scans.set(self.scans.get() + self.pointers.len());
        for pointer in self.pointers.values_mut() {
            pointer.hit = Self::scan(
                &self.routes.placement.targets,
                &self.routes.placement.hits,
                pointer.position,
            );
        }
        self.update_hover();
    }

    fn update_hover(&mut self) {
        let hovered: HashSet<_> = self
            .pointers
            .values()
            .filter_map(|pointer| pointer.hit)
            .flat_map(|id| self.path(id))
            .collect();
        for &id in self.hovered.difference(&hovered) {
            self.notify(id, Event::Hovered(false));
            self.status_dirty.insert(id);
        }
        for &id in hovered.difference(&self.hovered) {
            self.notify(id, Event::Hovered(true));
            self.status_dirty.insert(id);
        }
        self.hovered = hovered;
    }

    fn publish_status(&mut self) {
        for &id in &self.status_dirty {
            if let Some(target) = self.target(id) {
                self.publish_target(target);
            }
        }
        self.status_dirty.clear();
    }

    fn publish_target(&self, target: &Target) {
        if let Some(status) = &target.input.interaction {
            #[cfg(test)]
            self.publications.set(self.publications.get() + 1);
            let focused = self.focus == Some(target.id);
            status.hovered.set(self.hovered.contains(&target.id));
            status.focused.set(focused && self.active);
            status.focus_visible.set(
                self.modality
                    .shows(focused, target.input.focus == FocusPolicy::Text),
            );
            status
                .captured
                .set(self.capture.values().any(|id| *id == target.id));
        }
    }
}

#[cfg(test)]
mod tests;

impl Drop for Router {
    fn drop(&mut self) {
        for target in self.targets() {
            if let Some(status) = &target.input.interaction {
                status.reset();
            }
        }
    }
}
