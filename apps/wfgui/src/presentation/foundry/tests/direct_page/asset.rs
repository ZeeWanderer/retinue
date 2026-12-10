use super::*;
use crate::presentation::foundry::tests::frame_trace::{descriptor, image};

pub(super) fn fixture(scale: f32, consumers: usize) -> Foundry {
    let mut v = Foundry::new(Default::default()).unwrap();
    v.resize((1100, 640), scale);
    let mut data = model::fixture();
    v.update(data.clone());
    let visible = v.visible(0);
    let ids = if consumers == 0 {
        // The loader admits the next row, but it has no visible paint.
        visible.end..visible.end + 1
    } else {
        visible.start..visible.start + consumers
    };
    assert!(visible.len() >= consumers && ids.end <= v.visible(1).end);
    for i in ids {
        data.items[v.filtered[i]].asset = Some(Asset {
            id: descriptor().id,
            ..Default::default()
        });
    }
    v.update(data);
    v.assets(vec![descriptor()]);
    v
}

// All three backings have the same unchanged page before the completion.
// A separate program always starts cold so a missed invalidation cannot pass.
#[test]
fn frame_lab_foundry_asset_consumers() {
    for scale in [1., 1.2] {
        for consumers in [0, 1, 8] {
            let mut v = fixture(scale, consumers);
            let mut program = Program::default();
            let mut surface = RepairSurface::new(8);
            let mut buffers = [None, None, None];
            let size = v.size;
            let n = size.0 as usize * size.1 as usize * 4;
            for step in 0..6 {
                if step == 3 {
                    let (key, resource) = image(scale);
                    v.accept_images(vec![(key, resource)], vec![]);
                    assert!(v.images.contains_key(&key), "test completion was discarded");
                } else if step == 5 {
                    v.clear_images();
                }
                let (page, builds) = program.resolve(&v);
                let frame = surface.frame(page, size, Page::changes);
                let slot = step % 3;
                let target = buffers[slot]
                    .take()
                    .unwrap_or_else(|| surface.target(vec![0; n]));
                let plan = surface.plan(target, frame);
                let area = plan.repair().area();
                let mut issued = 0;
                let drawn = plan
                    .issue(|page, region, bytes| {
                        let mut p = Painter::new(bytes, size.0, size.1)?;
                        p.repair(region);
                        issued = page.replay(&mut p, Some(region));
                        p.finish()
                    })
                    .ok()
                    .unwrap();
                let (back, accepted) = surface.submit(drawn, |_, _, _| Ok::<_, ()>(()));
                accepted.unwrap();
                if step >= 3 {
                    assert_eq!(
                        builds,
                        if step == 4 { 0 } else { consumers },
                        "scale={scale} step={step}"
                    );
                    assert_eq!(
                        issued, consumers,
                        "scale={scale} step={step}, repaired {area} pixels"
                    );
                    let side = (105. * scale).round() as u64;
                    assert_eq!(
                        area,
                        consumers as u64 * side * side,
                        "portrait-only repair at {scale}x step {step}"
                    );
                    let fresh = Program::default().resolve(&v).0;
                    let mut expected = vec![0; n];
                    let mut p = Painter::new(&mut expected, size.0, size.1).unwrap();
                    fresh.paint(&mut p);
                    p.finish().unwrap();
                    retinue_frame::control::check_native_repair(
                        back.readable().unwrap().1,
                        &expected,
                        "asset",
                    );
                    if step == 3 {
                        eprintln!(
                            "Foundry {scale:.1}x: {builds} rebuilt, {issued} issued, {area} pixels repaired"
                        );
                    }
                }
                buffers[slot] = Some(back);
            }
        }
    }
}
