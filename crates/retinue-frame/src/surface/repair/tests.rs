use super::*;
use retinue_render::Rect;

type Pixels = [u8; 8];
const SIZE: (u32, u32) = (8, 1);
#[test]
fn semantic_commit_depends_on_displayed_ink_not_on_a_buffer() {
    let mut s = RepairSurface::new(2);
    let frame = |s: &mut RepairSurface<(u8, u8)>, ink, hit| {
        s.frame((ink, hit), SIZE, |a, b| {
            if a.0 == b.0 {
                Damage::None
            } else {
                Damage::Full
            }
        })
    };
    let first = frame(&mut s, 7, 1).into_effects().err().unwrap();
    let done = s
        .plan(s.target(()), first)
        .issue(|_, _, _| Ok::<_, ()>(()))
        .ok()
        .unwrap();
    let (target, result) = s.submit(done, |_, _, _| Ok::<_, ()>(()));
    result.unwrap();
    let superseded = frame(&mut s, 7, 2).into_effects().ok().unwrap();
    let refused = frame(&mut s, 7, 3).into_effects().ok().unwrap();
    assert_eq!(
        s.submit_effects(refused, |_| Err("region refused")),
        Err(Rejection::Host("region refused"))
    );
    assert_eq!(s.accepted(), Some(&(7, 1)));
    for hit in 4..16 {
        let effect = frame(&mut s, 7, hit).into_effects().ok().unwrap();
        s.submit_effects(effect, |&controls| {
            assert_eq!(controls, (7, hit));
            Ok::<_, ()>(())
        })
        .unwrap();
    }
    assert_eq!(
        s.submit_effects(superseded, |_| panic!("stale platform change")),
        Err(Rejection::<()>::Obsolete)
    );
    assert_eq!(s.accepted(), Some(&(7, 15)));
    let same = frame(&mut s, 7, 16);
    assert!(
        s.plan(target, same).repair().is_empty(),
        "input changes do not age out valid backing pixels"
    );
    assert!(frame(&mut s, 8, 16).into_effects().is_err());
    let retired = frame(&mut s, 7, 17).into_effects().ok().unwrap();
    s.reset();
    assert_eq!(
        s.submit_effects(retired, |_| panic!("retired window")),
        Err(Rejection::<()>::Obsolete)
    );
}

#[test]
fn accepted_output_validates_both_epochs_and_repairs_exceptions_after_copy() {
    use super::output::{Move, Translation};
    let values = |bytes: [u8; 8]| bytes.into_iter().flat_map(|b| [b; 4]).collect::<Vec<_>>();
    let rect = |x, width| Rect {
        x,
        y: 0,
        width,
        height: 1,
    };
    let mut s = RepairSurface::new(8);
    let first = s.frame(values([0, 1, 2, 3, 4, 5, 6, 7]), SIZE, |_, _| Damage::Full);
    let ready = s
        .plan(s.target(vec![0; 32]), first)
        .issue::<()>(|want, _, b| {
            b.clone_from(want);
            Ok(())
        })
        .ok()
        .unwrap();
    let (original, ok) = s.submit(ready, |_, _, _| Ok::<_, ()>(()));
    ok.unwrap();
    let next = s.frame(values([1, 2, 3, 99, 5, 6, 7, 8]), SIZE, |_, _| Damage::Full);
    let unrelated = s.frame(values([7; 8]), SIZE, |_, _| Damage::Full);
    let prove = |_: &Vec<u8>, _: &Vec<u8>| {
        Some(Translation {
            movement: Move::clipped(rect(0, 8), rect(0, 8), (-1, 0)).unwrap(),
            exceptions: rect(3, 1).into(),
        })
    };
    let offer = s.offer(&next, prove).unwrap();
    let other = s.offer(&unrelated, prove).unwrap();
    let (stamp, bytes) = original.readable().unwrap();
    let alien = Surface::default().frame(()).stamp();
    for (read, offered, count) in [
        (None, Some(&offer), 0),
        (Some((alien, bytes.as_slice())), Some(&offer), 0),
        (Some((stamp, &bytes[..16])), Some(&offer), 0),
        (Some((stamp, bytes.as_slice())), Some(&other), 0),
        (Some((stamp, bytes.as_slice())), Some(&offer), 7),
    ] {
        let drawn = s
            .plan(s.target(vec![0xff; 32]), next.clone())
            .issue_output(read, offered, |want, o, b| {
                assert_eq!(o.translated_pixels(), count);
                o.execute(b, |b, r| {
                    assert_eq!(r.area(), if count == 0 { 8 } else { 2 });
                    for rect in r.rects() {
                        let i = rect.x as usize * 4;
                        let j = i + rect.width as usize * 4;
                        b[i..j].copy_from_slice(&want[i..j]);
                    }
                    Ok::<_, ()>(())
                })?;
                assert_eq!(want, b);
                Ok::<_, ()>(())
            })
            .ok()
            .unwrap();
        let (failed, res) = s.submit(drawn, |_, _, _| Err(()));
        assert!(res.is_err() && failed.readable().is_none());
        assert_eq!(s.accepted_stamp(), Some(stamp));
    }
}
fn delta(old: &Pixels, new: &Pixels) -> Damage {
    old.iter()
        .zip(new)
        .enumerate()
        .filter(|(_, (a, b))| a != b)
        .fold(Damage::None, |d, (i, _)| {
            d.union(Damage::rect(Rect {
                x: i as u32,
                y: 0,
                width: 1,
                height: 1,
            }))
        })
}

#[test]
fn graph_gets_residual_demand_before_worker_binds_accepted_pixels() {
    let mut surface = RepairSurface::new(2);
    let first = surface.frame((), SIZE, |_, _| Damage::Full);
    let done = surface
        .plan(surface.target(()), first)
        .issue(|_, _, _| Ok::<_, ()>(()))
        .ok()
        .unwrap();
    let (base, ok) = surface.submit(done, |_, _, _| Ok::<_, ()>(()));
    ok.unwrap();
    let stamp = base.known().unwrap();
    let edit = Rect {
        x: 1,
        width: 1,
        height: 1,
        y: 0,
    };
    let next = surface.frame((), SIZE, |_, _| Damage::rect(edit));
    let plan = || {
        surface
            .plan(surface.target([0u8; 32]), next.clone())
            .plan_output(Some(stamp), None)
    };
    assert_eq!(plan().repair(), &Region::from(edit));
    let wrong = Surface::default().frame(()).stamp();
    for input in [
        None,
        Some((wrong, &[9u8; 32][..])),
        Some((stamp, &[9u8; 28][..])),
    ] {
        let (target, e) = plan()
            .issue(input, |_, _, _| -> Result<(), ()> {
                panic!("unbound pixels")
            })
            .err()
            .unwrap();
        assert_eq!(e, Rejection::Obsolete);
        assert!(target.known().is_none());
    }
    let drawn = plan()
        .issue(Some((stamp, &[9; 32])), |_, output, target| {
            assert_eq!(
                output.copied(),
                7,
                "a scheduled repaint is not a stationary read"
            );
            output.execute(target, |target, repair| {
                assert_eq!(repair, &Region::from(edit));
                target[4..8].fill(17);
                Ok::<_, ()>(())
            })
        })
        .ok()
        .unwrap();
    surface
        .submit(drawn, |pixels, _, damage| {
            let mut expected = [9u8; 32];
            expected[4..8].fill(17);
            assert_eq!(pixels, &expected);
            assert_eq!(damage, &Damage::rect(edit));
            Ok::<_, ()>(())
        })
        .1
        .unwrap();
}

#[test]
fn translated_and_stationary_reads_can_finish_an_unknown_target_without_a_painter() {
    use super::output::{Move, Translation};
    let r = |x, width| Rect {
        x,
        y: 0,
        width,
        height: 1,
    };
    let mut s = RepairSurface::new(2);
    let base = s.frame((), SIZE, |_, _| Damage::Full);
    let accepted = s
        .plan(s.target(()), base)
        .issue(|_, _, _| Ok::<_, ()>(()))
        .ok()
        .unwrap();
    let (target, result) = s.submit(accepted, |_, _, _| Ok::<_, ()>(()));
    result.unwrap();
    let stamp = target.known().unwrap();
    let next = s.frame((), SIZE, |_, _| Damage::rect(r(1, 4)));
    let offer = s
        .offer(&next, |_, _| {
            Some(Translation {
                movement: Move {
                    from: r(2, 4),
                    to: r(1, 4),
                },
                exceptions: Region::default(),
            })
        })
        .unwrap();
    let plan = s
        .plan(s.target([0xffu8; 32]), next)
        .plan_output(Some(stamp), Some(&offer));
    assert!(plan.reads_source() && plan.repair().is_empty());
    let source: Vec<_> = (0u8..8).flat_map(|n| [n; 4]).collect();
    let drawn = plan
        .issue(Some((stamp, &source)), |_, out, dst| {
            assert_eq!((out.translated_pixels(), out.copied()), (4, 8));
            out.execute(dst, |_, _| -> Result<(), ()> { panic!("copy-only target") })
        })
        .ok()
        .unwrap();
    s.submit(drawn, |pixels, _, logical| {
        assert_eq!(
            pixels.chunks_exact(4).map(|p| p[0]).collect::<Vec<_>>(),
            [0, 2, 3, 4, 5, 5, 6, 7]
        );
        assert_eq!(logical, &Damage::rect(r(1, 4)));
        Ok::<_, ()>(())
    })
    .1
    .unwrap();
}
fn draw(plan: Plan<Pixels, Pixels>) -> Drawn<Revision<Pixels>, Pixels> {
    plan.issue::<()>(|want, region, buf| {
        for r in region.rects() {
            let range = r.x as usize..(r.x + r.width) as usize;
            buf[range.clone()].copy_from_slice(&want[range]);
        }
        Ok(())
    })
    .ok()
    .unwrap()
}
fn accept(s: &mut RepairSurface<Pixels>, p: Plan<Pixels, Pixels>, logical: u64) -> Target<Pixels> {
    let (t, ok) = s.submit(draw(p), |b, w, d| {
        assert_eq!(b, w);
        assert_eq!(d.regions(SIZE).area(), logical);
        Ok::<_, ()>(())
    });
    ok.unwrap();
    t
}
#[test]
fn aged_targets_repair_more_than_is_presented_and_rejection_keeps_old_input() {
    let mut s = RepairSurface::new(4);
    let mut scene = [0; 8];
    let f = s.frame(scene, SIZE, delta);
    let p = s.plan(s.target([255; 8]), f.clone());
    assert_eq!(p.repair().area(), 8);
    let a = accept(&mut s, p, 8);
    let p = s.plan(s.target([255; 8]), f.clone());
    assert_eq!(p.repair().area(), 8);
    let b = accept(&mut s, p, 0);
    let p = s.plan(a, f);
    assert!(p.repair().is_empty());
    let d = p
        .issue::<()>(|_, _, _| panic!("no native job"))
        .ok()
        .unwrap();
    let (a, ok) = s.submit(d, |_, _, _| Ok::<_, ()>(()));
    ok.unwrap();
    scene[1] = 4;
    let f = s.frame(scene, SIZE, delta);
    let p = s.plan(a, f);
    let a = accept(&mut s, p, 1);
    scene[6] = 9;
    let f = s.frame(scene, SIZE, delta);
    let p = s.plan(b, f.clone());
    assert_eq!(p.repair().area(), 2);
    let (b, result) = s.submit(draw(p), |_, _, _| Err(()));
    assert!(result.is_err());
    assert!(b.known().is_none());
    assert_eq!(s.accepted().unwrap()[6], 0);
    let p = s.plan(b, f.clone());
    assert_eq!(p.repair().area(), 8);
    accept(&mut s, p, 1);
    let p = s.plan(a, f);
    assert_eq!(p.repair().area(), 1);
    accept(&mut s, p, 0);
}
#[test]
fn competing_edits_rebase_without_rewinding_and_expired_or_resized_backings_repaint() {
    let mut s = RepairSurface::new(1);
    let f = s.frame([0; 8], SIZE, delta);
    let a = s.plan(s.target([255; 8]), f.clone());
    let a = accept(&mut s, a, 8);
    let b = s.plan(s.target([255; 8]), f.clone());
    let b = accept(&mut s, b, 0);
    let c = s.plan(s.target([255; 8]), f);
    let c = accept(&mut s, c, 0);
    let first = s.frame([1, 0, 0, 0, 0, 0, 0, 0], SIZE, delta);
    let second = s.frame([0, 0, 0, 0, 0, 0, 0, 2], SIZE, delta);
    let obsolete = draw(s.plan(c, first.clone()));
    let p = s.plan(a, first);
    let a = accept(&mut s, p, 1);
    let p = s.plan(b, second);
    assert_eq!(p.repair().area(), 1);
    accept(&mut s, p, 2);
    let (_, r) = s.submit(obsolete, |_, _, _| -> Result<(), ()> { panic!("obsolete") });
    assert_eq!(r, Err(Rejection::Obsolete));
    let f = s.frame([3; 8], SIZE, delta);
    let p = s.plan(s.target([0; 8]), f);
    accept(&mut s, p, 8);
    let f = s.frame([3; 8], SIZE, delta);
    let p = s.plan(a, f);
    assert_eq!(p.repair().area(), 8);
    let a = accept(&mut s, p, 0);
    let f = s.frame([3; 8], (4, 1), |_, _| panic!("resize needs no diff"));
    let p = s.plan(a, f);
    assert_eq!(p.repair().area(), 4);
    let drawn = draw(p);
    s.reset();
    assert_eq!(
        s.submit(drawn, |_, _, _| Ok::<_, ()>(())).1,
        Err(Rejection::Obsolete)
    );
    assert!(s.accepted().is_none());
}
#[test]
fn unchanged_presentations_do_not_evict_the_last_edit() {
    let mut s = RepairSurface::new(2);
    let f = s.frame([0; 8], SIZE, delta);
    let p = s.plan(s.target([0; 8]), f.clone());
    let a = accept(&mut s, p, 8);
    let p = s.plan(s.target([0; 8]), f);
    let mut b = accept(&mut s, p, 0);
    for i in 0..100 {
        let f = s.frame([0, 0, 1, 0, 0, 0, 0, 0], SIZE, delta);
        let p = s.plan(b, f);
        b = accept(&mut s, p, u64::from(i == 0));
    }
    let f = s.frame(*s.accepted().unwrap(), SIZE, delta);
    let p = s.plan(a, f);
    assert_eq!(p.repair().area(), 1);
    accept(&mut s, p, 0);
}
