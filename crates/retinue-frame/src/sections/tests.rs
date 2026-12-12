use super::*;
use retinue_render::{Bounds, Color, Command};
use std::num::NonZeroU32;

#[test]
fn inset_effect_is_one_source_over_operation_even_without_retention() {
    use retinue_render::work::{Executor, Limits};
    let lanes = std::num::NonZeroUsize::MIN;
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 1,
    });
    let ink = Arc::new(CanvasInk::prepare_unit(
        &[Command::InsetShadow {
            bounds: Bounds::new(0., 0., 48., 48.),
            radius: 24.,
            blur: 11.,
            spread: 2.,
            color: Color::rgb(0x77ff55),
        }],
        1.,
        (0., 0.),
        &mut Default::default(),
    ));
    let clip = Rect {
        width: 96,
        height: 48,
        ..Default::default()
    };
    let scene = Arc::new(Sections::local_ink([
        (1.into(), ink.clone(), (0, 0), clip),
        (2.into(), ink.clone(), (48, 0), clip),
    ]));
    assert!(equivalents::Candidate::declare(&scene).is_empty());
    assert_eq!(issue::Declaration::new(&scene).sources.len(), 1);
    let draw = |bank: &SurfaceProducts, area: Region, pixels: &mut [u8]| {
        let target = scene
            .borrowed_target((96, 48), &area, bank, &pool, lanes)
            .unwrap()
            .unwrap();
        let mut painter = Painter::new(pixels, 96, 48).unwrap();
        target.paint_on(&mut painter, [70, 74, 82, 255]);
        painter.finish().unwrap();
    };
    let mut expected = vec![0; 96 * 48 * 4];
    let mut repaired = expected.clone();
    let bank = SurfaceProducts::default();
    draw(&bank, clip.into(), &mut expected);
    assert_eq!(bank.pixel_budget().0, 48 * 48 * 4);
    assert!(expected.chunks_exact(4).any(|c| c[1] > 74));
    let uncached = SurfaceProducts::new(0, lanes);
    draw(&uncached, Rect { width: 51, ..clip }.into(), &mut repaired);
    draw(
        &bank,
        Rect {
            x: 51,
            width: 45,
            ..clip
        }
        .into(),
        &mut repaired,
    );
    assert_eq!(uncached.pixel_budget().0, 0);
    assert!(expected == repaired);

    // The top and left cuts can differ even when the same local pixels
    // supply both placements. Never scale the source to the visible part.
    let cut = Arc::new(Sections::local_ink([
        (1.into(), ink.clone(), (-13, -7), clip),
        (2.into(), ink, (61, 7), clip),
    ]));
    assert_eq!(issue::Declaration::new(&cut).sources.len(), 1);
    let target = cut
        .serial_target((96, 48), &clip.into(), &bank)
        .unwrap()
        .unwrap();
    let mut painter = Painter::new(&mut repaired, 96, 48).unwrap();
    target.paint_on(&mut painter, [70, 74, 82, 255]);
    painter.finish().unwrap();
    assert_eq!(bank.pixel_budget().0, 48 * 48 * 4);
    for row in 0..41 {
        let start = |x: usize, y: usize| (96 * y + x) * 4;
        for (dst, src) in [
            (start(0, row), start(13, row + 7)),
            (start(61, row + 7), start(0, row)),
        ] {
            assert_eq!(&repaired[dst..dst + 35 * 4], &expected[src..src + 35 * 4]);
        }
    }
}

#[test]
fn nested_groups_share_only_equal_crops_and_blend_once_on_opaque_repairs() {
    use retinue_render::work::{Executor, Graph, Limits};
    let lanes = std::num::NonZeroUsize::MIN;
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 1,
    });
    let rect = |x, width| Rect {
        x,
        y: 0,
        width,
        height: 2,
    };
    let child = Sections::native(rect(0, 6), |p| {
        p.fill_rounded_rect(0, 0, 6, 2, 0, [0, 0, 255, 255]);
        p.fill_rounded_rect(3, 0, 3, 2, 0, [255, 0, 0, 255]);
        Ok(())
    });
    let inner = Sections::group(Arc::new(child), rect(0, 6), 128);
    let outer = Sections::group(
        Arc::new(Sections::compose([Mount::new(inner, (1, 0), rect(1, 6))])),
        rect(0, 8),
        128,
    );
    let scene = Arc::new(Sections::compose([
        Mount::new(outer.clone(), (-2, 0), rect(0, 4)),
        Mount::new(outer, (6, 0), rect(8, 4)),
    ]));
    let area = Region::new([rect(0, 5), rect(7, 5)]);
    let bank = SurfaceProducts::default();
    let mut graph = Graph::default();
    let mut out = scene.encode_surface(
        &mut graph,
        (12, 2),
        Some(&area),
        &bank,
        lanes,
        |team, ink| {
            let mut buf = vec![0x37; 12 * 2 * 4];
            let mut p = Painter::hosted(&mut buf, 12, 2, team).unwrap();
            ink.unwrap().paint_on(&mut p, [255; 4]);
            p.finish().unwrap();
            Ok(buf)
        },
    );
    assert_eq!(
        graph.task_count(),
        3,
        "inner, outer and destination; same crops share producers"
    );
    pool.submit_frame(graph, || {}).unwrap().wait().unwrap();
    let buf = out.take().unwrap().unwrap();
    for (x, want) in [
        (0, [191, 191, 255, 255]),
        (1, [191, 191, 255, 255]),
        (2, [255, 191, 191, 255]),
        (4, [255; 4]),
        (5, [0x37; 4]),
        (7, [255; 4]),
        (8, [191, 191, 255, 255]),
        (11, [255, 191, 191, 255]),
    ] {
        assert_eq!(buf[x * 4..x * 4 + 4], want, "pixel {x}");
    }
    let mut borrowed = vec![0x37; buf.len()];
    let ink = scene
        .borrowed_target((12, 2), &area, &bank, &pool, lanes)
        .unwrap()
        .unwrap();
    let mut p = Painter::new(&mut borrowed, 12, 2).unwrap();
    ink.paint_on(&mut p, [255; 4]);
    p.finish().unwrap();
    assert_eq!(borrowed, buf);
}

#[test]
fn overlapping_ink_is_dimmed_once_after_composition() {
    let rect = Rect {
        width: 4,
        height: 1,
        ..Rect::default()
    };
    let mut scene = fill(1, 255, 0.);
    scene.layers[0].clip = rect;
    scene.layers[0].opacity = 128;
    scene.layers[0].ink = Arc::new(CanvasInk::prepare(
        &[(0., Color::rgb(0xff0000)), (1., Color::rgb(0x0000ff))].map(|(x, color)| Command::Fill {
            bounds: Bounds::new(x, 0., 2., 1.),
            radius: 0.,
            color,
        }),
        1.,
        &mut Default::default(),
    ));
    scene.isolates.push(0);
    let mut bits = [0xaa; 16];
    scene
        .issue_on(
            &mut bits,
            (4, 1),
            IssueExecutor::NativeControl(NonZeroU32::MIN),
            &Selection::default(),
            None,
        )
        .unwrap();
    assert_eq!(&bits[0..4], &[0, 0, 128, 128]);
    assert_eq!(
        &bits[4..8],
        &[128, 0, 0, 128],
        "overlap is blue, not purple or double-opacity"
    );
    assert_eq!(&bits[8..12], &bits[4..8]);
    assert_eq!(&bits[12..], &[0; 4]);
}

#[test]
fn indexed_products_follow_source_and_crop_not_consumer_or_destination() {
    let size = (96, 40);
    let mut scene = fill(15, 204, 3.);
    scene.layers[0].opacity = 87;
    scene.layers[0].clip.width = 96;
    scene.layers.push(Section {
        key: Key::new("second", 1),
        ink: scene.layers[0].ink.clone(),
        origin: (45, 0),
        clip: scene.layers[0].clip,
        opacity: 170,
    });
    scene.isolates = vec![0, 1];
    let mut index = IsolationProducts::new(65536, std::num::NonZeroUsize::MIN);
    let check = |s: &Sections, store: &mut IsolationProducts, repair: Option<&Region>| {
        let mut actual = vec![0x51; (size.0 * size.1 * 4) as usize];
        let mut expected = actual.clone();
        let executor = || IssueExecutor::NativeControl(NonZeroU32::MIN);
        s.issue_on(
            &mut expected,
            size,
            executor(),
            &Selection::default(),
            repair,
        )
        .unwrap();
        let stats = s
            .issue_indexed(&mut actual, size, executor(), store, repair)
            .unwrap();
        assert_eq!(actual, expected);
        (stats.isolated, stats.ready)
    };
    let outside = Region::new([Rect {
        x: 0,
        y: 36,
        width: 96,
        height: 2,
    }]);
    assert_eq!(check(&scene, &mut index, Some(&outside)), (0, 0));
    assert_eq!(index.retained_bytes(), 0);
    assert_eq!(
        check(&scene, &mut index, None),
        (1, 0),
        "one cold producer for both reads"
    );
    let original_bytes = index.retained_bytes();
    assert!(original_bytes > 0);
    assert_eq!(
        check(&scene, &mut index, None),
        (0, 1),
        "one import for both reads"
    );
    scene.layers[1].clip.width = 66;
    scene.physical.take();
    assert_eq!(check(&scene, &mut index, None), (1, 1));
    assert!(index.retained_bytes() < original_bytes);
    scene.layers[0].ink = fill(16, 204, 3.).layers.pop().unwrap().ink;
    scene.physical.take();
    assert_eq!(
        check(&scene, &mut index, None),
        (1, 1),
        "earlier publication cannot evict an already bound read"
    );
    let mut denied = IsolationProducts::new(0, std::num::NonZeroUsize::MIN);
    assert_eq!(check(&scene, &mut denied, None), (2, 0));
    assert_eq!(denied.retained_bytes(), 0);
}

#[test]
fn byte_pressure_is_independent_of_entry_count_and_inflight_leases() {
    let mut scene = fill(15, 204, 3.);
    scene.layers[0].opacity = 128;
    let b = scene.layers[0]
        .ink
        .bounds()
        .visible((0, 0), scene.layers[0].clip);
    let bytes = u64::from(b.width) * u64::from(b.height) * 4;
    let mut store = &mut IsolationProducts::new(bytes, std::num::NonZeroUsize::new(4).unwrap());
    let create =
        || Arc::new(RasterImage::from_bgra(vec![0; bytes as usize], b.width, b.height).unwrap());
    let new_scene = fill(15, 205, 3.);
    let Request::Produce(Some(parent)) = store.request(&new_scene.layers[0], b) else {
        panic!()
    };
    let Request::Produce(Some(child)) = store.request(&scene.layers[0], b) else {
        panic!()
    };
    let old = create();
    store.publish(child, &old);
    // The pending parent neither reserves the budget nor hides the child
    // from a second consumer.
    assert!(
        matches!(store.request(&scene.layers[0], b), Request::Ready(ref i) if Arc::ptr_eq(i, &old))
    );
    let next = create();
    store.publish(parent, &next);
    assert!(!Arc::ptr_eq(&old, &next));
    assert_eq!(Arc::strong_count(&old), 1);
    assert_eq!(store.retained_bytes(), bytes);
    assert_eq!(Arc::strong_count(&next), 2);
    assert_eq!(store.pressure(), (1, 0));
    let Request::Produce(Some(late)) = store.request(&scene.layers[0], b) else {
        panic!()
    };
    drop(scene);
    store.publish(late, &old);
    assert_eq!(store.pressure(), (1, 0));
    assert!(matches!(
        store.request(&new_scene.layers[0], b),
        Request::Ready(_)
    ));
}

fn fill(height: u32, alpha: u8, radius: f32) -> Sections {
    let clip = Rect {
        x: 0,
        y: 0,
        width: 48,
        height: 40,
    };
    let ink = CanvasInk::prepare(
        &[Command::Fill {
            bounds: Bounds::new(4., 3., 36., height as f32),
            radius,
            color: Color::rgba(123, 87, 54, alpha),
        }],
        1.,
        &mut Default::default(),
    );
    Sections {
        layers: vec![Section {
            key: Key::new("fill", 0),
            ink: Arc::new(ink),
            origin: (0, 0),
            clip,
            opacity: 255,
        }],
        isolates: vec![],
        ..Default::default()
    }
}

#[test]
fn graph_waits_for_both_required_native_images_and_preserves_the_repair_gap() {
    use retinue_render::work::{Executor, Graph, Limits};
    let mut scene = fill(20, 230, 2.);
    scene.layers[0].opacity = 110;
    let mut second = fill(18, 220, 4.).layers.pop().unwrap();
    second.opacity = 150;
    second.origin = (5, 0);
    scene.layers.push(second);
    scene.isolates = vec![0, 1];
    let scene = Arc::new(scene);
    let size = (48, 40);
    let repairs = Region::new([4, 21].map(|x| Rect {
        x,
        y: 4,
        width: 5,
        height: 12,
    }));
    let initial = vec![0x54; size.0 as usize * size.1 as usize * 4];
    let mut reference = initial.clone();
    scene
        .issue_on(
            &mut reference,
            size,
            IssueExecutor::NativeControl(NonZeroU32::MIN),
            &Selection::default(),
            Some(&repairs),
        )
        .unwrap();
    for lanes in [1, 4].map(|w| std::num::NonZeroUsize::new(w).unwrap()) {
        let pool = Executor::new(Limits {
            participants: lanes,
            tasks: 1,
        });
        let mut graph = Graph::default();
        let Target::Pending(mut result) = scene.enqueue(
            &mut graph,
            initial.clone(),
            size,
            Some(&repairs),
            &Default::default(),
            lanes,
        ) else {
            panic!("expected repair")
        };
        assert_eq!(graph.task_count(), 3);
        assert!(result.take().is_none());
        let done = pool.submit_frame(graph, || {}).unwrap().wait().unwrap();
        assert_eq!(done.completed, 3);
        assert_eq!(result.take().unwrap().unwrap(), reference);
        let mut graph = Graph::default();
        let Target::Unchanged(same) = scene.enqueue(
            &mut graph,
            initial.clone(),
            size,
            Some(&Region::default()),
            &Default::default(),
            lanes,
        ) else {
            panic!("empty repair must not dispatch")
        };
        assert_eq!(same, initial);
        assert_eq!(graph.task_count(), 0);
    }
}

#[test]
fn destination_load_uses_only_proven_overwrites_in_target_space() {
    let screen = Rect {
        x: 0,
        y: 0,
        width: 48,
        height: 40,
    };
    let clip = Rect {
        x: 6,
        y: 4,
        width: 23,
        height: 17,
    };
    let sparse = Region::new([
        Rect {
            width: 11,
            ..screen
        },
        Rect {
            x: 17,
            width: 31,
            ..screen
        },
    ]);
    for (radius, alpha, opacity, eliminated) in [
        (0., 255, 255, true),
        (1., 255, 255, false),
        (0., 254, 255, false),
        (0., 255, 130, false),
    ] {
        let local = Sections::from_layers(fill(32, alpha, radius).layers);
        let scene = Sections::compose([Mount::new(
            Sections::group(Arc::new(local), screen, opacity),
            (-2, -1),
            clip,
        )]);
        let mut actual = vec![73; 48 * 40 * 4];
        let run = |s: &Sections, pixels: &mut [u8]| {
            s.issue_on(
                pixels,
                (48, 40),
                IssueExecutor::NativeControl(NonZeroU32::MIN),
                &Default::default(),
                Some(&sparse),
            )
            .unwrap()
        };
        let stats = run(&scene, &mut actual);
        let saving = if eliminated {
            sparse.intersection(clip).area()
        } else {
            0
        };
        assert_eq!(stats.cleared_pixels, sparse.area() - saving);
        let control = Sections {
            overwrite: Rect::default(),
            ..scene
        };
        let mut expected = vec![73; 48 * 40 * 4];
        run(&control, &mut expected);
        assert_eq!(actual, expected);
    }
}

#[test]
fn visibility_eliminates_reads_not_shared_producers_or_underlying_damage() {
    let screen = Rect {
        x: 0,
        y: 0,
        width: 96,
        height: 40,
    };
    let left = Rect {
        x: 4,
        y: 3,
        width: 36,
        height: 32,
    };
    let right = Rect { x: 52, ..left };
    let behind = Arc::new(Sections::from_layers(fill(32, 200, 4.).layers));
    let translucent = Sections::group(behind.clone(), left, 150);
    let front = Arc::new(Sections::from_layers(fill(32, 255, 0.).layers));
    let scene = |cover_both| {
        let mut mounts = vec![
            Mount::new(behind.clone(), (0, 0), screen),
            Mount::new(translucent.clone(), (0, 0), screen),
            Mount::new(translucent.clone(), (48, 0), screen),
            Mount::new(front.clone(), (0, 0), left),
        ];
        if cover_both {
            mounts.push(Mount::new(front.clone(), (48, 0), right));
        }
        Sections::compose(mounts)
    };
    let draw = |s: &Sections, r: Rect, pixels: &mut [u8]| {
        s.issue_on(
            pixels,
            (96, 40),
            IssueExecutor::NativeControl(NonZeroU32::MIN),
            &Default::default(),
            Some(&r.into()),
        )
        .unwrap()
        .isolated
    };

    let hidden = scene(true);
    assert!(equivalents::Candidate::declare(&hidden).is_empty());
    assert!(issue::Declaration::new(&hidden).sources.is_empty());
    let mut pixels = vec![0; 96 * 40 * 4];
    assert_eq!(draw(&hidden, screen, &mut pixels), 0);
    let visible = scene(false);
    assert_eq!(issue::Declaration::new(&visible).sources.len(), 1);
    assert_eq!(draw(&visible, left, &mut pixels), 0);
    let repair = hidden.changes(&visible).regions((96, 40));
    assert!(repair.intersects(right));
    assert_eq!(draw(&visible, repair.bounds(), &mut pixels), 1);

    let reference = scene(false);
    assert!(reference.visibility.set(Box::default()).is_ok());
    let mut full = vec![0; pixels.len()];
    draw(&reference, screen, &mut full);
    assert!(pixels == full);
}

#[test]
fn occlusion_keeps_holes_and_stops_at_native_boundaries() {
    let screen = Rect {
        x: 0,
        y: 0,
        width: 48,
        height: 40,
    };
    let back = Arc::new(Sections::from_layers(fill(32, 190, 3.).layers));
    let cover = |clip, alpha, radius| {
        Mount::new(
            Arc::new(Sections::from_layers(fill(32, alpha, radius).layers)),
            (0, 0),
            clip,
        )
    };
    let first = || Mount::new(back.clone(), (0, 0), screen);
    let gap = Sections::compose([
        first(),
        cover(
            Rect {
                width: 20,
                ..screen
            },
            255,
            0.,
        ),
        cover(
            Rect {
                x: 21,
                width: 27,
                ..screen
            },
            255,
            0.,
        ),
    ]);
    let result = gap.visibility().clip(0, screen);
    assert_eq!(
        result,
        Rect {
            x: 20,
            y: 3,
            width: 1,
            height: 32
        }
    );
    let split = Sections::compose([
        first(),
        cover(
            Rect {
                x: 12,
                width: 9,
                ..screen
            },
            255,
            0.,
        ),
    ]);
    assert_eq!(split.visibility().clip(0, screen), screen);
    for (alpha, radius) in [(250, 0.), (255, 2.)] {
        let unsafe_cover = Sections::compose([first(), cover(screen, alpha, radius)]);
        assert_eq!(unsafe_cover.visibility().clip(0, screen), screen);
    }
    let barrier = Sections::compose([
        cover(Rect { width: 6, ..screen }, 255, 0.),
        first(),
        Mount::new(
            Arc::new(Sections::native(screen, |_| Ok(()))),
            (0, 0),
            screen,
        ),
        cover(screen, 255, 0.),
    ]);
    assert_eq!(barrier.visibility().clip(1, screen), screen);
}

#[test]
fn changing_extent_of_same_translucent_rect_repairs_only_the_difference() {
    let size = (48, 40);
    let mut pixels = vec![0; 48 * 40 * 4];
    let mut old = fill(20, 217, 0.);
    let issue = |s: &Sections, buf: &mut [u8], region: Option<&Region>| {
        s.issue_on(
            buf,
            size,
            IssueExecutor::NativeControl(NonZeroU32::MIN),
            &Default::default(),
            region,
        )
        .unwrap()
    };
    issue(&old, &mut pixels, None);
    for height in [24, 16] {
        let new = fill(height, 217, 0.);
        let damage = old.changes(&new).regions(size);
        assert_eq!(damage.area(), if height == 24 { 36 * 4 } else { 36 * 8 });
        assert_eq!(
            issue(&new, &mut pixels, Some(&damage)).cleared_pixels,
            damage.area()
        );
        let mut fresh = vec![0; pixels.len()];
        issue(&new, &mut fresh, None);
        assert_eq!(pixels, fresh);
        old = new;
    }
    assert_eq!(
        old.changes(&fill(16, 216, 0.)).regions(size).area(),
        36 * 16
    );
    assert_eq!(
        old.changes(&fill(20, 217, 2.)).regions(size).area(),
        36 * 20
    );
}

#[test]
fn a_curve_crossing_two_repairs_does_not_write_the_gap() {
    let cuts = [12, 26].map(|x| Rect {
        x,
        y: 10,
        width: 3,
        height: 6,
    });
    let repair = Region::new(cuts);
    let mut pixels = vec![0x51; 48 * 40 * 4];
    let stats = fill(25, 217, 8.)
        .issue_on(
            &mut pixels,
            (48, 40),
            IssueExecutor::NativeControl(NonZeroU32::MIN),
            &Selection::default(),
            Some(&repair),
        )
        .unwrap();
    assert_eq!(stats.cleared_pixels, 36);
    for (i, p) in pixels.chunks_exact(4).enumerate() {
        let changed = cuts
            .iter()
            .any(|r| r.contains((i % 48) as f64, (i / 48) as f64));
        assert_eq!(p != [0x51; 4], changed, "write at pixel {i}");
    }
}

#[test]
fn a_changed_leaf_does_not_replay_a_disjoint_curve_in_the_same_canvas() {
    let size = (48, 40);
    let canvas = |height| {
        let mut s = fill(1, 200, 0.);
        s.layers[0].ink = Arc::new(CanvasInk::prepare(
            &[
                Command::Fill {
                    bounds: Bounds::new(1., 1., 13., 12.),
                    radius: 4.,
                    color: Color::rgb(0xfe4466),
                },
                Command::Fill {
                    bounds: Bounds::new(10., 20., 26., height),
                    radius: 0.,
                    color: Color::rgba(4, 8, 16, 120),
                },
            ],
            1.,
            &mut Default::default(),
        ));
        s
    };
    let mut data = vec![0; 48 * 40 * 4];
    let issue = |s: &Sections, bytes: &mut [u8], repair: Option<&Region>| {
        s.issue_on(
            bytes,
            size,
            IssueExecutor::NativeControl(NonZeroU32::MIN),
            &Default::default(),
            repair,
        )
        .unwrap()
    };
    let (a, b) = (canvas(7.), canvas(9.));
    issue(&a, &mut data, None);
    let demand = a.changes(&b).regions(size);
    assert_eq!(demand.area(), 52);
    assert_eq!(issue(&b, &mut data, Some(&demand)).cleared_pixels, 52);
    let mut reference = vec![0; data.len()];
    issue(&b, &mut reference, None);
    assert_eq!(data, reference);
}

#[test]
fn nesting_places_programs_without_allocating_a_raster_or_clearing_between_siblings() {
    use retinue_render::work::{Executor, Graph, Limits};
    let rect = |x, width| Rect {
        x,
        y: 0,
        width,
        height: 24,
    };
    let mut translucent = fill(14, 255, 0.);
    translucent.layers[0].ink = Arc::new(CanvasInk::prepare(
        &[Command::Fill {
            bounds: Bounds::new(4., 3., 36., 14.),
            radius: 0.,
            color: Color::rgb(0xffffff),
        }],
        1.,
        &mut Default::default(),
    ));
    translucent.layers[0].opacity = 128;
    translucent.isolates.push(0);
    let translucent = Arc::new(translucent);
    let base = Arc::new(fill(20, 255, 0.));
    let inside = Arc::new(Sections::compose([
        Mount::new(translucent.clone(), (2, 0), rect(8, 10)),
        Mount::new(translucent, (22, 0), rect(28, 10)),
    ]));
    let root = |offset| {
        Sections::compose([
            Mount::new(base.clone(), (0, 0), rect(0, 50)),
            Mount::new(inside.clone(), (offset, 0), rect(0, 46)),
        ])
    };
    let (a, b) = (Arc::new(root(-4)), Arc::new(root(0)));
    let changed = a.changes(&b).regions((50, 24));
    assert!(std::ptr::eq(a.runs().next().unwrap().0, base.as_ref()));
    assert!(a.changes(&root(-4)).regions((50, 24)).is_empty());
    let pool = Executor::new(Limits {
        participants: std::num::NonZeroUsize::MIN,
        tasks: 1,
    });
    let draw = |program: &Arc<Sections>, buf, repair| {
        let mut graph = Graph::default();
        let Target::Pending(mut output) = program.enqueue(
            &mut graph,
            buf,
            (50, 24),
            repair,
            &Default::default(),
            std::num::NonZeroUsize::MIN,
        ) else {
            panic!("expected paint")
        };
        assert_eq!(
            graph.task_count(),
            2,
            "one shared isolation and one target; no mount images"
        );
        pool.submit_frame(graph, || {}).unwrap().wait().unwrap();
        output.take().unwrap().unwrap()
    };
    let clear = || vec![0xaa; 50 * 24 * 4];
    let before = draw(&a, clear(), None);
    let pixel = |x| &before[(7 * 50 + x) * 4..(7 * 50 + x + 1) * 4];
    assert_eq!(pixel(3usize), [0; 4]);
    assert_eq!(
        pixel(16),
        [54, 87, 123, 255],
        "the child did not clear the base"
    );
    assert_eq!(
        pixel(5)[3],
        255,
        "the child is composited over the opaque base"
    );
    assert_ne!(pixel(5), pixel(16));
    assert_eq!(
        pixel(5),
        pixel(25),
        "both placements use the same local crop"
    );
    assert_eq!(pixel(40), [0; 4]);
    assert_eq!(draw(&b, before, Some(&changed)), draw(&b, clear(), None));
}

#[test]
fn surface_reuses_only_demanded_finished_images_and_zero_budget_still_draws() {
    use retinue_render::work::{Executor, Graph, Limits};
    let lanes = std::num::NonZeroUsize::MIN;
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 1,
    });
    let mut local = fill(10, 255, 0.);
    local.layers[0].opacity = 128;
    local.isolates.push(0);
    let root = Arc::new(local);
    let render = |products, repair| {
        let mut graph = Graph::default();
        let mut image = root.encode_surface(
            &mut graph,
            (48, 40),
            repair,
            products,
            lanes,
            |team, ink| {
                let mut buf = vec![0; 48 * 40 * 4];
                let mut p = Painter::hosted(&mut buf, 48, 40, team).unwrap();
                ink.unwrap().paint(&mut p);
                p.finish().unwrap();
                Ok(buf)
            },
        );
        let tasks = graph.task_count();
        pool.submit_frame(graph, || {}).unwrap().wait().unwrap();
        (tasks, image.take().unwrap().unwrap())
    };
    let bank = SurfaceProducts::default();
    let empty_corner = Region::from(Rect {
        x: 40,
        y: 35,
        width: 2,
        height: 2,
    });
    assert_eq!(render(&bank, Some(&empty_corner)).0, 1);
    let (cold, expected) = render(&bank, None);
    assert_eq!(cold, 2);
    assert_eq!(render(&bank, None), (1, expected.clone()));
    let denied = SurfaceProducts::new(0, lanes);
    for _ in 0..2 {
        assert_eq!(render(&denied, None), (2, expected.clone()));
    }
}
