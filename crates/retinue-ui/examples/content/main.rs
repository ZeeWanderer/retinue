mod card;
mod drawn_card;
mod model;
#[path = "../support/offscreen.rs"]
mod offscreen;

use retinue_render::{
    Color, ImageSource,
    damage::Damage,
    painter::{RasterImage, straight_rgba},
};
use retinue_ui::{
    image::{ImageRendition, ImageResource},
    ir::InstanceGraph,
};
use serde_json::json;
use std::{fs, path::PathBuf};

fn artwork(color: Color) -> ImageSource {
    ::std::sync::Arc::new(
        RasterImage::render(160, 72, |painter| {
            painter.fill_rounded_rect(0, 0, 160, 72, 4, color.bgra());
            painter.fill_rounded_rect(12, 12, 48, 48, 8, Color::rgb(0x375a68).bgra());
            painter.fill_rounded_rect(76, 22, 66, 8, 4, Color::rgb(0xe0e5eb).bgra());
            painter.fill_rounded_rect(76, 40, 46, 8, 4, Color::rgb(0xabb6c1).bgra());
        })
        .unwrap(),
    )
    .into()
}

fn check_card_equivalence(a: &[u8], b: &[u8], (w, h): (u32, u32), scale: f32) {
    // A Text leaf has a placed origin; a Canvas paragraph can start between
    // device pixels. Compare visible glyph shapes, not their subpixel phases.
    let caption = |x: u32, y: u32| {
        (32.0..192.0).contains(&(x as f32 / scale)) && (112.0..136.0).contains(&(y as f32 / scale))
    };
    let pixel = |x, y| ((y * w + x) * 4) as usize;
    let glyph = |buf: &[u8], x, y| caption(x, y) && buf[pixel(x, y) + 2] > 134;
    let mut ink = 0;
    for y in 0..h {
        for x in 0..w {
            let i = pixel(x, y);
            if !caption(x, y) {
                assert_eq!(
                    &a[i..i + 4],
                    &b[i..i + 4],
                    "card artwork at {x},{y}/{scale}"
                );
                continue;
            }
            for (src, dst) in [(a, b), (b, a)] {
                if glyph(src, x, y) {
                    ink += 1;
                    assert!(
                        (y - 1..=y + 1).any(|dy| (x - 1..=x + 1).any(|dx| glyph(dst, dx, dy))),
                        "caption shape at {x},{y}/{scale}"
                    );
                }
            }
        }
    }
    assert!(ink > 0, "missing caption");
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let output = std::env::args_os()
        .nth(1)
        .map(PathBuf::from)
        .unwrap_or_else(|| "research/retinue/ui-sdk/content/example".into());
    fs::create_dir_all(&output)?;
    let mut report = Vec::new();
    for scale in [1.0, 1.25, 2.0] {
        let image = ImageResource::default();
        let request = image.begin();
        let model = model::Model::new("Retained Card".into(), image.clone());
        let mut composed = InstanceGraph::with_root_view(
            card::Card {
                model: model.clone(),
            },
            Default::default(),
        )?;
        let mut drawn = InstanceGraph::with_root_view(
            drawn_card::DrawnCard {
                model: model.clone(),
            },
            Default::default(),
        )?;
        let size = ((240.0 * scale) as u32, (190.0 * scale) as u32);
        let mut buffers = [
            vec![0; size.0 as usize * size.1 as usize * 4],
            vec![0; size.0 as usize * size.1 as usize * 4],
        ];
        let mut renderers = [
            offscreen::Offscreen::new(2.try_into().unwrap()),
            offscreen::Offscreen::new(2.try_into().unwrap()),
        ];
        for (index, name) in ["missing", "preview", "refined", "renamed", "failed"]
            .into_iter()
            .enumerate()
        {
            match index {
                1 | 2 => {
                    image
                        .publish(
                            request,
                            ImageRendition {
                                revision: 1,
                                quality: index as u32,
                                pixels: artwork(Color::rgb(if index == 1 {
                                    0x666c72
                                } else {
                                    0x458777
                                })),
                                fresh: index == 2,
                            },
                        )
                        .unwrap();
                }
                3 => {
                    model.title.set("Updated title".into());
                }
                4 => {
                    image.fail(request, "refresh unavailable").unwrap();
                }
                _ => {}
            }
            for (which, tree) in [&mut composed, &mut drawn].into_iter().enumerate() {
                let update = tree.advance(size, scale, None)?;
                let std::task::Poll::Ready(damage) = update.completion? else {
                    unreachable!("inline layout")
                };
                let renderer = &mut renderers[which];
                let scene = renderer.resolve(tree.frame())?;
                buffers[which] = renderer.draw(
                    &scene,
                    std::mem::take(&mut buffers[which]),
                    size,
                    if index == 0 { Damage::Full } else { damage },
                    Color::rgb(0x171a1d),
                )?;
                let mut fresh_renderer = offscreen::Offscreen::new(2.try_into().unwrap());
                let fresh_scene = fresh_renderer.resolve(tree.frame())?;
                let fresh = fresh_renderer.draw(
                    &fresh_scene,
                    vec![0; buffers[which].len()],
                    size,
                    Damage::Full,
                    Color::rgb(0x171a1d),
                )?;
                assert!(
                    buffers[which] == fresh,
                    "partial repair differs: {name}/{scale}/{which}"
                );
                report.push(json!({ "case": name, "scale": scale, "mode": which,
                    "bodies": update.work.owners_evaluated, "projected": update.work.nodes_materialized,
                    "layout": tree.scene().stats.layout_computations, "recordings": tree.scene().stats.recordings }));
                straight_rgba(&buffers[which], size.0, size.1)?.save(output.join(format!(
                    "card-{}-{name}-{which}.png",
                    (100.0 * scale) as u32
                )))?;
            }
            check_card_equivalence(&buffers[0], &buffers[1], size, scale);
        }
    }
    fs::write(
        output.join("report.json"),
        serde_json::to_vec_pretty(&report)?,
    )?;
    println!("Content captures: {}", output.display());
    Ok(())
}
