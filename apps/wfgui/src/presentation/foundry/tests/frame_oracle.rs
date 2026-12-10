//! Product control for the candidate virtual page. Inputs below are domain
//! values and surface coordinates, never exported stock layout or commands.
use super::*;

pub(super) use super::frame_trace::{STEPS, apply_with};
fn apply(view: &mut Foundry, step: &str, scale: f32) {
    apply_with(view, step, scale, Foundry::pointer_move);
}

// Probe fixed surface points, independent of either layout. Express actions by
// domain ID: a stale row number after reorder must not look like a matching hit.
fn hits(view: &Foundry) -> Vec<(u32, u32, String)> {
    let scene = view.input_composition();
    probes(view, |p| scene.hit(p))
}
pub(super) fn probes(
    view: &Foundry,
    hit: impl Fn((f64, f64)) -> Option<Action>,
) -> Vec<(u32, u32, String)> {
    let items = &view.snapshot.items;
    let mut out = Vec::new();
    for y in (7..view.size.1).step_by(17) {
        for x in (11..view.size.0).step_by(19) {
            let Some(action) =
                hit((x as f64 + 0.5, y as f64 + 0.5)).filter(|a| view.filter_enabled(*a))
            else {
                continue;
            };
            let name = match action {
                Action::Favorite(i) => format!("favorite:{}", items[i].id),
                Action::Component(i, j) => {
                    format!("component:{}:{}", items[i].id, items[i].components[j].id)
                }
                Action::ComponentRelic(i, j) => {
                    format!("relic:{}:{}", items[i].id, items[i].components[j].id)
                }
                action => format!("{action:?}"),
            };
            out.push((x, y, name));
        }
    }
    out
}

/// Counterfactual on two independently drawn full frames, not a rule for
/// copying pixels. Equality on one trace cannot authorize reuse in another.
#[test]
#[ignore = "writes translation overlap and exposed-area counts from fresh pixels"]
fn frame_lab_foundry_motion_attribution() {
    let mut report = vec![];
    for scale in [1., 1.2] {
        let mut view = Foundry::new(Default::default()).unwrap();
        let mut previous = Vec::<u8>::new();
        let mut prior_hover: Option<(usize, Rect)> = None;
        let mut offset = 0_i64;
        for step in STEPS.into_iter().take_while(|s| *s != "reorder") {
            apply(&mut view, step, scale);
            let current = render(&view);
            let hover = view.hovered_card().map(|i| (i, view.screen_card(i)));
            let delta = i64::from(view.offset) - offset;
            offset = i64::from(view.offset);
            if delta != 0 {
                let (w, h) = view.size;
                let r = view.scroll_viewport().bounds;
                let mut overlap = 0;
                let mut unequal = 0;
                let mut outside_hover = 0;
                let mut changed_in_place = 0;
                let mut outside_changed = 0;
                let px = |x: u32, y: u32| (y as usize * w as usize + x as usize) * 4;
                for y in 0..h {
                    for x in 0..w {
                        let i = px(x, y);
                        let differs = previous[i..i + 4] != current[i..i + 4];
                        if x < r.x || x >= r.x + r.width || y < r.y || y >= r.y + r.height {
                            outside_changed += u32::from(differs);
                            continue;
                        }
                        let from = i64::from(y) + delta;
                        if (i64::from(r.y)..i64::from(r.y + r.height)).contains(&from) {
                            overlap += 1;
                            let j = px(x, from as u32);
                            if previous[j..j + 4] != current[i..i + 4] {
                                unequal += 1;
                                let inside = |entry: Option<(usize, Rect)>, row: i64| {
                                    entry.is_some_and(|(_, rect)| {
                                        rect.contains(f64::from(x) + 0.5, row as f64 + 0.5)
                                    })
                                };
                                if prior_hover.map(|h| h.0) == hover.map(|h| h.0)
                                    || !(inside(prior_hover, from) || inside(hover, i64::from(y)))
                                {
                                    outside_hover += 1;
                                }
                            }
                            changed_in_place += u32::from(differs);
                        }
                    }
                }
                report.push(serde_json::json!({"scale_pct":(scale*100.).round() as u32,
                    "step":step,"delta":delta,"viewport":[r.x,r.y,r.width,r.height],
                    "overlap":overlap,"shifted_mismatch":unequal,"in_place_mismatch_on_overlap":changed_in_place,
                    "exposed":r.width*r.height-overlap,"outside_changed":outside_changed,
                    "old_hover":prior_hover.map(|h|h.0),"new_hover":hover.map(|h|h.0),
                    "shifted_mismatch_outside_changed_hover":outside_hover}));
            }
            prior_hover = hover;
            previous = current;
        }
    }
    std::fs::write(
        std::env::var_os("FRAME_LAB_REPORT").expect("set FRAME_LAB_REPORT"),
        serde_json::to_vec(&report).unwrap(),
    )
    .unwrap();
}

#[test]
fn frame_lab_foundry_whole_page_control() {
    for (percent, scale) in [(100, 1.), (120, 1.2)] {
        let capture = std::env::var_os("RETINUE_FRAME_CAPTURE_DIR")
            .map(|dir| std::path::PathBuf::from(dir).join(format!("foundry-{percent}")));
        if let Some(dir) = &capture {
            std::fs::create_dir_all(dir).unwrap();
        }
        let mut view = Foundry::new(Default::default()).unwrap();
        let mut previous = None;
        for step in STEPS {
            apply(&mut view, step, scale);
            let pixels = render(&view);
            let targets = hits(&view);
            assert!(
                targets
                    .iter()
                    .any(|(_, _, id)| id.starts_with("component:")),
                "{percent}/{step}: no card targets"
            );
            if let Some((old_pixels, old_targets)) = &previous {
                assert_eq!(
                    &pixels == old_pixels,
                    step == "idle",
                    "{percent}/{step}: paint"
                );
                if ["idle", "asset"].contains(&step) {
                    assert_eq!(&targets, old_targets, "{percent}/{step}: input");
                }
                if step == "reorder" {
                    assert_ne!(&targets, old_targets, "reorder must change target identity");
                }
            }
            if let Some(dir) = &capture {
                std::fs::write(dir.join(format!("{step}.bgra")), &pixels).unwrap();
                let metadata = serde_json::json!({ "step": step, "size": view.size, "scale": scale, "hits": targets });
                std::fs::write(
                    dir.join(format!("{step}.json")),
                    serde_json::to_vec(&metadata).unwrap(),
                )
                .unwrap();
            }
            previous = Some((pixels, targets));
        }
    }
}
