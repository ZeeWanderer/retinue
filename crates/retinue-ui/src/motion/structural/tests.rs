use super::*;

fn target(id: &'static str, parent: Option<&'static str>, y: f32, h: f32) -> Geometry {
    Geometry {
        key: id.into(),
        parent: parent.map(Key::from),
        layout: Bounds::new(0., y, 100., h),
        clip: Bounds::new(0., 0., 300., 500.),
        hit: Default::default(),
        paint: Default::default(),
        interactive: true,
        role: Default::default(),
        window_action: None,
    }
}
fn linear() -> Transaction {
    Transaction {
        animation: Some(Animation::new(Duration::from_millis(100)).easing(Easing::Linear)),
        ..Default::default()
    }
}
fn at(nodes: &[Presented], id: &'static str) -> Presented {
    *nodes.iter().find(|n| n.key == Key::from(id)).unwrap()
}
#[test]
fn replacement_changes_target_extent_once_and_keeps_only_the_outgoing_ink() {
    let start = Instant::now();
    let mut motion = StructuralMotion::default();
    let groups = |k| k == Key::from("button") || k == Key::from("header");
    let old = [
        target("button", None, 0., 44.),
        target("following", None, 44., 30.),
    ];
    let new = [
        target("header", None, 0., 64.),
        target("following", None, 64., 30.),
    ];
    motion.present(old, linear(), start, groups);
    motion.present(new, linear(), start, groups);
    let middle = motion.present(
        new,
        Transaction::default(),
        start + Duration::from_millis(50),
        groups,
    );
    let button = at(&middle, "button");
    let header = at(&middle, "header");
    assert!(!button.live && header.live);
    assert_eq!((button.bounds.height, header.bounds.height), (44., 64.));
    assert_eq!((button.opacity, header.opacity), (128, 128));
    assert_eq!(at(&middle, "following").bounds.y, 54.);
    let end = motion.present(
        new,
        Default::default(),
        start + Duration::from_millis(100),
        groups,
    );
    assert_eq!(end.len(), 2);
    assert!(motion.deadline(start, Duration::from_millis(16)).is_none());
}
#[test]
fn exit_inside_a_removed_wrapper_follows_the_surviving_replacement_slot() {
    let start = Instant::now();
    let mut m = StructuralMotion::default();
    let old = [
        target("slot", None, 20., 50.),
        target("wrapper", Some("slot"), 21., 48.),
        target("old", Some("wrapper"), 24., 12.),
    ];
    let new = [
        target("slot", None, 0., 30.),
        target("new", Some("slot"), 0., 30.),
    ];
    let group = |k| k == Key::from("old") || k == Key::from("new");
    m.present(old, linear(), start, group);
    m.present(new, linear(), start, group);
    for (ms, y) in [(25, 15.), (50, 10.), (75, 5.)] {
        let nodes = m.present(
            new,
            Default::default(),
            start + Duration::from_millis(ms),
            group,
        );
        assert_eq!(at(&nodes, "new").bounds.y, y);
        assert_eq!(at(&nodes, "old").bounds.y, y + 4.);
        assert!(!nodes.iter().any(|n| n.key == Key::from("wrapper")));
    }
    m.present(
        new,
        Default::default(),
        start + Duration::from_millis(100),
        group,
    );
    assert_eq!(m.entries.len(), new.len());
}
#[test]
fn parent_translation_is_applied_once_and_local_clips_follow_it() {
    let start = Instant::now();
    let mut motion = StructuralMotion::default();
    let scene = |y| {
        let mut clip = target("clip", Some("parent"), y + 5., 40.);
        clip.clip = clip.layout;
        let mut leaf = target("leaf", Some("clip"), y + 7., 12.);
        leaf.clip = clip.clip;
        [target("parent", None, y, 80.), clip, leaf]
    };
    let rules = Map::default();
    let axes = Map::from_iter([(Key::from("clip"), (true, true))]);
    motion.present_scoped(scene(0.), linear(), start, |_| None, &rules, &axes);
    motion.present_scoped(scene(40.), linear(), start, |_| None, &rules, &axes);
    let middle = motion.present_scoped(
        scene(40.),
        Default::default(),
        start + Duration::from_millis(50),
        |_| None,
        &rules,
        &axes,
    );
    let leaf = at(&middle, "leaf");
    assert_eq!(
        (leaf.bounds.y, leaf.clip.y, leaf.clip.height),
        (27., 25., 40.)
    );
}
#[test]
fn insertion_between_neighbors_uses_the_same_gap_for_fade_and_move() {
    let now = Instant::now();
    for effect in [InkEffect::Fade, InkEffect::Move(Edge::Top)] {
        let mut motion = StructuralMotion::default();
        let render = |m: &mut StructuralMotion, insert, ms| {
            let mut nodes = vec![target(
                "preceding",
                None,
                if insert { 20. } else { 45. },
                10.,
            )];
            if insert {
                nodes.push(target("incoming", None, 35., 45.));
            }
            nodes.push(target(
                "following",
                None,
                if insert { 85. } else { 60. },
                10.,
            ));
            m.present_scoped(
                nodes,
                linear(),
                now + Duration::from_millis(ms),
                |k| (k == Key::from("incoming")).then_some(effect),
                &Map::default(),
                &Map::default(),
            )
        };
        render(&mut motion, false, 0);
        render(&mut motion, true, 10);
        let middle = render(&mut motion, true, 60);
        let gap = at(&middle, "following").bounds.y - (at(&middle, "preceding").bounds.y + 10.);
        assert_eq!(gap, 30.);
        let n = at(&middle, "incoming");
        assert_eq!(
            (n.opacity, n.bounds.y),
            if effect == InkEffect::Fade {
                (128, 35.)
            } else {
                (255, 12.5)
            }
        );
        let continuity = at(&render(&mut motion, false, 60), "incoming");
        assert!(!continuity.live);
        assert_eq!(
            (continuity.bounds, continuity.opacity),
            (n.bounds, n.opacity)
        );
    }
}
#[test]
fn spring_carries_velocity_on_reversal_and_disabled_motion_cancels_deadline() {
    let start = Instant::now();
    let t = Transaction {
        animation: Some(Animation::spring(Duration::from_millis(500))),
        ..Default::default()
    };
    let mut motion = StructuralMotion::default();
    let target = |y| [target("row", None, y, 20.)];
    motion.present(target(0.), t, start, |_| true);
    motion.present(target(44.), t, start, |_| true);
    let mid = start + Duration::from_millis(100);
    let y = at(
        &motion.present(target(44.), Default::default(), mid, |_| true),
        "row",
    )
    .bounds
    .y;
    assert_eq!(
        at(&motion.present(target(0.), t, mid, |_| true), "row")
            .bounds
            .y,
        y
    );
    assert!(
        at(
            &motion.present(
                target(0.),
                Default::default(),
                mid + Duration::from_millis(10),
                |_| true
            ),
            "row"
        )
        .bounds
        .y > y
    );
    let end = motion.present(
        target(0.),
        Transaction {
            disables_animations: true,
            ..t
        },
        mid + Duration::from_millis(20),
        |_| true,
    );
    assert_eq!(end[0].bounds.y, 0.);
    assert_eq!(motion.deadline(mid, Duration::ZERO), None);
}
