use super::*;
use crate::drawing::PixelLayers;
use retinue_render::{
    CacheHint,
    painter::{TextLine, load_overlay_font},
};
use std::rc::Rc;

fn render(surface: &mut ViewSurface, recording: PixelLayers) -> (Vec<u8>, Damage) {
    let size = (recording.width(), recording.height());
    let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
    let mut painter = Painter::new(&mut pixels, size.0, size.1).unwrap();
    let damage = surface
        .draw(
            recording.finish(),
            &mut painter,
            Rect {
                width: size.0,
                height: size.1,
                ..Rect::default()
            },
            |_, _| {},
        )
        .unwrap();
    painter.finish().unwrap();
    (pixels, damage)
}

fn reference(recording: PixelLayers) -> Vec<u8> {
    let size = (recording.width(), recording.height());
    let mut tree = crate::runtime::ViewTree::new(recording.finish(), || {});
    tree.update(size, 1.0).unwrap();
    let mut renderer = Renderer::new(ResidencyPolicy::overlay(0));
    renderer.prepare(tree.frame(), RasterMode::Replay);
    let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
    let mut painter = Painter::new(&mut pixels, size.0, size.1).unwrap();
    renderer.draw_with(
        tree.frame(),
        &mut painter,
        Rect {
            width: size.0,
            height: size.1,
            ..Rect::default()
        },
        |_, _| {},
    );
    painter.finish().unwrap();
    pixels
}

#[test]
fn isolated_opacity_applies_once_and_departure_does_not_fade_an_already_faded_source() {
    let mut surface = ViewSurface::default();
    let key = Key::from("compound");
    let rect = Rect {
        x: 0,
        y: 0,
        width: 16,
        height: 8,
    };
    let record = |live, alpha| {
        let mut p = PixelLayers::new((16, 8));
        if live {
            p.clipped_section(key, rect, rect);
            p.section_alpha(alpha);
            p.fill_rounded_rect(0, 0, 8, 8, 0, [255; 4]);
            p.fill_rounded_rect(4, 0, 8, 8, 0, [255; 4]);
        } else {
            p.departing_section_alpha(key, (0, 0), rect, alpha);
        }
        p.section(Key::from("foreground"), rect);
        p.fill_rounded_rect(14, 0, 2, 8, 0, [255; 4]);
        p
    };
    for (live, alpha) in [(true, 128), (false, 64), (true, 200), (true, 255)] {
        let (bytes, _) = render(&mut surface, record(live, alpha));
        for x in [2, 6, 10] {
            assert!(bytes[(3 * 16 + x) * 4 + 3].abs_diff(alpha) <= 1);
        }
        assert_eq!(bytes[(3 * 16 + 15) * 4 + 3], 255);
    }
}

#[test]
fn retained_layers_match_fresh_views_through_move_reorder_resize_and_removal() {
    let mut retained = ViewSurface::default();
    let mut pixels = Vec::new();
    for (width, order, shift, color) in [
        (100, vec![0, 1], 0, 80),
        (100, vec![0, 1], 0, 80),
        (100, vec![0, 1], 0, 160),
        (100, vec![0, 1], 8, 160),
        (120, vec![0, 1], 8, 160),
        (120, vec![1, 0], 8, 160),
        (120, vec![1], 8, 160),
        (120, vec![], 8, 160),
        (120, vec![0, 1], 0, 80),
    ] {
        let record = || {
            let mut recording = PixelLayers::new((width, 80));
            for i in &order {
                let x = 4 + *i as u32 * 10 + shift;
                recording.section(
                    Key::new("item", *i),
                    Rect {
                        x,
                        y: 4,
                        width: 50,
                        height: 50,
                    },
                );
                recording.fill_rounded_rect(x, 4, 50, 50, 4, [color, *i as u8 * 90, 25, 180]);
            }
            recording
        };
        let size = (width, 80);
        let repair = retained
            .update(record().finish(), size)
            .unwrap()
            .regions(size);
        pixels.resize(width as usize * 80 * 4, 0);
        let mut painter = Painter::new(&mut pixels, width, 80).unwrap();
        painter.repair(&repair);
        painter.clear();
        retained.prepare_rasters(&repair);
        retained.draw_prepared(&mut painter, repair.bounds(), |_, _| {});
        painter.finish().unwrap();
        assert!(
            pixels == reference(record()),
            "repair mismatch: {width}/{order:?}/{shift}/{color}"
        );
        let generation = retained.frame().generation();
        assert_eq!(render(&mut retained, record()).1, Damage::None);
        assert_eq!(retained.frame().generation(), generation);
    }
}

#[test]
fn local_pixel_drawing_matches_direct_paint_and_translation_reuses_it() {
    let font = Rc::new(load_overlay_font().unwrap());
    let size = (240, 170);
    let mut surface = ViewSurface::default();
    let mut program = None;
    for shift in [0, 9] {
        let mut recording = PixelLayers::new(size);
        recording.section(
            Key::new("card", 0),
            Rect {
                x: 34 + shift,
                y: 23,
                width: 160,
                height: 110,
            },
        );
        recording.draw_ring(65 + shift, 64, 16, 3, [90, 170, 220, 180]);
        recording.draw_text_vertically_centered(
            &font,
            TextLine::new(40 + shift, 80, 20),
            16.0,
            "Relic rewards",
            [255; 4],
        );
        let actual = render(&mut surface, recording).0;
        let mut expected = vec![0; actual.len()];
        let mut painter = Painter::new(&mut expected, size.0, size.1).unwrap();
        painter.draw_ring(65 + shift, 64, 16, 3, [90, 170, 220, 180]);
        let shaped = crate::drawing::text::font::TextFace::for_font(&font)
            .unwrap()
            .shape("Relic rewards", 16.0)
            .unwrap();
        shaped.prepare().unwrap().draw(
            &mut painter,
            (
                f64::from(40 + shift),
                80.0 + (20.0 - f64::from(shaped.layout().height())) / 2.0,
            ),
            1.0,
            retinue_render::Color::rgb(0xffffff),
        );
        painter.finish().unwrap();
        assert!(actual == expected, "native label differs at shift={shift}");
        let current = surface.frame().instances()[0].program.id();
        if let Some(previous) = program.replace(current) {
            assert_eq!(current, previous);
        }
    }
}

#[test]
fn optional_overlay_layers_are_released_on_close() {
    let mut surface = ViewSurface::with_layers(ResidencyPolicy::overlay(0), LayerPolicy::overlay());
    let bounds = Rect {
        width: 80,
        height: 80,
        ..Rect::default()
    };
    for _ in 0..16 {
        let mut recording = PixelLayers::new((80, 80));
        recording.cached_section(Key::new("card", 0), bounds, CacheHint::Stable);
        for i in 0..64 {
            recording.fill_rounded_rect(i % 8 * 10, i / 8 * 10, 8, 8, 2, [80, 120, 160, 255]);
        }
        render(&mut surface, recording);
    }
    assert!(surface.residency_stats().live_bytes > 0);
    assert!(surface.residency_stats().live_bytes <= ResidencyPolicy::overlay(0).peak_bytes);
    surface.clear_cache();
    assert_eq!(surface.residency_stats().live_bytes, 0);
}

#[test]
fn adding_popup_does_not_rerecord_background() {
    let mut surface = ViewSurface::default();
    let mut background = None;
    for popup in [false, true, false, true] {
        let mut recording = PixelLayers::new((120, 80));
        recording.section(
            Key::new("card", 0),
            Rect {
                x: 10,
                y: 10,
                width: 90,
                height: 60,
            },
        );
        recording.fill_rounded_rect(10, 10, 90, 60, 6, [20, 40, 60, 255]);
        if popup {
            recording.section(
                Key::new("popup", 0),
                Rect {
                    x: 30,
                    y: 20,
                    width: 50,
                    height: 40,
                },
            );
            recording.fill_rounded_rect(30, 20, 50, 40, 4, [180, 70, 20, 180]);
        }
        render(&mut surface, recording);
        let id = surface.frame().instances()[0].program.id();
        if let Some(previous) = background.replace(id) {
            assert_eq!(id, previous);
        }
    }
}

#[test]
fn disclosure_reuses_published_program_in_order_and_releases_it_at_rest() {
    let mut surface = ViewSurface::default();
    let big = Key::new("expanded", 0);
    let small = Key::new("collapsed", 0);
    let overlay = Key::new("overlay", 0);
    let record = |expanded, height, retain: bool| {
        let mut p = PixelLayers::new((80, 80));
        let viewport = Rect {
            x: 4,
            y: 4,
            width: 50,
            height,
        };
        let natural: u32 = if expanded { 40 } else { 10 };
        if retain && !expanded {
            p.departing_section(
                big,
                (4, 4),
                Rect {
                    y: 14,
                    height: height.saturating_sub(10),
                    ..viewport
                },
            );
        }
        p.clipped_section(
            if expanded { big } else { small },
            Rect {
                height: natural,
                ..viewport
            },
            viewport,
        );
        p.fill_rounded_rect(4, 4, 50, natural, 0, [50, 0, 0, 255]);
        p.section(overlay, viewport);
        p.fill_rounded_rect(4, 4, 5, 5, 0, [0, 80, 0, 255]);
        p.finish()
    };
    surface.update(record(true, 40, false), (80, 80)).unwrap();
    let id = surface.frame().instances()[0].program.id();
    for height in [40, 30, 20] {
        surface
            .update(record(false, height, true), (80, 80))
            .unwrap();
        let layers = surface.frame().instances();
        assert_eq!(
            layers.iter().map(|l| l.key).collect::<Vec<_>>(),
            [big, small, overlay]
        );
        assert_eq!(layers[0].program.id(), id);
        assert_eq!(
            layers[0].clip(),
            Rect {
                x: 4,
                y: 14,
                width: 50,
                height: height - 10
            }
        );
    }
    surface.update(record(true, 20, false), (80, 80)).unwrap();
    assert_eq!(surface.frame().instances()[0].program.id(), id);
    for (height, retain) in [(20, false), (10, true), (30, true)] {
        surface
            .update(record(false, height, retain), (80, 80))
            .unwrap();
        assert_eq!(
            surface
                .frame()
                .instances()
                .iter()
                .map(|l| l.key)
                .collect::<Vec<_>>(),
            [small, overlay]
        );
    }
    surface.update(record(true, 40, false), (80, 80)).unwrap();
    surface.update(record(false, 30, true), (80, 80)).unwrap();
    surface.unmount();
    surface.update(record(false, 30, true), (80, 80)).unwrap();
    assert_eq!(surface.frame().instances().len(), 2);
}

#[test]
fn disclosure_does_not_replay_external_host_callbacks_after_removal() {
    let size = (80, 80);
    let viewport = Rect {
        width: 60,
        height: 40,
        ..Default::default()
    };
    let old = Key::new("live-host-slot", 0);
    let mut surface = ViewSurface::default();
    let mut live = PixelLayers::new(size);
    live.section(old, viewport);
    live.commands.push(retinue_render::Command::External {
        key: old,
        bounds: crate::Bounds::new(0.0, 0.0, 60.0, 40.0),
    });
    surface.update(live.finish(), size).unwrap();
    assert!(surface.frame().has_external_paint());
    let mut closed = PixelLayers::new(size);
    closed.departing_section(old, (0, 0), viewport);
    surface.update(closed.finish(), size).unwrap();
    assert!(surface.frame().instances().is_empty());
}

#[test]
fn partial_repair_preserves_other_live_caches_but_removal_releases_them() {
    let record = |count| {
        let mut recording = PixelLayers::new((160, 80));
        for card in 0..count {
            let x = 4 + card * 80;
            recording.cached_section(
                Key::new("card", u64::from(card)),
                Rect {
                    x,
                    y: 4,
                    width: 64,
                    height: 64,
                },
                CacheHint::Stable,
            );
            for i in 0..64 {
                recording.fill_rounded_rect(
                    x + i % 8 * 8,
                    4 + i / 8 * 8,
                    6,
                    6,
                    2,
                    [80, 120, 160, 255],
                );
            }
        }
        recording
    };
    let mut surface = ViewSurface::with_layers(ResidencyPolicy::overlay(0), LayerPolicy::overlay());
    let mut pixels = Vec::new();
    for _ in 0..16 {
        pixels = render(&mut surface, record(2)).0;
    }
    let bytes = surface.residency_stats().selected_bytes;
    assert!(bytes > 0);
    let expected = pixels.clone();
    let repair = retinue_render::damage::Region::new([Rect {
        x: 4,
        y: 4,
        width: 64,
        height: 64,
    }]);
    let mut painter = Painter::new(&mut pixels, 160, 80).unwrap();
    painter.repair(&repair);
    painter.clear();
    surface.prepare_rasters(&repair);
    surface.draw_prepared(&mut painter, repair.bounds(), |_, _| {});
    painter.finish().unwrap();
    assert_eq!(pixels, expected);
    assert_eq!(surface.residency_stats().selected_bytes, bytes);
    assert_eq!(surface.renderer.borrow().stats.preparation_tasks, 0);
    surface.update(record(1).finish(), (160, 80)).unwrap();
    let mut painter = Painter::new(&mut pixels, 160, 80).unwrap();
    painter.repair(&retinue_render::damage::Region::default());
    surface.prepare_rasters(&repair);
    surface.draw_prepared(&mut painter, repair.bounds(), |_, _| {});
    painter.finish().unwrap();
    assert!(surface.residency_stats().selected_bytes < bytes);
    assert_eq!(surface.renderer.borrow().stats.preparation_tasks, 0);
    assert!(!surface.has_deferred());
}
