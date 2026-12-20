use super::*;
use retinue_ui::{
    input::{Event, PointerId, PointerPhase, Router},
    runtime::ViewId,
};
use std::rc::Rc;

#[derive(Default)]
pub(super) struct Publication {
    router: Router,
    bindings: Rc<Bindings>,
    center: Option<Rect>,
    scale: f32,
}

#[derive(Default)]
struct Bindings {
    revision: u64,
    actions: Vec<Option<Action>>,
    rows: HashMap<usize, Rc<RowIdentity>>,
    popup: Option<(usize, usize)>,
    filters: bool,
}

struct RowIdentity {
    item: String,
    parts: Vec<String>,
}

impl Bindings {
    fn capture(
        view: &Foundry,
        composition: &composition::Composition,
        prior: Option<&Publication>,
    ) -> Self {
        let tree = &composition.tree;
        // Authored controls are keyed by item and part or toolbar action. A
        // surviving input ID already has a binding, including a known miss.
        let actions = tree
            .input()
            .targets()
            .iter()
            .map(|t| {
                if let Some(prior) = prior
                    && let Some(i) = prior.router.snapshot().index_of(t.id)
                {
                    return prior.bindings.actions[i];
                }
                composition.action(tree.input_key(t.id)?)
            })
            .collect();
        let rows = view
            .visible(0)
            .map(|index| view.filtered[index])
            .chain(view.component_target().map(|(row, _)| row))
            .map(|row| {
                if let Some(identity) = prior.and_then(|old| old.bindings.rows.get(&row)) {
                    return (row, identity.clone());
                }
                let card = &view.snapshot.items[row];
                (
                    row,
                    Rc::new(RowIdentity {
                        item: card.id.clone(),
                        parts: card
                            .components
                            .iter()
                            .take(6)
                            .map(|p| p.id.clone())
                            .collect(),
                    }),
                )
            })
            .collect();
        Self {
            revision: view.layout_revision,
            actions,
            rows,
            popup: view.component_target(),
            filters: view.filters_open(),
        }
    }

    fn resolve(&self, view: &Foundry, index: usize) -> Option<Action> {
        let action = self.actions[index]?;
        if self.filters != view.filters_open() || self.popup != view.component_target() {
            return None;
        }
        let (row, part) = match action {
            Action::Favorite(row) => (row, None),
            Action::Component(row, part) | Action::ComponentRelic(row, part) => (row, Some(part)),
            Action::ComponentFavorite
            | Action::ComponentSearch
            | Action::ComponentMarket
            | Action::ComponentRelics => {
                let (row, part) = self.popup?;
                (row, Some(part))
            }
            _ => return Some(action),
        };
        let identity = self.rows.get(&row)?;
        let card = view.snapshot.items.get(row)?;
        if card.id != identity.item
            || part.is_some_and(|p| {
                card.components
                    .get(p)
                    .is_none_or(|c| identity.parts.get(p) != Some(&c.id))
            })
        {
            return None;
        }
        Some(action)
    }
}

impl Publication {
    fn resolve(&self, view: &Foundry, id: Option<ViewId>) -> Option<Action> {
        self.bindings
            .resolve(view, self.router.snapshot().index_of(id?)?)
    }

    fn position(&self, p: (f64, f64)) -> (f32, f32) {
        (p.0 as f32 / self.scale, p.1 as f32 / self.scale)
    }

    pub(super) fn hit(&self, view: &Foundry, p: (f64, f64)) -> Option<Action> {
        self.center?;
        self.resolve(view, self.router.hit_test(self.position(p)))
    }

    pub(super) fn pointer(
        &mut self,
        view: &Foundry,
        p: (f64, f64),
        phase: PointerPhase,
    ) -> (Option<Action>, Option<Action>) {
        if self.center.is_none() {
            return (None, None);
        }
        let event = Event::Pointer {
            id: PointerId::MOUSE,
            phase,
            position: self.position(p),
            modifiers: Default::default(),
        };
        let result = self.router.dispatch(&event);
        (
            self.resolve(view, result.pointer_hit),
            self.resolve(view, result.activated),
        )
    }
}

impl Foundry {
    pub fn presented_center(&self) -> Option<Rect> {
        self.publication.as_ref()?.borrow().center
    }

    pub fn presentation_receipt(&self, center: Rect) -> Option<Box<dyn FnOnce()>> {
        let slot = self.publication.as_ref()?;
        let accepted = slot.borrow();
        let composition = self.composition.borrow();
        let scale = self.scale;
        let routes = composition.tree.input().snapshot();
        let current = accepted.router.snapshot();
        let same_data = accepted.center.is_some()
            && accepted.bindings.revision == self.layout_revision
            && accepted.bindings.filters == self.filters_open()
            && accepted.bindings.popup == self.component_target();
        let reuse = same_data && current.same_bindings(routes);
        if reuse
            && current.same_placement(routes)
            && accepted.center == Some(center)
            && accepted.scale == scale
        {
            return None;
        }
        let bindings = if reuse {
            accepted.bindings.clone()
        } else {
            Rc::new(Bindings::capture(
                self,
                &composition,
                same_data.then_some(&*accepted),
            ))
        };
        let routes = routes.clone();
        let destination = Rc::downgrade(slot);
        Some(Box::new(move || {
            let Some(slot) = destination.upgrade() else {
                return;
            };
            let mut published = slot.borrow_mut();
            published.router.install(routes);
            published.bindings = bindings;
            published.scale = scale;
            published.center = Some(center);
        }))
    }
}

#[test]
fn retained_actions_match_fresh_bindings_through_membership_and_data_changes() {
    let mut view = super::tests::view();
    view.set_active(false);
    view.set_active(true);
    let check = |view: &Foundry| {
        view.prepare_paint(Default::default());
        if let Some(accept) = view.presentation_receipt(Rect::default()) {
            accept();
        }
        let composition = view.composition.borrow();
        let fresh = Bindings::capture(view, &composition, None);
        let live = view.publication.as_ref().unwrap().borrow();
        assert_eq!(live.bindings.actions, fresh.actions);
        assert_eq!(live.router.targets().len(), fresh.actions.len());
        assert!(
            live.router
                .snapshot()
                .same_placement(composition.tree.input().snapshot())
        );
    };
    check(&view);
    let original = view.publication.as_ref().unwrap().borrow().bindings.clone();
    view.jump(view.grid.stride() as f32);
    check(&view);
    {
        let live = view.publication.as_ref().unwrap().borrow();
        assert!(live.bindings.rows.iter().any(|(row, identity)| {
            original
                .rows
                .get(row)
                .is_some_and(|prior| Rc::ptr_eq(prior, identity))
        }));
    }
    view.resize((1140, 810), 1.2);
    check(&view);
    view.set_search("Ember");
    check(&view);
    view.set_search("");
    check(&view);
}
