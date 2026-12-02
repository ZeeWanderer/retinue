use super::*;
use crate::{timeline::FrameTime, transition::Animation};
use std::time::Duration;

#[test]
fn ordinary_view_replacement_projects_ink_and_input_without_a_second_layout() {
    use crate::{input::EventHandler, state::with_animation, transition::Easing};
    struct Example(State<bool>);
    impl View for Example {
        fn body(&self, _: &mut ViewContext<'_>) -> impl Body + use<> {
            ui! {VStack(0.) {
                empty().frame(Frame::new().width(50.).height(if self.0.get() { 0. } else { 20. }))
                if self.0.get() {
                    Rectangle(Color::rgb(0xff0000)).frame(Frame::new().width(50.).height(44.))
                        .named("button".into()).on_event(EventHandler::new(|_,_|{}))
                } else {
                    Rectangle(Color::rgb(0x0000ff)).frame(Frame::new().width(50.).height(64.))
                        .named("header".into()).on_event(EventHandler::new(|_,_|{}))
                }
                Rectangle(Color::rgb(0x00ff00)).frame(Frame::new().width(50.).height(12.))
                    .named("sibling".into()).on_event(EventHandler::new(|_,_|{}))
            }}
        }
    }
    let show = State::new(true);
    let mut graph = InstanceGraph::with_structural_view(
        Example(show.clone()),
        Environment::default(),
        ["button".into(), "header".into()],
    )
    .unwrap();
    let start = FrameTime::now();
    let tick = |g: &mut InstanceGraph, ms| {
        g.advance_at(
            (120, 120),
            1.,
            start.at(start.instant + Duration::from_millis(ms)),
            None,
        )
        .unwrap()
        .completion
        .unwrap()
        .is_ready()
    };
    assert!(tick(&mut graph, 0));
    let top = graph.named_bounds("button".into()).unwrap().unwrap().layout;
    let sibling = graph
        .named_bounds("sibling".into())
        .unwrap()
        .unwrap()
        .layout;
    let press = graph.input().hit_test((top.x + 2., top.y + 2.)).unwrap();
    let persistent = graph
        .input()
        .hit_test((sibling.x + 2., sibling.y + 2.))
        .unwrap();
    let next = Animation::new(Duration::from_millis(100)).easing(Easing::Linear);
    with_animation(next, || show.set(false));
    assert!(tick(&mut graph, 10));
    assert!(
        graph.next_deadline().is_some() && graph.named_bounds("button".into()).unwrap().is_none()
    );
    assert!(tick(&mut graph, 60));
    assert_eq!(graph.scene().stats.layout_computations, 0);
    let ink = graph.frame().instances();
    let alpha = |name| {
        ink.iter().find_map(|i| match &i.program.commands()[..] {
            [retinue_render::Command::Composite { alpha, .. }]
                if i.key == crate::Key::from(name) =>
            {
                Some(*alpha)
            }
            _ => None,
        })
    };
    assert_eq!(alpha("header"), Some(128));
    assert_eq!(alpha("button"), Some(128));
    let positions = |g: &InstanceGraph| {
        ["header", "button"].map(|name| {
            g.frame()
                .instances()
                .iter()
                .find(|i| i.key == crate::Key::from(name))
                .unwrap()
                .origin()
        })
    };
    let halfway = (top.x as i32, top.y as i32 + 10);
    assert_eq!(positions(&graph), [halfway; 2]);
    let header = graph.input().hit_test((top.x + 2., top.y + 12.)).unwrap();
    assert_ne!(header, press);
    assert!(graph.input().target(press).is_none());
    let target = graph
        .named_bounds("sibling".into())
        .unwrap()
        .unwrap()
        .layout;
    assert_eq!(
        graph
            .input()
            .hit_test((sibling.x + 2., (sibling.y + target.y) * 0.5 + 4.)),
        Some(persistent)
    );
    assert!(tick(&mut graph, 110));
    assert!(!graph.motion_active() && graph.next_deadline().is_none());
    assert!(std::ptr::eq(graph.frame(), graph.scene().frame()));
    assert_eq!(
        graph.input().hit_test((top.x + 2., top.y + 22.)),
        Some(header)
    );
    with_animation(next, || show.set(true));
    assert!(tick(&mut graph, 120) && tick(&mut graph, 145));
    let before = positions(&graph);
    assert_eq!(before, [(top.x as i32, top.y as i32 + 15); 2]);
    with_animation(next, || show.set(false));
    assert!(tick(&mut graph, 145));
    assert_eq!(
        positions(&graph),
        before,
        "both arms reverse from their visible origin"
    );
}

#[test]
fn multi_root_replacement_preserves_stack_spacing_and_shares_horizontal_translation() {
    use crate::{state::with_animation, transition::Easing};
    struct Example(State<bool>);
    impl View for Example {
        fn body(&self, _: &mut ViewContext<'_>) -> impl Body + use<> {
            let row = |id: &'static str, width: f32| {
                Rectangle(Color::rgb(0xffffff))
                    .frame(Frame::new().width(width).height(10.))
                    .named(id.into())
            };
            ui! { HStack(3.) {
                empty().frame(Frame::new().width(if self.0.get() { 10. } else { 30. }).height(10.))
                if self.0.get() { row("a", 10.) row("b", 12.) } else { row("c", 18.) }
                row("end", 5.)
            } }
        }
    }
    let old = State::new(true);
    let mut g = InstanceGraph::with_structural_view(
        Example(old.clone()),
        Environment::default(),
        ["a".into(), "b".into(), "c".into()],
    )
    .unwrap();
    let start = FrameTime::now();
    let tick = |g: &mut InstanceGraph, ms| {
        assert!(
            g.advance_at(
                (100, 50),
                1.,
                start.at(start.instant + Duration::from_millis(ms)),
                None
            )
            .unwrap()
            .completion
            .unwrap()
            .is_ready()
        );
    };
    tick(&mut g, 0);
    let x = |g: &InstanceGraph, name: &'static str| {
        g.named_bounds(name.into()).unwrap().unwrap().layout.x as i32
    };
    let a = x(&g, "a");
    assert_eq!(x(&g, "b"), a + 13);
    assert_eq!(x(&g, "end"), a + 28);
    with_animation(
        Animation::new(Duration::from_millis(100)).easing(Easing::Linear),
        || old.set(false),
    );
    tick(&mut g, 10);
    tick(&mut g, 60);
    let paint = |name: &'static str| {
        g.frame()
            .instances()
            .iter()
            .find(|i| i.key == name.into())
            .unwrap()
            .origin()
            .0
    };
    assert_eq!(
        [paint("a"), paint("b"), paint("c")],
        [a + 10, a + 23, a + 10]
    );
    assert_eq!(x(&g, "end"), a + 20 + 18 + 3);
}

#[test]
fn transaction_drives_reveal_and_offset_without_animating_unrelated_removals() {
    use crate::Key;
    use crate::state::{Transaction, with_animation, with_transaction};
    use crate::transition::Easing;
    let visible = State::new(true);
    let show = visible.clone();
    let (part, row) = (Key::from("part"), Key::from("following"));
    let mut graph=InstanceGraph::with_root_body(move |_| ui! {
        VStack(0.0) {
            if show.get() {
                Rectangle(Color::rgb(0xff0000)).frame(Frame::new().width(60.).height(40.))
                    .transition(Transition::VERTICAL.offset(12.,0.).named(part))
            }
            Rectangle(Color::rgb(0x00ff00)).frame(Frame::new().width(60.).height(10.)).named(row)
        }
    },Environment::default()).unwrap();
    let now = FrameTime::now();
    let tick = |g: &mut InstanceGraph, t| {
        g.advance_at(
            (160, 100),
            1.,
            now.at(now.instant + Duration::from_millis(t)),
            None,
        )
        .unwrap();
    };
    let rect = |g: &InstanceGraph, key| g.named_geometry().find(|g| g.key == key).map(|g| g.hit);
    tick(&mut graph, 0);
    let before = rect(&graph, part).unwrap();
    let animation = Animation::new(Duration::from_millis(100)).easing(Easing::Linear);
    with_animation(animation, || visible.set(false));
    tick(&mut graph, 10);
    tick(&mut graph, 60);
    let departing = rect(&graph, part).unwrap();
    assert_eq!((departing.x - before.x, departing.height), (6, 20));
    assert_eq!(rect(&graph, row).unwrap().y, departing.y + departing.height);
    with_animation(animation, || visible.set(true));
    tick(&mut graph, 60);
    assert_eq!(rect(&graph, part), Some(departing));
    tick(&mut graph, 180);
    visible.set(false);
    tick(&mut graph, 190);
    assert!(rect(&graph, part).is_none() && graph.next_deadline().is_none());
    with_transaction(
        Transaction {
            animation: Some(animation),
            disables_animations: true,
        },
        || visible.set(true),
    );
    tick(&mut graph, 200);
    assert_eq!(rect(&graph, part), Some(before));
    assert!(graph.next_deadline().is_none());
}

struct ObservedRow(crate::Key, State<f32>);

struct SizedRow(crate::Key, State<f32>);
impl ItemView for SizedRow {
    type Item = f32;
    fn from_item(key: crate::Key, item: State<f32>) -> Self {
        Self(key, item)
    }
}

struct Bar {
    width: f32,
    target_width: f32,
}
impl crate::transition::Animatable for Bar {
    type Data = f32;
    fn animatable_data(&self) -> f32 {
        self.width
    }
    fn set_animatable_data(&mut self, width: f32) {
        self.width = width;
    }
}

#[view]
impl View for SizedRow {
    fn body(&self, cx: &mut ViewContext<'_>) -> impl Body {
        let width = self.1.get();
        let bar = cx.presented(
            "bar",
            Bar {
                width,
                target_width: width,
            },
        );
        assert_eq!(bar.target_width, width);
        Rectangle(Color::rgb(0xff0000))
            .frame(Frame::new().width(bar.width).height(10.))
            .named(self.0)
    }
}

#[test]
fn independently_observed_rows_receive_only_their_subtrees_transaction() {
    use crate::state::{Transaction, with_animation, with_transaction};
    let items = crate::state::Items::default();
    let other = crate::state::Items::default();
    let [a, b] = [1u64, 2].map(crate::Key::from);
    items.replace([(a, 20.)]).unwrap();
    other.replace([(b, 20.)]).unwrap();
    let (left, right) = (items.clone(), other.clone());
    let duration =
        |ms| Animation::new(Duration::from_millis(ms)).easing(crate::transition::Easing::Linear);
    let medium = duration(100);
    let slow = duration(200);
    let mut graph = InstanceGraph::with_root_body(
        move |_| {
            VStack(
                0.,
                (
                    ItemViews::<SizedRow>(left.clone())
                        .transaction(move |t| {
                            assert_eq!(t.animation, Some(slow));
                            t.animation = Some(medium);
                        })
                        .transaction(move |t| t.animation = Some(slow)),
                    ItemViews::<SizedRow>(right.clone()),
                ),
            )
        },
        Environment::default(),
    )
    .unwrap();
    let now = FrameTime::now();
    let tick = |g: &mut InstanceGraph, ms| {
        g.advance_at(
            (200, 100),
            1.,
            now.at(now.instant + Duration::from_millis(ms)),
            None,
        )
        .unwrap()
        .work
        .owners_evaluated
    };
    let width = |g: &InstanceGraph, k| g.named_geometry().find(|g| g.key == k).unwrap().hit.width;
    tick(&mut graph, 0);
    with_animation(slow, || {
        items.set(a, 60.);
        other.set(b, 60.);
    });
    assert_eq!(tick(&mut graph, 10), 2);
    tick(&mut graph, 60);
    assert_eq!((width(&graph, a), width(&graph, b)), (40, 30));
    with_transaction(
        Transaction {
            animation: None,
            disables_animations: true,
        },
        || items.set(a, 80.),
    );
    tick(&mut graph, 70);
    assert_eq!(width(&graph, a), 80);
    tick(&mut graph, 250);
    assert!(graph.next_deadline().is_none());
}
impl ItemView for ObservedRow {
    type Item = f32;
    fn from_item(key: crate::Key, item: State<f32>) -> Self {
        Self(key, item)
    }
}
#[view]
impl View for ObservedRow {
    fn body(&self, _: &mut ViewContext<'_>) -> impl Body {
        Rectangle(Color::rgb(0xff0000))
            .frame(Frame::new().width(self.1.get()).height(20.))
            .transition(
                Transition::VERTICAL
                    .animation(Animation::new(Duration::from_millis(100)))
                    .named(self.0),
            )
    }
}

#[test]
fn observed_rows_transition_without_reevaluating_siblings_or_retaining_removed_readers() {
    let items = crate::state::Items::default();
    let [a, b] = [1u64, 2].map(crate::Key::from);
    items.replace([(a, 20.), (b, 30.)]).unwrap();
    let source = items.clone();
    let mut graph = InstanceGraph::with_root_body(
        move |_| ui! {VStack(0.0){ItemViews::<ObservedRow>(source.clone())}},
        Environment::default(),
    )
    .unwrap();
    let time = FrameTime::now();
    let tick = |g: &mut InstanceGraph, t| {
        g.advance_at(
            (160, 80),
            1.,
            time.at(time.instant + Duration::from_millis(t)),
            None,
        )
        .unwrap()
        .work
        .owners_evaluated
    };
    assert_eq!(tick(&mut graph, 0), 3);
    items.set(a, 25.);
    assert_eq!(tick(&mut graph, 1), 1);
    let departed = items.item(a).unwrap();
    items.replace([(b, 30.)]).unwrap();
    assert_eq!(tick(&mut graph, 10), 1);
    departed.set(5.);
    assert!(!graph.has_pending_inputs());
    tick(&mut graph, 60);
    let extent = graph
        .named_geometry()
        .find(|g| g.key == a)
        .unwrap()
        .hit
        .height;
    assert!((1..20).contains(&extent));
    tick(&mut graph, 120);
    assert!(!graph.named_geometry().any(|g| g.key == a));
    assert!(graph.next_deadline().is_none());
}

#[test]
fn departure_unmounts_content_but_preserves_published_pixels_until_close() {
    for scale in [1.0, 1.25] {
        let open = State::new(true);
        let read = open.clone();
        let builds = Rc::new(Cell::new(0));
        let count = builds.clone();
        let mut graph = InstanceGraph::with_root_body(
            move |_| {
                let body = read.get().then(|| {
                    count.set(count.get() + 1);
                    ui! { VStack(0.0) {
                        Rectangle(Color::rgb(0xff0000)).frame(Frame::new().width(60.0).height(15.0))
                        Rectangle(Color::rgb(0x00ff00)).frame(Frame::new().width(60.0).height(25.0))
                    }.interactive() }
                    .transition(
                        Transition::VERTICAL.animation(Animation::new(Duration::from_millis(200))),
                    )
                });
                VStack(0.0, (body,)).offset(8.0, 4.0)
            },
            Environment::default(),
        )
        .unwrap();
        let time = FrameTime::now();
        let tick = |graph: &mut InstanceGraph, ms| {
            graph
                .advance_at(
                    (120, 80),
                    scale,
                    time.at(time.instant + Duration::from_millis(ms)),
                    None,
                )
                .unwrap();
        };
        tick(&mut graph, 0);
        let initial = modifiers::pixels(graph.scene());
        assert!(graph.next_deadline().is_none());
        let before = builds.get();
        assert!(graph.scene().geometry().iter().any(|g| g.interactive));
        open.set(false);
        tick(&mut graph, 10);
        assert!(!graph.scene().geometry().iter().any(|g| g.interactive));
        assert!(
            initial == modifiers::pixels(graph.scene()),
            "exit must start on the live pixels"
        );
        tick(&mut graph, 110);
        let half = modifiers::pixels(graph.scene());
        assert!(half != initial);
        assert_eq!(builds.get(), before, "retired body was evaluated");
        open.set(true);
        tick(&mut graph, 110);
        assert!(
            half == modifiers::pixels(graph.scene()),
            "reversal must start on the same pixels"
        );
        assert!(graph.scene().geometry().iter().any(|g| g.interactive));
        open.set(false);
        tick(&mut graph, 120);
        tick(&mut graph, 350);
        assert!(graph.frame().instances().is_empty());
        assert!(graph.next_deadline().is_none());
    }
}

#[test]
fn keyed_reorder_is_not_insertion_and_removed_keys_reverse_independently() {
    let order = State::new(vec![1u64, 2, 3]);
    let rows = order.clone();
    let animation =
        Animation::new(Duration::from_millis(100)).easing(crate::transition::Easing::Linear);
    let mut graph=InstanceGraph::with_root_body(move |_| ui!{
        HStack(0.0) {
            ForEach(rows.get(),|key|*key){ |key|
                Rectangle(Color::rgb(0xff0000)).frame(Frame::new().width(24.).height(20.))
                    .transition(Transition::HORIZONTAL.animation(animation).named(crate::Key::new("row",key))).interactive()
            }
        }
    },Environment::default()).unwrap();
    let time = FrameTime::now();
    let tick = |g: &mut InstanceGraph, t| {
        g.advance_at(
            (160, 80),
            1.,
            time.at(time.instant + Duration::from_millis(t)),
            None,
        )
        .unwrap();
    };
    let rect = |g: &InstanceGraph, k| {
        g.named_geometry()
            .find(|n| n.key == crate::Key::new("row", k))
            .map(|n| n.hit)
    };
    tick(&mut graph, 0);
    order.set(vec![3, 1, 2]);
    tick(&mut graph, 10);
    assert!(graph.next_deadline().is_none());
    assert_eq!(rect(&graph, 3).unwrap().x, 0);
    order.set(vec![1, 4, 2]);
    tick(&mut graph, 20);
    assert!(rect(&graph, 4).unwrap().is_empty());
    tick(&mut graph, 70);
    assert_eq!(rect(&graph, 4).unwrap().width, 12);
    assert_eq!(rect(&graph, 3).unwrap().width, 12);
    order.set(vec![3, 4, 2]);
    tick(&mut graph, 70);
    assert_eq!(rect(&graph, 3).unwrap().width, 12);
    tick(&mut graph, 200);
    assert!(rect(&graph, 1).is_none() && graph.next_deadline().is_none());
}

#[test]
fn offset_transition_moves_ink_without_changing_layout_extent() {
    let show = State::new(true);
    let read = show.clone();
    let key = crate::Key::from("panel");
    let mut graph=InstanceGraph::with_root_body(move |_| ui!{
        VStack(0.0) {
            if read.get() {
                Rectangle(Color::rgb(0xff0000)).frame(Frame::new().width(40.).height(20.))
                    .transition(Transition::IDENTITY.offset(40.,0.).animation(Animation::new(Duration::from_millis(100)).easing(crate::transition::Easing::Linear)).named(key))
            } else {
                empty().frame(Frame::new().width(10.).height(5.))
            }
        }
    }, Environment::default()).unwrap();
    let time = FrameTime::now();
    let tick = |g: &mut InstanceGraph, t| {
        g.advance_at(
            (160, 80),
            1.,
            time.at(time.instant + Duration::from_millis(t)),
            None,
        )
        .unwrap();
    };
    tick(&mut graph, 0);
    let start = graph
        .named_geometry()
        .find(|g| g.key == key)
        .unwrap()
        .layout;
    show.set(false);
    tick(&mut graph, 10);
    tick(&mut graph, 60);
    let mid = graph
        .named_geometry()
        .find(|g| g.key == key)
        .unwrap()
        .layout;
    assert_eq!((mid.x - start.x, mid.width), (20., 40.));
    tick(&mut graph, 200);
    assert!(!graph.named_geometry().any(|g| g.key == key));
}

#[test]
fn ordinary_removal_does_not_capture_and_reduced_motion_does_not_wake() {
    for reduced in [false, true] {
        let open = State::new(true);
        let read = open.clone();
        let env = Environment::default();
        env.set::<crate::motion::ReduceMotion>(reduced);
        let mut graph = InstanceGraph::with_root_body(
            move |cx| {
                let open = read.get();
                let d =
                    cx.disclosure_with("details", open, Animation::new(Duration::from_millis(200)));
                let live = open.then(|| Rectangle(Color::rgb(0xff0000)));
                d.vertical(Frame::new().width(60.0), 0.0, 40.0, live)
            },
            env,
        )
        .unwrap();
        advance(&mut graph);
        open.set(false);
        advance(&mut graph);
        assert!(graph.frame().instances().is_empty());
        assert_eq!(graph.next_deadline().is_none(), reduced);
    }
}
