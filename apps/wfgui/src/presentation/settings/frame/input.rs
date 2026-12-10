use super::super::{Effect, activation};
use super::{Action, Data, Epoch, Interaction, SettingsProgram};
use retinue_frame::pointer::Press;
use retinue_ui::{desktop::accesskit, focus_visible::FocusVisible, scroll::Scroll};
use std::time::Instant;

#[derive(Clone, Copy, Debug)]
pub(super) enum Event {
    Move(u32, u32),
    Down(u32, u32),
    Up(u32, u32),
    Tab(bool),
    Enter,
    Access(accesskit::Action, accesskit::NodeId),
    CancelPointer,
    Wheel(f32),
}

#[derive(Default)]
pub(super) struct Input {
    press: Press<Action>,
    hover: Option<Action>,
    focus: Option<Action>,
    modal: Option<Action>,
    modality: FocusVisible,
    scroll: Scroll,
}
impl Epoch {
    fn eligible(&self, key: Action) -> bool {
        if self.modal.is_some() {
            matches!(key, Action::Cancel | Action::Confirm)
        } else {
            self.content
                .0
                .controls
                .iter()
                .any(|b| b.action == key && b.enabled)
        }
    }
}
impl Input {
    fn reveal_focus(&mut self, scene: &Epoch, now: Instant) {
        if scene.modal.is_none()
            && let Some(b) = scene
                .content
                .0
                .controls
                .iter()
                .find(|b| Some(b.action) == self.focus)
        {
            let r = b.bounds.rect();
            self.scroll.reveal(
                r.y as f32 - 4.,
                (r.y + r.height) as f32 + 4.,
                scene.placement.viewport().clip.height as f32,
                now,
            );
        }
    }
    pub(super) fn accepted(&mut self, scene: &Epoch, now: Instant) {
        self.press.retain(|key| scene.eligible(key));
        self.scroll.resize(
            scene.content.0.height as f32,
            scene.placement.viewport().clip.height as f32,
            now,
        );
    }
    pub(super) fn event(&mut self, accepted: Option<&Epoch>, event: Event, now: Instant) -> Effect {
        let Some(scene) = accepted else {
            return Effect::None;
        };
        let activated = match event {
            Event::Move(x, y) => {
                self.hover = scene.hit(x, y);
                None
            }
            Event::Down(x, y) => {
                self.modality.pointer_down();
                self.press.down(scene.hit(x, y));
                self.focus = self.press.captured();
                None
            }
            Event::Up(x, y) => self.press.up(scene.hit(x, y)),
            Event::CancelPointer => {
                self.press.cancel();
                self.hover = None;
                None
            }
            Event::Wheel(delta) => {
                if self.modal.is_none() {
                    self.scroll.by(delta, false, now);
                    self.hover = None;
                }
                None
            }
            Event::Tab(reverse) => {
                self.modality.keyboard_input();
                let actions = scene.buttons();
                let mut iter = actions.iter().filter(|(_, _, e)| *e).map(|(a, _, _)| *a);
                fn next(
                    mut iter: impl Iterator<Item = Action>,
                    current: Option<Action>,
                ) -> Option<Action> {
                    let first = iter.next()?;
                    let mut previous = Some(first);
                    for a in iter {
                        if previous == current {
                            return Some(a);
                        }
                        previous = Some(a);
                    }
                    Some(first)
                }
                self.focus = if reverse {
                    next(iter.rev(), self.focus)
                } else {
                    next(&mut iter, self.focus)
                };
                self.reveal_focus(scene, now);
                None
            }
            Event::Access(action, id) => {
                let target = scene
                    .buttons()
                    .into_iter()
                    .find(|(a, _, enabled)| a.id() == id && *enabled);
                match (action, target) {
                    (accesskit::Action::Focus, Some((a, _, _))) if self.modal == scene.modal => {
                        self.focus = Some(a);
                        self.reveal_focus(scene, now);
                        None
                    }
                    (accesskit::Action::Click, Some((a, _, _))) => Some(a),
                    _ => None,
                }
            }
            Event::Enter => {
                self.modality.keyboard_input();
                self.focus
            }
        };
        // A modal change may be waiting for presentation. Its old target is
        // not authority to repeat an already consumed action on the new model.
        match activated {
            Some(a) if self.modal == scene.modal && scene.eligible(a) => {
                activation(a, &mut self.modal, &mut self.focus, &mut self.hover)
            }
            _ => Effect::None,
        }
    }
    pub(super) fn publish(&self, p: &mut SettingsProgram, now: Instant) {
        p.set_focus(self.focus);
        p.set_offset(self.scroll.offset(now).round() as u32);
        p.set_modal(self.modal);
        p.set_interaction(Interaction {
            pressed: self.press.captured(),
            hover: self.hover,
            keyboard_focus: self.focus.filter(|_| self.modality.shows(true, false)),
        });
    }
}

#[test]
fn frame_lab_settings_events_drive_actions_and_capture() {
    use crate::{data::storage::Snapshot, domain::storage::Job, presentation::settings::Settings};
    use Event::*;
    use std::mem::discriminant;
    let size = (1000, 540);
    let mut data = Data {
        storage: Snapshot::fixture(),
        ..Default::default()
    };
    let mut page = Settings::new(Some(data.storage.clone()), 1.).unwrap();
    page.resize(size, 1.);
    let mut candidate = SettingsProgram::new(
        super::FontScope::default(),
        size,
        1.,
        data.clone(),
        0,
        None,
        Interaction::default(),
        None,
    );
    let mut surface = retinue_frame::surface::Surface::default();
    let mut input = Input::default();
    let mut target = surface.target(());
    let now = Instant::now();
    let mut jobs = vec![];
    let mut actual_events = 0;
    for event in [
        None,
        Some(Move(900, 150)),
        Some(Down(900, 150)),
        Some(Up(4, 8)),
        Some(Down(900, 150)),
        Some(CancelPointer),
        Some(Up(900, 150)),
        Some(Tab(false)),
        Some(Tab(false)),
        Some(Tab(false)),
        Some(Enter),
        Some(Access(accesskit::Action::Click, Action::ClearMemory.id())),
        Some(Tab(true)),
        Some(Tab(false)),
        Some(Enter),
        Some(Enter),
        Some(Tab(false)),
        Some(Enter),
        Some(Wheel(80.)),
        Some(Wheel(-80.)),
        Some(Access(accesskit::Action::Focus, Action::ClearMemory.id())),
        Some(Access(accesskit::Action::Click, Action::ClearMemory.id())),
        Some(Access(accesskit::Action::Click, Action::Refresh.id())),
        Some(Access(accesskit::Action::Focus, accesskit::NodeId(999))),
    ] {
        if let Some(e) = event {
            match e {
                Move(x, y) => {
                    page.pointer_move((x.into(), y.into()));
                }
                Down(x, y) | Up(x, y) => {
                    page.pointer_button((x.into(), y.into()), matches!(e, Down(..)));
                }
                CancelPointer => page.cancel_pointer(),
                Access(action, target_node) => page.access(accesskit::ActionRequest {
                    action,
                    target_node,
                    target_tree: accesskit::TreeId::ROOT,
                    data: None,
                }),
                Tab(rev) => page.focus_next(rev),
                Enter => {
                    if let Some(a) = page.focus {
                        page.activate(a)
                    }
                }
                Wheel(d) => {
                    page.wheel(d, false);
                    page.tick(Instant::now());
                }
            }
            let effect = input.event(surface.accepted().map(|f| f.scene()), e, now);
            let job = match effect {
                Effect::Job(j) => {
                    data.busy = true;
                    candidate.set_data(data.clone());
                    Some(j)
                }
                Effect::ClearMemory => {
                    actual_events += 1;
                    None
                }
                Effect::None => None,
            };
            assert_eq!(
                job.as_ref().map(discriminant),
                page.pending.take().as_ref().map(discriminant),
                "{e:?} effect"
            );
            if let Some(j) = job {
                jobs.push(j);
            }
        }
        input.publish(&mut candidate, now);
        let frame = surface.frame(candidate.resolve().0.clone());
        let drawn = target.draw(frame, |_, _, _| Ok::<_, ()>(())).ok().unwrap();
        let (back, status) = surface.submit(drawn, |_, _| Ok::<_, ()>(()));
        status.unwrap();
        target = back;
        let scene = surface.accepted().unwrap().scene();
        input.accepted(scene, now);
        page.present();
        assert_eq!(
            (
                input.focus,
                input.modal,
                input.press.captured(),
                input.hover
            ),
            (page.focus, page.modal, page.pressed, page.hover),
            "{event:?}"
        );
        assert_eq!(
            super::actions(scene.buttons()),
            super::actions(page.buttons()),
            "{event:?} placement or enabled"
        );
        assert_eq!(data.busy, page.busy);
        assert_eq!(
            super::semantics(scene.accessibility()),
            super::semantics(page.accessibility()),
            "{event:?} semantics"
        );
    }
    assert_eq!(actual_events, page.memory_generation);
    assert!(matches!(&jobs[..], [Job::ClearSource]));
}
