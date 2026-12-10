//! Diagnostic only. The worker returns its own timestamps after the native fence;
//! dispatch includes required producers, never just the cost of a queue push.
use super::*;
use retinue_frame::sections::SurfaceProducts;
use retinue_render::{HostPolicy, RenderHost, damage::RepaintTracker, work::Graph};

#[test]
#[ignore = "record forced vs scene-driven exposure; one path per fresh process"]
fn evaluate_exposure_phases() {
    let mode = std::env::var("FRAME_EXPOSURE").unwrap();
    assert!(matches!(mode.as_str(), "full" | "changes" | "native-full"));
    let native = mode == "native-full";
    let size = (840, 1160);
    let forced = mode != "changes";
    let width = crate::render_bench::render_threads();
    let host = RenderHost::new(HostPolicy {
        threads: width.get(),
        ..HostPolicy::overlay()
    });
    let lanes = std::num::NonZeroUsize::new(host.task_threads(width).get() as usize).unwrap();
    let executor = host.executor();
    let mut art = PanelArtwork::new().unwrap();
    let mut live = direct::Live::default();
    let mut model = super::super::tests::fixture();
    let mut alternate = model.results.take();
    let input = Interaction::default();
    let bank = SurfaceProducts::default();
    let mut tracker = RepaintTracker::default();
    let mut buffers: Vec<_> = (0..if forced { 1 } else { 3 })
        .map(|_| {
            tracker.add_buffer();
            vec![0; size.0 as usize * size.1 as usize * 4]
        })
        .collect();
    let mut slot = 0;
    let mut rows = Vec::with_capacity(320);
    let mut sample_counts = Vec::with_capacity(320);
    #[cfg(feature = "issue-census")]
    let mut counts = Vec::new();
    let origin = Instant::now();
    for tick in 0..320_u32 {
        if tick != 0 && tick % 40 == 0 {
            std::mem::swap(&mut model.results, &mut alternate);
        }
        let frame = Frame {
            size,
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        let now = origin + Duration::from_micros(tick as u64 * 1_000_000 / 60);
        #[cfg(feature = "issue-census")]
        {
            retinue_render::ink::census::begin_frame();
            retinue_render::ink::census::destination(&buffers[slot]);
        }
        let start = Instant::now();
        let changed = live.prepare(&mut art, frame, &model, &input, now).unwrap();
        let prepared = Instant::now();
        tracker.invalidate(if forced { Damage::Full } else { changed });
        let planned = tracker.plan(slot, size);
        let area = planned.as_ref().map_or(0, |p| p.repair.area());
        let mut points = [prepared; 7];
        let mut sampled = 0;
        if let Some(plan) = planned {
            {
                let mut pixels = std::mem::take(&mut buffers[slot]);
                let mut g = Graph::default();
                let mut out = live.scene().unwrap().encode_surface(
                    &mut g,
                    size,
                    (!forced).then_some(&plan.repair),
                    &bank,
                    lanes,
                    move |team, ink| {
                        let entry = Instant::now();
                        let mut p = if native {
                            Painter::with_threads(&mut pixels, size.0, size.1, width)
                        } else {
                            Painter::hosted(&mut pixels, size.0, size.1, team)
                        }
                        .unwrap();
                        let opened = Instant::now();
                        let ink = ink.unwrap();
                        ink.paint(&mut p);
                        let recorded = Instant::now();
                        p.finish().unwrap();
                        Ok((
                            pixels,
                            [entry, opened, recorded, Instant::now()],
                            ink.sampled_sections(),
                        ))
                    },
                );
                points[1] = Instant::now();
                executor.submit_frame(g, || {}).unwrap().wait().unwrap();
                let (buf, instants, n) = out.take().unwrap().unwrap();
                sampled = n;
                buffers[slot] = buf;
                points[2..6].copy_from_slice(&instants);
            }
            assert!(tracker.submitted(slot, plan.ticket));
            slot = (slot + 1) % buffers.len();
        }
        live.presented(&mut art);
        points[6] = Instant::now();
        let mut prev = start;
        let ns = points.map(|instant| {
            let elapsed = (instant - prev).as_nanos() as u64;
            prev = instant;
            elapsed
        });
        rows.push((tick, area, ns));
        sample_counts.push((sampled, bank.optional_pixel_bytes()));
        #[cfg(feature = "issue-census")]
        counts.push(retinue_render::ink::census::finish_frame());
    }
    let path = std::path::PathBuf::from(std::env::var_os("FRAME_LAB_REPORT").unwrap());
    #[cfg(feature = "issue-census")]
    std::fs::write(
        path.with_extension("calls.json"),
        serde_json::to_vec(&counts).unwrap(),
    )
    .unwrap();
    std::fs::write(path, serde_json::to_vec(&serde_json::json!({
        "mode":mode,"size":size,"lanes":lanes.get(),"buffers":buffers.len(),"switch_ticks":40,
        "phase_ns":["scene","plan_and_bind","dispatch_and_dependencies","context","commands","native_finish","return_and_accept"],
        "rows":rows, "optional_section_reads_and_bytes":sample_counts,
    })).unwrap()).unwrap();
}
