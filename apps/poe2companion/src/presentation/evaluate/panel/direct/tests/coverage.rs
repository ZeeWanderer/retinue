//! Untimed attribution. Retain the same two source leases the issuing path
//! compares; do not infer the culprit from a unioned destination rectangle.
use super::*;
use serde_json::json;

#[test]
#[ignore = "writes per-producer repair attribution for the dense motion trace"]
fn frame_lab_evaluate_source_attribution() {
    let replies: Replies = serde_json::from_slice(include_bytes!(
        "../../../../../../tests/fixtures/evaluate-reference.json"
    ))
    .unwrap();
    let mut frames = vec![];
    for scale in [1., 1.2] {
        let size = (1100, 800);
        let render = Frame {
            size,
            scale,
            zoom: scale,
            phase: 0.,
        };
        let mut art = PanelArtwork::new().unwrap();
        art.preview_time = Some(1791885600);
        let mut state = Direct::default();
        let mut model = EvaluateModel::new("Forbidden Rites".into());
        let mut input = Interaction::default();
        let mut previous = Page::default();
        let start = Instant::now();
        for (event, ms, change) in trace(true) {
            apply(change, &mut model, &mut input, &replies);
            let next = if model.visible {
                state
                    .resolve(
                        &mut art,
                        render,
                        &model,
                        &input,
                        start + Duration::from_millis(ms),
                        Some(&previous),
                    )
                    .unwrap()
            } else {
                state.dismiss(&mut art)
            };
            let mut old = previous.sections.sources();
            let mut new = next.sections.sources();
            let mut parts = vec![];
            for slot in 0.. {
                let (a, b) = (old.next(), new.next());
                if a.is_none() && b.is_none() {
                    break;
                }
                let same_ink = a
                    .as_ref()
                    .zip(b.as_ref())
                    .is_some_and(|((_, p), (_, q))| std::ptr::eq(p.product, q.product));
                #[cfg(feature = "issue-census")]
                if let Some(((ka, p), (kb, q))) = a.as_ref().zip(b.as_ref())
                    && ka == kb
                    && !same_ink
                {
                    parts.push(json!({"side":"leaf_delta","key":[ka.namespace,ka.value],
                        "counts":p.product.leaf_edits(q.product)}));
                }
                if a.as_ref()
                    .zip(b.as_ref())
                    .is_some_and(|((_, p), (_, q))| p.unchanged(q))
                {
                    continue;
                }
                for (side, entry) in [("old", a), ("new", b)] {
                    let Some((key, p)) = entry else { continue };
                    let r = p.coverage;
                    let nominal = p.product.bounds();
                    parts.push(json!({"side":side,"slot":slot,"key":[key.namespace,key.value],"same_ink":same_ink,"opacity":p.opacity,
                        "origin":p.origin,"coverage":[r.x,r.y,r.width,r.height],"local_bounds":[nominal.x,nominal.y,nominal.width,nominal.height]}));
                }
            }
            let edit = previous.sections.changes(&next.sections).regions(size);
            frames.push(json!({"scale_pct":(scale*100.).round() as u32,"event":event,"ms":ms,"changed_area":edit.area(),"sections":parts}));
            drop((old, new));
            previous = next;
        }
    }
    std::fs::write(
        std::env::var_os("FRAME_LAB_REPORT").expect("set FRAME_LAB_REPORT"),
        serde_json::to_vec(&frames).unwrap(),
    )
    .unwrap();
}
