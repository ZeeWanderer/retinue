use super::*;
use retinue_frame::sections::{IssueExecutor, Sections};
use retinue_render::{
    damage::{Damage, Region},
    painter::{Painter, TextLine, load_overlay_font},
};
use std::{num::NonZeroU32, rc::Rc};

fn resolve(previous: &Sections, drawing: PixelLayers) -> Sections {
    Sections::resolve(drawing.finish(), Some(previous), &mut Default::default())
}

fn paint(scene: &Sections, buf: &mut [u8], size: (u32, u32), repair: Option<&Region>) {
    scene
        .issue_on(
            buf,
            size,
            IssueExecutor::NativeControl(NonZeroU32::MIN),
            &Default::default(),
            repair,
        )
        .unwrap();
}

#[test]
fn isolated_opacity_applies_once_and_departure_does_not_fade_an_already_faded_source() {
    let mut scene = Sections::default();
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
        scene = resolve(&scene, record(live, alpha));
        let mut bytes = vec![0; 16 * 8 * 4];
        paint(&scene, &mut bytes, (16, 8), None);
        for x in [2, 6, 10] {
            assert!(bytes[(3 * 16 + x) * 4 + 3].abs_diff(alpha) <= 1);
        }
        assert_eq!(bytes[(3 * 16 + 15) * 4 + 3], 255);
    }
}

#[test]
fn retained_layers_match_fresh_views_through_move_reorder_resize_and_removal() {
    let mut scene = Sections::default();
    let mut extent = (0, 0);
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
        let next = resolve(&scene, record());
        let repair = if extent != size {
            Damage::Full
        } else {
            scene.changes(&next)
        }
        .regions(size);
        pixels.resize(width as usize * 80 * 4, 0);
        paint(&next, &mut pixels, size, Some(&repair));
        let fresh = resolve(&Sections::default(), record());
        let mut expected = vec![0; pixels.len()];
        paint(&fresh, &mut expected, size, None);
        assert!(
            pixels == expected,
            "repair mismatch: {width}/{order:?}/{shift}/{color}"
        );
        assert_eq!(next.changes(&resolve(&next, record())), Damage::None);
        scene = next;
        extent = size;
    }
}

#[test]
fn local_pixel_drawing_matches_direct_paint_and_translation_reuses_it() {
    let font = Rc::new(load_overlay_font().unwrap());
    let size = (240, 170);
    let mut scene = Sections::default();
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
        let next = resolve(&scene, recording);
        let mut actual = vec![0; (size.0 * size.1 * 4) as usize];
        paint(&next, &mut actual, size, None);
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
        if let Some((_, prev)) = scene.sources().next() {
            assert!(std::ptr::eq(
                prev.product,
                next.sources().next().unwrap().1.product
            ));
        }
        scene = next;
    }
}
