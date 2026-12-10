use super::*;
use crate::presentation::settings::Settings;

type Accepted = Rc<RefCell<Option<(Rect, Arc<Epoch>)>>>;

pub(in crate::presentation::settings) struct SettingsFrame {
    samples: Rc<RefCell<retinue_render::ink::text::SamplePreparation>>,
    program: RefCell<SettingsProgram>,
    prepared: RefCell<Option<Arc<Epoch>>>,
    mounted: RefCell<Option<Arc<retinue_frame::sections::Sections>>>,
    accepted: Accepted,
}

fn data(s: &Settings) -> Data {
    Data {
        storage: s.snapshot.clone(),
        memory: (s.image_memory.0 as u64, s.image_memory.1 as u64),
        busy: s.busy,
        preference_error: s.preference_error.clone(),
        error: s.error.clone(),
    }
}

impl SettingsFrame {
    pub(in crate::presentation::settings) fn new(
        storage: &Snapshot,
        busy: bool,
        size: Size,
        scale: f32,
    ) -> Self {
        let faces = FontScope::default();
        let samples = {
            let (bindings, jobs) = FontBindings::with_deferred_samples(1024 * 1024, 32);
            faces.0.fonts.replace(bindings);
            Rc::new(RefCell::new(jobs))
        };
        Self {
            samples,
            program: RefCell::new(SettingsProgram::new(
                faces,
                size,
                scale,
                Data {
                    storage: storage.clone(),
                    busy,
                    ..Default::default()
                },
                0,
                None,
                Interaction::default(),
                None,
            )),
            prepared: Default::default(),
            mounted: Default::default(),
            accepted: Default::default(),
        }
    }
    pub(in crate::presentation::settings) fn update_data(&self, s: &Settings) {
        self.program.borrow_mut().set_data(data(s));
    }
    pub(in crate::presentation::settings) fn resize(&self, size: Size, scale: f32) -> u32 {
        let mut p = self.program.borrow_mut();
        p.set_size(size);
        p.set_scale(scale);
        let (epoch, ran) = p.resolve();
        if ran != 0 {
            self.prepared.borrow_mut().take();
        }
        epoch.content.0.height
    }
    pub(in crate::presentation::settings) fn prepare(&self, s: &Settings, keyboard: bool) {
        let mut p = self.program.borrow_mut();
        p.set_offset(s.offset as u32);
        p.set_modal(s.modal);
        p.set_focus(s.focus);
        p.set_interaction(Interaction {
            hover: s.hover,
            pressed: s.pressed,
            keyboard_focus: s.focus.filter(|_| keyboard),
        });
        let (epoch, ran) = p.resolve();
        if ran != 0 || self.prepared.borrow().is_none() {
            self.prepared.replace(Some(Arc::new(epoch.clone())));
            self.mounted.borrow_mut().take();
        }
    }
    fn epoch(&self) -> Arc<Epoch> {
        self.prepared
            .borrow()
            .as_ref()
            .expect("Settings frame was not prepared")
            .clone()
    }
    pub(in crate::presentation::settings) fn mounted(
        &self,
    ) -> Arc<retinue_frame::sections::Sections> {
        self.mounted
            .borrow_mut()
            .get_or_insert_with(|| {
                let epoch = self.epoch();
                let (w, h) = epoch.window.size;
                Arc::new(retinue_frame::sections::Sections::native(
                    rect(0, 0, w, h),
                    move |p| epoch.paint(p),
                ))
            })
            .clone()
    }
    pub(in crate::presentation::settings) fn receipt(
        &self,
        center: Rect,
        pool: Arc<retinue_render::work::Executor>,
    ) -> Box<dyn FnOnce()> {
        let accepted = Rc::downgrade(&self.accepted);
        let samples = self.samples.clone();
        let epoch = self.epoch();
        Box::new(move || {
            if let Some(visit) = accepted.upgrade() {
                visit.replace(Some((center, epoch)));
                samples
                    .borrow_mut()
                    .after_accept(&pool, std::num::NonZeroUsize::MIN);
            }
        })
    }
    pub(in crate::presentation::settings) fn leave(&mut self) {
        // An outstanding window submission owns the previous destination, not the new visit.
        self.accepted = Default::default();
        self.prepared.get_mut().take();
        self.mounted.get_mut().take();
    }
    pub(in crate::presentation::settings) fn center(&self) -> Option<Rect> {
        self.accepted.borrow().as_ref().map(|(r, _)| *r)
    }
    pub(in crate::presentation::settings) fn published_modal(&self) -> bool {
        self.accepted
            .borrow()
            .as_ref()
            .is_some_and(|(_, e)| e.modal.is_some())
    }
    pub(in crate::presentation::settings) fn group(&self, index: usize) -> Option<Rect> {
        let accepted = self.accepted.borrow();
        let (_, e) = accepted.as_ref()?;
        e.content
            .0
            .elements
            .iter()
            .filter_map(|el| match el {
                Element::Panel(r, art::Panel::Group) => {
                    Some(e.placement.viewport().visible(r.rect()))
                }
                _ => None,
            })
            .nth(index)
            .filter(|r| !r.is_empty())
    }
    pub(in crate::presentation::settings) fn buttons(
        &self,
        modal: Option<Action>,
    ) -> Vec<(Action, Rect, bool)> {
        self.accepted
            .borrow()
            .as_ref()
            .filter(|(_, e)| e.modal == modal)
            .map(|(_, e)| e.buttons())
            .unwrap_or_default()
    }
    pub(in crate::presentation::settings) fn allows(
        &self,
        action: Action,
        modal: Option<Action>,
    ) -> bool {
        let target = match action {
            Action::Cancel => return modal.is_some(),
            Action::Confirm => match modal {
                Some(action) => action,
                None => return false,
            },
            action => action,
        };
        self.program
            .borrow_mut()
            .resolve()
            .0
            .content
            .0
            .controls
            .iter()
            .any(|b| b.action == target && b.enabled)
    }
    pub(in crate::presentation::settings) fn accessibility(&self) -> super::super::TreeUpdate {
        self.accepted.borrow().as_ref().map_or_else(
            || super::super::accessibility_tree(None, None, Vec::new(), std::iter::empty()),
            |(_, e)| e.accessibility(),
        )
    }
    pub(in crate::presentation::settings) fn control_bounds(&self, action: Action) -> Option<Rect> {
        self.accepted
            .borrow()
            .as_ref()?
            .1
            .content
            .0
            .controls
            .iter()
            .find(|b| b.action == action)
            .map(|b| b.bounds.rect())
    }
    pub(in crate::presentation::settings) fn thumb(&self) -> Option<Rect> {
        self.accepted.borrow().as_ref()?.1.chrome_layout().thumb()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::presentation::settings::FocusVisible;

    #[test]
    fn settings_frame_publishes_only_the_presented_visit() {
        let mut s = Settings::new(Some(Snapshot::fixture()), 1.).unwrap();
        let center = rect(133, 40, 840, 610);
        s.resize((center.width, center.height), 1.);
        s.prepare_paint(FocusVisible::default());
        let accept = s.presentation_receipt(center);
        assert!(s.buttons().is_empty());
        accept();
        let (_, button, _) = s
            .buttons()
            .into_iter()
            .find(|(a, _, _)| *a == Action::ClearSource)
            .unwrap();
        let point = (
            f64::from(button.x + button.width / 2),
            f64::from(button.y + button.height / 2),
        );
        s.pointer_button(point, true);
        s.pointer_button(point, false);
        assert_eq!(s.modal, Some(Action::ClearSource));
        s.prepare_paint(FocusVisible::default());
        let abandoned = s.presentation_receipt(center);
        s.activate(Action::Confirm);
        assert!(s.pending.is_none());
        assert!(
            !s.accessibility()
                .nodes
                .iter()
                .any(|(id, _)| *id == Action::Confirm.id())
        );
        s.leave();
        abandoned();
        assert!(s.presented_center().is_none());
        s.prepare_paint(FocusVisible::default());
        s.presentation_receipt(center)();
        assert_eq!(s.accessibility().focus, Action::Cancel.id());
        s.activate(Action::Cancel);
        assert!(s.modal.is_none());
    }

    #[test]
    fn settings_frame_does_not_dispatch_twice_from_an_old_frame() {
        let mut s = Settings::new(Some(Snapshot::fixture()), 1.).unwrap();
        s.prepare_paint(FocusVisible::default());
        s.presentation_receipt(Rect::default())();
        s.activate(Action::Refresh);
        assert!(s.pending.take().is_some());
        s.activate(Action::Refresh);
        assert!(s.pending.is_none());
    }
}
