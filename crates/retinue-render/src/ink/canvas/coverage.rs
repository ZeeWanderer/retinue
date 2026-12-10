use crate::{Command, ImageFit, PaintExtent, painter::footprint};

/// Do not use these conservative bounds to resize a mandatory isolation.
/// Cropping an isolated group and culling a draw have different semantics.
pub(super) fn device_extent(
    op: &Command,
    scale: f32,
    known: Option<PaintExtent>,
) -> Option<PaintExtent> {
    let px = |n: f32| f64::from(n * scale);
    let edges = match op {
        Command::Line {
            from,
            to,
            thickness,
            ..
        } => footprint::line(
            (px(from.0), px(from.1)),
            (px(to.0), px(to.1)),
            px(*thickness),
        ),
        Command::Outline {
            bounds, thickness, ..
        } => {
            let b = bounds.pixels(scale);
            if b.is_empty() {
                return Some(b);
            }
            footprint::outline(
                f64::from(b.x),
                f64::from(b.y),
                b.width,
                b.height,
                (thickness * scale).round().max(1.) as u32,
            )
            .1?
        }
        Command::Ring {
            center,
            radius,
            thickness,
            ..
        } => footprint::ring(
            px(center.0).round(),
            px(center.1).round(),
            f64::from((radius * scale).round() as u32),
            f64::from((thickness * scale).round() as u32),
        ),
        Command::Polygon { points, .. } => {
            if points.len() < 3 {
                return Some(PaintExtent::default());
            }
            footprint::polygon(points.iter().map(|p| [px(p[0]), px(p[1])]))
        }
        Command::Image {
            bounds,
            fit: ImageFit::Circle,
            ..
        } => {
            let b = bounds.pixels(scale);
            return Some(PaintExtent {
                height: b.width,
                ..b
            });
        }
        _ => return known,
    };
    let [x, y, right, bottom] = [
        edges[0].floor(),
        edges[1].floor(),
        edges[2].ceil(),
        edges[3].ceil(),
    ];
    // Stay conservative when a custom producer supplies unrepresentable coordinates.
    let range = f64::from(i32::MIN)..=f64::from(i32::MAX);
    if ![x, y, right, bottom].iter().all(|n| range.contains(n))
        || right - x > f64::from(i32::MAX)
        || bottom - y > f64::from(i32::MAX)
    {
        return None;
    }
    Some(PaintExtent {
        x: x as i32,
        y: y as i32,
        width: (right - x) as u32,
        height: (bottom - y) as u32,
    })
}

#[cfg(test)]
mod tests {
    use super::super::CanvasInk;
    use crate::{Bounds, Color, Command, Rect, painter::Painter};
    use std::sync::Arc;
    #[test]
    fn frame_lab_canvas_grouping_does_not_quantize_placement() {
        let point = |x, y| Command::Polygon {
            points: vec![[x, y], [x + 7.25, y + 1.], [x + 2., y + 9.5]],
            color: Color::rgb(0x2299ff),
        };
        let clip = |x, y, op| Command::Clip {
            bounds: Bounds::new(x, y, 6., 8.),
            commands: Arc::new(vec![op]),
        };
        let shift = |offset, op| Command::Translate {
            offset,
            commands: Arc::new(vec![op]),
        };
        let flat = clip(1.75, 2.5, point(2., 2.25));
        let nested = shift(
            (0.375, -0.25),
            shift((0.375, 0.75), clip(1., 2., point(1.25, 1.75))),
        );
        for s in [1., 1.2, 1.5] {
            let mut fonts = Default::default();
            let ink = CanvasInk::resolve(None, std::slice::from_ref(&nested), s, &mut fonts);
            let flat = CanvasInk::resolve(Some(&ink), std::slice::from_ref(&flat), s, &mut fonts);
            assert!(
                Arc::ptr_eq(&ink, &flat),
                "equivalent local programs at scale {s}"
            );
            let mut a = vec![0; 32 * 32 * 4];
            let mut b = a.clone();
            let mut p = Painter::new(&mut a, 32, 32).unwrap();
            ink.issue(&mut p, (0, 0));
            p.finish().unwrap();
            let mut p = Painter::new(&mut b, 32, 32).unwrap();
            let clip = Bounds::new(1.75, 2.5, 6., 8.).pixels(s);
            p.clip_to_rect(clip.visible((0, 0), p.visible_bounds()));
            let vertices =
                [[2., 2.25], [9.25, 3.25], [4., 11.75]].map(|p| p.map(|v| f64::from(v * s)));
            p.fill_polygon(&vertices, Color::rgb(0x2299ff).bgra());
            p.finish().unwrap();
            assert!(a.iter().any(|v| *v != 0));
            assert_eq!(a, b);
        }
    }
    #[test]
    fn crop_exceptions_cover_native_differences_without_repairing_the_card_interior() {
        let screen = Rect {
            x: 0,
            y: 0,
            width: 110,
            height: 90,
        };
        let clip = Rect {
            x: 21,
            y: 18,
            width: 63,
            height: 49,
        };
        let bounds = Bounds::new(0., 0., 54., 42.);
        let source = [
            Command::Fill {
                bounds,
                radius: 9.,
                color: Color::rgb(0x234573),
            },
            Command::InsetShadow {
                bounds,
                radius: 9.,
                blur: 4.,
                spread: 2.,
                color: Color::rgba(19, 255, 96, 210),
            },
        ];
        for scale in [1., 1.2] {
            let ink = CanvasInk::prepare_unit(&source, scale, (0., 0.), &mut Default::default());
            let draw = |at| {
                let mut pixels = vec![0; (screen.width * screen.height * 4) as usize];
                let mut p = Painter::new(&mut pixels, screen.width, screen.height).unwrap();
                p.viewport(clip, (0, 0), |p| ink.issue(p, at));
                p.finish().unwrap();
                pixels
            };
            let from = (25, 25);
            let old = draw(from);
            for to in [(25, 9), (9, 25), (36, 39), (14, 13)] {
                let new = draw(to);
                let (a, b) = (ink.coverage(from, clip), ink.coverage(to, clip));
                let mut holes = Vec::new();
                ink.changed_crop((from, a), (to, b), |u, v| holes.push((u, v)));
                let mut shared = 0;
                for y in 0..screen.height {
                    for x in 0..screen.width {
                        let sx = x as i32 - to.0 + from.0;
                        let sy = y as i32 - to.1 + from.1;
                        let inside =
                            |r: Rect, x: i32, y: i32| r.contains(x as f64 + 0.5, y as f64 + 0.5);
                        if !inside(a, sx, sy)
                            || !inside(b, x as i32, y as i32)
                            || holes
                                .iter()
                                .any(|&(u, v)| inside(u, sx, sy) || inside(v, x as i32, y as i32))
                        {
                            continue;
                        }
                        let i = (y * screen.width + x) as usize * 4;
                        let j = (sy as u32 * screen.width + sx as u32) as usize * 4;
                        assert_eq!(
                            new[i..i + 4],
                            old[j..j + 4],
                            "scale {scale}, {to:?} at {x},{y}"
                        );
                        shared += 1;
                    }
                }
                assert!(shared > 500, "expected the interior to remain transferable");
            }
        }
    }
    #[test]
    fn frame_lab_device_extent_contains_native_ink_under_translation() {
        let color = Color::rgb(0xff1234);
        let surface = Rect {
            x: 0,
            y: 0,
            width: 96,
            height: 80,
        };
        for scale in [0.85, 1., 1.2, 2.] {
            for leaf in [
                Command::Line {
                    from: (-2.6, 3.2),
                    to: (19.5, -0.4),
                    thickness: 2.2,
                    color,
                },
                Command::Ring {
                    center: (8.6, 4.3),
                    radius: 8.3,
                    thickness: 2.7,
                    color,
                },
                Command::Polygon {
                    points: vec![[-1.75, 3.2], [12.3, 8.5], [8.3, -2.4]],
                    color,
                },
                Command::Outline {
                    bounds: Bounds::new(-1.4, 2.4, 14., 11.),
                    radius: 2.,
                    thickness: 2.,
                    color,
                },
                Command::Outline {
                    bounds: Bounds::new(-1.4, 2.4, 3., 11.),
                    radius: 2.,
                    thickness: 9.,
                    color,
                },
            ] {
                let degenerate = matches!(leaf, Command::Outline { thickness: 9., .. });
                let op = Command::Translate {
                    offset: (-2.3, 1.4),
                    commands: Arc::new(vec![leaf]),
                };
                let ink = CanvasInk::prepare(&[op], scale, &mut Default::default());
                let at = (25, 23);
                let actual = ink.coverage(at, surface);
                if degenerate {
                    assert_eq!(actual, surface);
                } else {
                    assert!(actual.width < surface.width && actual.height < surface.height);
                }
                let mut data = vec![0; 96 * 80 * 4];
                let mut p = Painter::new(&mut data, 96, 80).unwrap();
                ink.issue(&mut p, at);
                p.finish().unwrap();
                let mut painted = 0;
                for (i, p) in data.chunks_exact(4).enumerate().filter(|(_, p)| p[3] != 0) {
                    let (x, y) = ((i % 96) as u32, (i / 96) as u32);
                    assert!(
                        actual.contains(x as f64 + 0.5, y as f64 + 0.5),
                        "{scale} {actual:?} misses ({x},{y}): {p:?}"
                    );
                    painted += 1;
                }
                assert!(painted > 0);
            }
        }
    }
}
