//! Settings projection. Hit targets, semantics and paint share one resolved epoch.
use super::{
    Action, TEXT,
    art::{self, Interaction, px},
    bytes,
};
use crate::data::storage::Snapshot;
use retinue_frame::frame_projection;
use retinue_render::{
    Color, Rect,
    ink::text::{BoundRun, FontBindings},
    painter::PainterError,
    painter::{CachedFont, FontFaces, Painter},
    text::GlyphRun,
};
use retinue_ui::drawing::text::{Paragraph, TextAlignment, TextStyle};
use std::{cell::RefCell, rc::Rc, sync::Arc};

type Size = (u32, u32);
type Ink = [u8; 4];
#[cfg(test)]
mod benchmark;
pub(super) mod flow;
#[cfg(test)]
mod input;
mod paint;
pub(super) mod publication;
#[cfg(test)]
mod repair;
pub(super) mod root;
#[cfg(all(test, feature = "profiling"))]
mod window_control;
use paint::{Chrome, Dialog, chrome, dialog};
#[derive(Clone, Default, PartialEq)]
struct Data {
    storage: Snapshot,
    memory: (u64, u64),
    busy: bool,
    preference_error: Option<String>,
    error: Option<String>,
}
#[derive(Clone, Copy, PartialEq)]
struct Window {
    size: Size,
    width: u32,
    left: u32,
    header: u32,
}
fn window(size: &Size, scale: &f32) -> Window {
    let margin = px(*scale, 24.).min(size.0 / 4);
    let width = (size.0 - 2 * margin).min(px(*scale, 960.));
    Window {
        size: *size,
        width,
        left: (size.0 - width) / 2,
        header: px(*scale, 76.),
    }
}
struct Fonts {
    regular: Rc<CachedFont>,
    medium: Rc<CachedFont>,
}
thread_local! {
    static FACES: Fonts = {
        let f = FontFaces::default();
        Fonts {
            regular: Rc::new(f.load(include_bytes!("../../../../../assets/fonts/roboto/Roboto-Regular.ttf"),0).unwrap()),
            medium: Rc::new(f.load(include_bytes!("../../../../../assets/fonts/roboto/Roboto-Medium.ttf"),0).unwrap()),
        }
    };
}
struct Label {
    runs: Result<Arc<[BoundRun]>, PainterError>,
    height: f32,
    ink: Ink,
}
#[derive(Clone, Default)]
struct FontScope(Rc<TextOwner>);
#[derive(Default)]
struct TextOwner {
    fonts: RefCell<FontBindings>,
    labels: RefCell<retinue_ui::lowering::text::TextSlots>,
}
impl PartialEq for FontScope {
    fn eq(&self, other: &Self) -> bool {
        Rc::ptr_eq(&self.0, &other.0)
    }
}
impl Label {
    fn bind(scope: &FontScope, runs: &[GlyphRun], height: f32, ink: Ink) -> Self {
        let mut scope = scope.0.fonts.borrow_mut();
        Self {
            runs: runs.iter().map(|r| scope.bind(r)).collect(),
            height,
            ink,
        }
    }
}
#[derive(Clone, Copy)]
struct BoxF {
    x: f32,
    y: f32,
    w: f32,
    h: f32,
}
impl BoxF {
    fn rect(self) -> Rect {
        Rect {
            x: self.x.round().max(0.) as u32,
            y: self.y.round().max(0.) as u32,
            width: self.w.round().max(0.) as u32,
            height: self.h.round().max(0.) as u32,
        }
    }
}
struct Button {
    action: Action,
    bounds: BoxF,
    enabled: bool,
}
enum Element {
    Panel(BoxF, art::Panel),
    Label(BoxF, Label, LabelMeaning),
    Button(usize),
}
struct LabelMeaning {
    key: u64,
    heading: bool,
    text: Arc<str>,
}
struct Content {
    elements: Vec<Element>,
    controls: Vec<Button>,
    height: u32,
}
// A measurement publishes a fresh allocation; scrolling, input and chrome
// changes keep the same allocation and never visit its labels to prove equality.
#[derive(Clone)]
struct Measured(Arc<Content>);
impl PartialEq for Measured {
    fn eq(&self, other: &Self) -> bool {
        Arc::ptr_eq(&self.0, &other.0)
    }
}
fn measure(data: &Data, width: &u32, s: &f32, scope: &FontScope) -> Measured {
    scope.0.fonts.borrow_mut().reclaim();
    FACES.with(|fonts| {
        let mut builder = super::Builder {
            kinds: Vec::new(),
            scale: *s,
            regular: &fonts.regular,
            medium: &fonts.medium,
        };
        let memory = format!(
            "{} used; {} retention budget",
            bytes(data.memory.0),
            bytes(data.memory.1)
        );
        let view = builder.content(
            &data.storage,
            data.busy,
            &memory,
            data.preference_error.as_deref(),
            data.error.as_deref(),
        );
        flow::content(&view, &builder.kinds, *width as f32, scope)
    })
}
#[derive(Clone)]
struct Epoch {
    content: Measured,
    window: Window,
    placement: root::Plan,
    scale: f32,
    modal: Option<Action>,
    focus: Option<Action>,
    interaction: Interaction,
    chrome: Chrome,
    dialog: Option<Dialog>,
}
fn rect(x: u32, y: u32, width: u32, height: u32) -> Rect {
    Rect {
        x,
        y,
        width,
        height,
    }
}
impl Epoch {
    fn accessibility(&self) -> super::TreeUpdate {
        let layer = self.placement.viewport();
        let labels = self.content.0.elements.iter().filter_map(|e| match e {
            Element::Label(bounds, _, label) => Some((
                label.key,
                label.text.as_ref(),
                label.heading,
                layer.visible(bounds.rect()),
            )),
            _ => None,
        });
        super::accessibility_tree(self.modal, self.focus, self.buttons(), labels)
    }
    fn modal_buttons(&self) -> [(Action, Rect, bool); 2] {
        art::modal_buttons(art::modal_bounds(self.window.size, self.scale), self.scale)
            .map(|(a, r)| (a, r, true))
    }
    fn buttons(&self) -> Vec<(Action, Rect, bool)> {
        if self.modal.is_some() {
            let layer = self.placement.chrome();
            return self
                .modal_buttons()
                .map(|(a, r, e)| (a, layer.visible(r), e))
                .into();
        }
        self.content
            .0
            .controls
            .iter()
            .map(|b| {
                (
                    b.action,
                    self.placement.viewport().visible(b.bounds.rect()),
                    b.enabled,
                )
            })
            .collect()
    }
    #[cfg(test)]
    fn hit(&self, x: u32, y: u32) -> Option<Action> {
        for layer in self.placement.0.iter().rev() {
            let Some((lx, ly)) = layer.local(x, y) else {
                continue;
            };
            match layer.source {
                super::CHROME if self.modal.is_some() => {
                    return self
                        .modal_buttons()
                        .into_iter()
                        .rev()
                        .find(|(_, r, _)| r.contains(lx, ly))
                        .map(|(a, _, _)| a);
                }
                super::CONTENT if self.modal.is_none() => {
                    if let Some(b) = self.content.0.controls.iter().rev().find(|b| {
                        let r = &b.bounds;
                        b.enabled
                            && retinue_render::Bounds::new(r.x, r.y, r.w, r.h).contains(lx, ly)
                    }) {
                        return Some(b.action);
                    }
                }
                _ => (),
            }
        }
        None
    }
}
#[frame_projection(SettingsProgram)]
#[cfg_attr(not(test), allow(dead_code))] // Eager oracle; the window runs SettingsProgram.
fn settings_frame(
    faces: &FontScope,
    size: &Size,
    scale: &f32,
    data: &Data,
    offset: &u32,
    modal: &Option<Action>,
    interaction: &Interaction,
    focus: &Option<Action>,
) -> Epoch {
    let view: Window = window(size, scale);
    let width: u32 = view.width;
    let content: Measured = measure(data, &width, scale, faces);
    let span: u32 = content.0.height;
    let placement: root::Plan = root::placement(&view, offset, &span);
    let captions: Chrome = chrome(scale, faces);
    let dialog_span: u32 = art::modal_width(view.size.0, *scale);
    let confirmation: Option<Dialog> = dialog(modal, &dialog_span, scale, faces);
    Epoch {
        content: content.clone(),
        window: view,
        placement,
        scale: *scale,
        modal: *modal,
        focus: *focus,
        interaction: *interaction,
        chrome: captions.clone(),
        dialog: confirmation.clone(),
    }
}
#[cfg(test)]
fn semantics(mut tree: super::TreeUpdate) -> super::TreeUpdate {
    for (_, node) in &mut tree.nodes {
        node.clear_bounds();
    }
    tree
}
#[cfg(test)]
fn actions(buttons: Vec<(Action, Rect, bool)>) -> Vec<(Action, bool, bool)> {
    buttons
        .into_iter()
        .map(|(a, r, e)| (a, e, !r.is_empty()))
        .collect()
}
#[test]
fn frame_lab_settings_geometry_and_change_propagation() {
    let data = Data {
        storage: Snapshot::fixture(),
        ..Default::default()
    };
    let mut candidate = SettingsProgram::new(
        FontScope::default(),
        (1000, 760),
        1.,
        data.clone(),
        0,
        None,
        Interaction::default(),
        None,
    );
    for (w, h, scale) in [
        (1000, 760, 1.),
        (1551, 920, 1.),
        (900, 500, 1.25),
        (460, 400, 1.5),
    ] {
        candidate.set_size((w, h));
        candidate.set_scale(scale);
        let (epoch, _) = candidate.resolve();
        let buttons = epoch.buttons();
        assert_eq!(
            buttons.iter().map(|b| b.0).collect::<Vec<_>>(),
            [
                Action::Refresh,
                Action::ClearMemory,
                Action::ClearRendered,
                Action::ClearSource
            ]
        );
        assert!(buttons.iter().all(|b| b.2));
        for (action, r, enabled) in epoch.buttons() {
            if enabled && !r.is_empty() {
                assert_eq!(
                    epoch.hit(r.x + r.width / 2, r.y + r.height / 2),
                    Some(action)
                );
            }
        }
        assert_eq!(candidate.resolve().1, 0);
    }
    candidate.set_modal(Some(Action::ClearSource));
    let (frame, ran) = candidate.resolve();
    assert_eq!(ran, 2);
    assert_eq!(
        actions(frame.buttons()),
        vec![(Action::Cancel, true, true), (Action::Confirm, true, true)]
    );
    candidate.set_interaction(Interaction {
        hover: Some(Action::Cancel),
        ..Default::default()
    });
    assert_eq!(candidate.resolve().1, 1);
    candidate.set_offset(223);
    assert_eq!(candidate.resolve().1, 2);
    candidate.set_data(data);
    assert_eq!(candidate.resolve().1, 0);
}

#[test]
fn frame_lab_settings_direct_pixels_and_accepted_input() {
    check_pixels_and_input(FontScope::default(), None);
}
#[test]
fn frame_lab_settings_selected_outlines_and_accepted_input() {
    let faces = FontScope::default();
    *faces.0.fonts.borrow_mut() = FontBindings::with_run_outlines(0);
    check_pixels_and_input(faces.clone(), None);
    let s = faces.0.fonts.borrow().outline_stats().unwrap();
    assert!(s.misses > 0);
}
#[test]
fn frame_lab_settings_sampled_text_and_accepted_input() {
    let faces = FontScope::default();
    *faces.0.fonts.borrow_mut() = FontBindings::with_sampled_runs(1024 * 1024);
    check_pixels_and_input(faces.clone(), None);
    assert!(faces.0.fonts.borrow().sample_stats().unwrap().1 > 0);
}
#[test]
fn frame_lab_settings_deferred_samples_and_accepted_input() {
    let faces = FontScope::default();
    let (fonts, jobs) = FontBindings::with_deferred_samples(1024 * 1024, 32);
    *faces.0.fonts.borrow_mut() = fonts;
    check_pixels_and_input(faces.clone(), Some(jobs));
    assert!(faces.0.fonts.borrow().sample_stats().unwrap().1 > 0);
}
#[cfg(test)]
fn check_pixels_and_input(
    faces: FontScope,
    mut jobs: Option<retinue_render::ink::text::SamplePreparation>,
) {
    use retinue_frame::surface::repair::RepairSurface;
    use retinue_render::work::{Executor, Limits};
    use std::num::NonZeroUsize;
    let lanes = NonZeroUsize::new(4).unwrap();
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 8,
    });
    let mut surface = RepairSurface::<Epoch>::new(8);
    let mut targets = [0xa5, 0x5a].map(|poison| Some(surface.target(vec![poison; 1000 * 760 * 4])));
    let data = Data {
        storage: Snapshot::fixture(),
        ..Default::default()
    };
    let mut program = SettingsProgram::new(
        faces,
        (1000, 760),
        1.,
        data.clone(),
        0,
        None,
        Interaction::default(),
        None,
    );
    let steps = [
        ("open", (1000, 760), 1.),
        ("hover", (1000, 760), 1.),
        ("modal", (1000, 760), 1.),
        ("rejected", (1000, 760), 1.),
        ("fractional", (980, 580), 1.2),
        ("wrap", (420, 460), 1.2),
        ("scroll", (420, 460), 1.2),
        ("data", (420, 460), 1.2),
    ];
    let mut disconnected = data.clone();
    disconnected.storage.source = Err("Daemon disconnected".into());
    disconnected.error = Some("Retry the connection".into());
    disconnected.preference_error = Some("Preferences are unavailable".into());
    disconnected.memory = (1048576, 16777216);
    for &(step, size, scale) in &steps {
        program.set_size(size);
        program.set_scale(scale);
        if step == "data" {
            program.set_data(disconnected.clone());
        }
        if step == "scroll" {
            program.set_offset(140);
        }
        program.set_modal(if step == "modal" {
            Some(Action::ClearSource)
        } else {
            None
        });
        let interaction = match step {
            "hover" => Interaction {
                hover: surface.accepted().unwrap().hit(900, 150),
                ..Default::default()
            },
            "modal" => Interaction {
                keyboard_focus: Some(Action::Cancel),
                ..Default::default()
            },
            "rejected" | "fractional" | "wrap" | "scroll" | "data" => Interaction {
                keyboard_focus: Some(Action::ClearSource),
                ..Default::default()
            },
            _ => Interaction::default(),
        };
        program.set_interaction(interaction);
        program.set_focus(interaction.keyboard_focus);
        let eager = settings_frame(
            &FontScope::default(),
            &size,
            &scale,
            if step == "data" { &disconnected } else { &data },
            &(if matches!(step, "scroll" | "data") {
                140
            } else {
                0
            }),
            &((step == "modal").then_some(Action::ClearSource)),
            &interaction,
            &interaction.keyboard_focus,
        );
        let mut eager_pixels = vec![0; size.0 as usize * size.1 as usize * 4];
        let mut painter = Painter::with_threads(
            &mut eager_pixels,
            size.0,
            size.1,
            std::num::NonZeroU32::new(4).unwrap(),
        )
        .unwrap();
        eager.paint(&mut painter).unwrap();
        painter.finish().unwrap();
        let frame = surface.frame(program.resolve().0.clone(), size, Epoch::changes);
        let slot = usize::from(matches!(step, "modal" | "fractional"));
        let plan = surface.plan(targets[slot].take().unwrap(), frame);
        if step == "hover" {
            assert!(
                (1..u64::from(size.0) * u64::from(size.1) / 20).contains(&plan.repair().area())
            );
        }
        if step == "scroll" {
            assert!(plan.repair().area() < u64::from(size.0) * u64::from(size.1));
        }
        let drawn = if jobs.is_some() {
            let guard = pool.pause_background();
            repair::draw(&pool, guard.available_width(lanes), plan)
        } else {
            repair::draw(&pool, lanes, plan)
        };
        let (back, outcome) = surface.submit(drawn, |bytes, epoch, _| {
            let got = &bytes[..eager_pixels.len()];
            assert_eq!(
                epoch.buttons(),
                eager.buttons(),
                "{step} projection hit rectangles"
            );
            assert_eq!(
                epoch.accessibility(),
                eager.accessibility(),
                "{step} semantics"
            );
            retinue_frame::control::check_native_repair(got, &eager_pixels, step);
            if step == "rejected" { Err(()) } else { Ok(()) }
        });
        targets[slot] = Some(back);
        if step == "rejected" {
            assert!(outcome.is_err());
            assert_eq!(surface.accepted().unwrap().modal, Some(Action::ClearSource));
            assert_eq!(
                surface.accepted().unwrap().accessibility().focus,
                Action::Cancel.id()
            );
        } else {
            assert!(outcome.is_ok());
            if let Some(jobs) = jobs.as_mut() {
                jobs.after_accept(&pool, NonZeroUsize::MIN);
            }
        }
    }
    if let Some(jobs) = jobs.as_mut() {
        jobs.finish_admitted();
    }
}
