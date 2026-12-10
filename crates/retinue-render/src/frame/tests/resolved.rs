use super::*;

#[test]
fn resolved_content_and_placement_share_damage_without_touching_other_items() {
    for scale in [1.0, 1.25, 2.0] {
        let mut frame = PaintFrame::default();
        frame
            .replace(
                SIZE,
                scale,
                vec![item(1, 0, (12, 18), scale), item(2, 0, (90, 80), scale)],
                vec![],
            )
            .unwrap();
        let before = frame.snapshot();
        let damage = frame
            .patch_resolved(
                [PaintUpdate {
                    index: 0,
                    program: item(1, 1, (0, 0), scale).program,
                    cache: CachePolicy::Prefer,
                }],
                [PlacementUpdate {
                    index: 0,
                    origin: (-3, 22),
                    clip: Rect {
                        x: 8,
                        y: 14,
                        width: 48,
                        height: 25,
                    },
                }],
                [],
            )
            .unwrap();
        assert_eq!(frame.generation, before.frame().generation + 1);
        assert_eq!(before.frame().instances()[0].origin(), (12, 18));
        for r in [
            before.frame().instances()[0].visible_bounds(),
            frame.instances()[0].visible_bounds(),
        ] {
            assert_eq!(
                damage.regions(SIZE).intersection(r).area(),
                r.width as u64 * r.height as u64
            );
        }
        assert_eq!(placement(&frame)[1], placement(before.frame())[1]);
        let generation = frame.generation;
        assert_eq!(
            frame
                .patch_resolved(
                    [],
                    [PlacementUpdate {
                        index: 1,
                        origin: (90, 80),
                        clip: Rect {
                            width: 1000,
                            height: 1000,
                            ..Rect::default()
                        },
                    }],
                    []
                )
                .unwrap(),
            Damage::None
        );
        assert_eq!(frame.generation, generation);
    }
}

#[test]
fn resolved_patch_validates_all_updates_before_mutation() {
    let mut frame = PaintFrame::default();
    frame
        .replace(SIZE, 1.0, vec![item(1, 0, (10, 10), 1.0)], vec![])
        .unwrap();
    let generation = frame.generation;
    for indices in [vec![0, 1], vec![0, 0]] {
        let result = frame.patch_resolved(
            [PaintUpdate {
                index: 0,
                program: item(1, 1, (0, 0), 1.0).program,
                cache: CachePolicy::Never,
            }],
            indices.into_iter().map(|index| PlacementUpdate {
                index,
                origin: (20, 30),
                clip: viewport(),
            }),
            [],
        );
        assert!(result.is_err());
        assert_eq!(frame.generation, generation);
        assert_eq!(frame.instances()[0].origin(), (10, 10));
        assert_eq!(frame.instances()[0].program.key().revision, 0);
    }
    frame
        .replace_with_properties(
            SIZE,
            1.0,
            vec![PaintInstance::with_properties(
                1.into(),
                item(1, 0, (0, 0), 1.0).program,
                PropertyBinding::default(),
            )],
            vec![],
            PropertyDefinitions::default(),
        )
        .unwrap();
    let generation = frame.generation;
    assert!(
        frame
            .patch_resolved(
                [],
                [PlacementUpdate {
                    index: 0,
                    origin: (20, 30),
                    clip: viewport(),
                }],
                []
            )
            .is_err()
    );
    assert_eq!(frame.generation, generation);
}

#[test]
fn group_metadata_shares_the_placement_journal_and_validates_atomically() {
    let mut frame = PaintFrame::default();
    frame
        .replace(
            SIZE,
            1.0,
            vec![item(1, 0, (0, 0), 1.0)],
            vec![PaintGroup {
                key: "collection".into(),
                instances: 0..1,
                context: OptimizationContext::default(),
            }],
        )
        .unwrap();
    let generation = frame.generation;
    let placement = || PlacementUpdate {
        index: 0,
        origin: (5, 8),
        clip: viewport(),
    };
    assert!(
        frame
            .patch_resolved(
                [],
                [placement()],
                [GroupUpdate {
                    index: 0,
                    context: OptimizationContext::default().with(CollectionContext {
                        rows: vec![crate::CollectionRow {
                            key: 0.into(),
                            instances: 0..2
                        }],
                        ..CollectionContext::default()
                    }),
                }]
            )
            .is_err()
    );
    assert_eq!(frame.generation, generation);
    assert_eq!(frame.instances()[0].origin(), (0, 0));
    frame
        .patch_resolved(
            [],
            [placement()],
            [GroupUpdate {
                index: 0,
                context: OptimizationContext::default().with(CacheHint::Conditional),
            }],
        )
        .unwrap();
    assert_eq!(frame.generation, generation + 1);
}
