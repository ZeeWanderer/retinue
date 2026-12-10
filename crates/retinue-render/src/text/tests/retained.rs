use super::*;
use crate::{Bounds, Command, PaintProgram, ProgramStore};
use std::sync::Arc;

fn text(font: Font, count: usize) -> GlyphRun {
    let id = font.metrics.charmap().map_unicode('A').unwrap().to_u32();
    GlyphRun::new(
        font,
        16.0,
        (0..count)
            .map(|i| Glyph {
                id,
                x: i as f64 * 9.25,
                y: 17.75,
            })
            .collect::<Vec<_>>(),
        Hinting::None,
    )
    .unwrap()
}

fn program(store: &mut ProgramStore, run: &GlyphRun, scale: f32) -> PaintProgram {
    store
        .record(
            1,
            (280.0, 35.0),
            scale,
            Arc::new(vec![
                Command::Fill {
                    bounds: Bounds::new(0.0, 0.0, 280.0, 35.0),
                    radius: 3.0,
                    color: Color::rgba(25, 80, 120, 170),
                },
                Command::GlyphRun {
                    origin: (3.25, 4.75),
                    run: run.clone(),
                    color: Color::rgba(210, 238, 190, 220),
                },
            ]),
        )
        .unwrap()
}

#[test]
fn identical_runs_intern_without_sharing_allocation_or_losing_font_identity() {
    let face = font();
    let run = text(face.clone(), 24);
    let copy = text(face, 24);
    assert_eq!(run, copy);
    assert_ne!(run.glyphs().as_ptr(), copy.glyphs().as_ptr());
    let mut store = ProgramStore::default();
    let a = program(&mut store, &run, 1.2);
    let b = program(&mut store, &copy, 1.2);
    assert_eq!(a.id(), b.id());
    let other = program(&mut store, &text(font(), 24), 1.2);
    assert_ne!(a.id(), other.id());
    assert_eq!(size_of::<GlyphRun>(), size_of::<usize>());
}
