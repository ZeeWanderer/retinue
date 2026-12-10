use super::*;
use std::sync::Arc;
mod properties;
mod resolved;
use crate::{
    Bounds, Color, Command, ImageFit, PaintKey, painter::RasterImage, resources::ResourceCache,
};

const SIZE: (u32, u32) = (160, 120);

fn viewport() -> Rect {
    Rect {
        width: SIZE.0,
        height: SIZE.1,
        ..Rect::default()
    }
}

fn item(id: u64, revision: u64, origin: (i32, i32), scale: f32) -> PaintInstance {
    let commands = Arc::new(vec![
        Command::Fill {
            bounds: Bounds::new(0.0, 0.0, 40.0, 30.0),
            radius: 0.0,
            color: Color::rgb(0x263649),
        },
        Command::Fill {
            bounds: Bounds::new(5.0, 5.0, 12.0, 12.0),
            radius: 0.0,
            color: Color::rgb(if revision == 0 { 0x63c792 } else { 0xffae66 }),
        },
    ]);
    let program = PaintProgram::new(
        PaintKey::new(id.into(), revision),
        (40.0, 30.0),
        scale,
        commands,
    )
    .unwrap();
    let mut item = PaintInstance::new(id.into(), program, origin, viewport());
    item.cache = CachePolicy::Prefer;
    item
}

fn placement(frame: &PaintFrame) -> Vec<(crate::ProgramId, (i32, i32), Rect)> {
    frame
        .instances()
        .iter()
        .map(|i| (i.program.id(), i.origin(), i.clip()))
        .collect()
}

#[test]
fn placement_changes_share_programs_and_preserve_snapshots() {
    let mut frame = PaintFrame::default();
    let item = item(1, 0, (10, 10), 1.0);
    let commands = item.program.commands().clone();
    frame
        .replace(SIZE, 1.0, vec![item.clone()], Vec::new())
        .unwrap();
    let snapshot = frame.snapshot();
    let mut moved = item;
    moved.set_pixels((25, -10), moved.clip());
    frame.replace(SIZE, 1.0, vec![moved], Vec::new()).unwrap();
    assert!(Arc::ptr_eq(frame.chunks[0].program.commands(), &commands));
    assert!(Arc::ptr_eq(
        snapshot.frame().chunks[0].program.commands(),
        &commands
    ));
    assert_eq!(snapshot.frame().chunks[0].origin, (10, 10));
}

#[test]
fn snapshot_retains_image_lease_until_its_last_consumer_drops() {
    let mut images = ResourceCache::new(0);
    let image = images.insert(
        1u64,
        RasterImage::render(12, 12, |p| {
            p.fill_rounded_rect(0, 0, 12, 12, 2, Color::rgb(0x63c792).bgra());
        })
        .unwrap(),
    );
    let program = PaintProgram::new(
        1,
        (12.0, 12.0),
        1.0,
        Arc::new(vec![Command::Image {
            bounds: Bounds::new(0.0, 0.0, 12.0, 12.0),
            image: image.into(),
            fit: ImageFit::Stretch,
        }]),
    )
    .unwrap();
    let mut frame = PaintFrame::default();
    frame
        .replace(
            SIZE,
            1.0,
            vec![PaintInstance::new(1.into(), program, (10, 10), viewport())],
            Vec::new(),
        )
        .unwrap();
    let expected = placement(&frame);
    let snapshot = frame.snapshot();
    drop(frame);
    assert_eq!(images.stats().cached_bytes, 0);
    assert!(images.stats().live_bytes > 0);
    assert_eq!(placement(snapshot.frame()), expected);
    drop(snapshot);
    assert_eq!(images.stats().live_bytes, 0);
}

#[test]
fn resizing_publishes_full_damage_and_preserves_the_previous_snapshot() {
    let mut frame = PaintFrame::default();
    frame
        .replace(SIZE, 1.0, vec![item(1, 0, (5, 6), 1.0)], vec![])
        .unwrap();
    let old = frame.snapshot();
    for (size, scale) in [((100, 80), 1.0), ((100, 80), 1.25)] {
        let current = item(1, 0, (5, 6), scale);
        let generation = frame.generation();
        assert_eq!(
            frame.replace(size, scale, vec![current.clone()], vec![]),
            Ok(Damage::Full)
        );
        assert_eq!(frame.generation(), generation + 1);
        assert_eq!(frame.instances()[0].clip().width, size.0);
        assert_eq!(
            frame.replace(size, scale, vec![current], vec![]),
            Ok(Damage::None)
        );
    }
    assert_eq!((old.frame().size(), old.frame().scale()), (SIZE, 1.0));
    assert_eq!(old.frame().instances()[0].clip(), viewport());
}

#[test]
fn identical_frames_do_not_change_revision() {
    let mut frame = PaintFrame::default();
    let items = vec![item(1, 0, (10, 10), 1.0)];
    frame.replace(SIZE, 1.0, items.clone(), Vec::new()).unwrap();
    let generation = frame.generation;
    assert_eq!(
        frame.replace(SIZE, 1.0, items, Vec::new()).unwrap(),
        Damage::None
    );
    assert_eq!(frame.generation, generation);
}

#[test]
fn invalid_replacement_is_atomic() {
    let mut frame = PaintFrame::default();
    let items = vec![
        item(1, 0, (10, 10), 1.0),
        item(2, 0, (35, 15), 1.0),
        item(3, 0, (60, 30), 1.0),
    ];
    frame.replace(SIZE, 1.0, items.clone(), Vec::new()).unwrap();
    let generation = frame.generation;
    let before = placement(&frame);
    assert!(
        frame
            .replace(SIZE, 1.0, vec![items[0].clone(); 2], Vec::new())
            .is_err()
    );
    assert!(
        frame
            .replace(SIZE, 1.25, items.clone(), Vec::new())
            .is_err()
    );
    assert!(
        frame
            .replace(SIZE, f32::NAN, items.clone(), Vec::new())
            .is_err()
    );
    let groups = vec![
        PaintGroup {
            key: 8.into(),
            instances: 0..2,
            context: crate::OptimizationContext::default().with(CacheHint::Stable),
        },
        PaintGroup {
            key: 9.into(),
            instances: 1..3,
            context: crate::OptimizationContext::default().with(CacheHint::Stable),
        },
    ];
    assert!(frame.replace(SIZE, 1.0, items.clone(), groups).is_err());
    let invalid = vec![PaintGroup {
        key: 8.into(),
        instances: 0..4,
        context: crate::OptimizationContext::default().with(CacheHint::Stable),
    }];
    assert!(frame.replace(SIZE, 1.0, items, invalid).is_err());
    assert_eq!(frame.generation, generation);
    assert_eq!(placement(&frame), before);
}

#[test]
fn replacement_reports_reorder_removal_and_paint_changes() {
    let mut frame = PaintFrame::default();
    let items = vec![item(1, 0, (10, 10), 1.0), item(2, 0, (20, 20), 1.0)];
    frame.replace(SIZE, 1.0, items.clone(), Vec::new()).unwrap();
    let damage = frame
        .replace(
            SIZE,
            1.0,
            vec![items[1].clone(), items[0].clone()],
            Vec::new(),
        )
        .unwrap();
    assert_eq!(
        damage,
        Damage::region(crate::damage::Region::new([
            Rect {
                x: 10,
                y: 10,
                width: 40,
                height: 30
            },
            Rect {
                x: 20,
                y: 20,
                width: 40,
                height: 30
            }
        ]))
    );
    let damage = frame
        .replace(SIZE, 1.0, vec![items[0].clone()], Vec::new())
        .unwrap();
    assert_eq!(
        damage,
        Damage::rect(Rect {
            x: 20,
            y: 20,
            width: 40,
            height: 30
        })
    );
    let damage = frame
        .replace(SIZE, 1.0, vec![item(1, 1, (10, 10), 1.0)], Vec::new())
        .unwrap();
    assert_eq!(
        damage,
        Damage::rect(Rect {
            x: 10,
            y: 10,
            width: 40,
            height: 30
        })
    );
}

#[test]
fn dropping_a_group_changes_generation_without_damaging_pixels() {
    let mut frame = PaintFrame::default();
    let items = vec![item(1, 0, (10, 10), 1.0), item(2, 0, (60, 10), 1.0)];
    let group = PaintGroup {
        key: 3.into(),
        instances: 0..2,
        context: crate::OptimizationContext::default().with(CacheHint::Stable),
    };
    frame
        .replace(SIZE, 1.0, items.clone(), vec![group])
        .unwrap();
    let generation = frame.generation;
    assert_eq!(
        frame.replace(SIZE, 1.0, items, Vec::new()).unwrap(),
        Damage::None
    );
    assert!(frame.generation > generation);
}

#[test]
fn snapshots_report_live_callback_dependencies() {
    let program = PaintProgram::new(
        1,
        (10.0, 10.0),
        1.0,
        Arc::new(vec![Command::External {
            bounds: Bounds::new(0.0, 0.0, 10.0, 10.0),
            key: 1.into(),
        }]),
    )
    .unwrap();
    let mut frame = PaintFrame::default();
    frame
        .replace(
            SIZE,
            1.0,
            vec![PaintInstance::new(1.into(), program, (0, 0), viewport())],
            Vec::new(),
        )
        .unwrap();
    assert!(frame.snapshot().frame().has_external_paint());
}
