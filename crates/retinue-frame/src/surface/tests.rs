use super::*;

fn draw(t: Target<u8>, f: Frame<u8>) -> Drawn<u8, u8> {
    t.draw(f, |s, _, b| {
        *b = *s;
        Ok::<_, ()>(())
    })
    .ok()
    .unwrap()
}

#[test]
fn changes_only_become_interactable_after_acceptance_and_unknown_targets_need_repair() {
    let mut s = Surface::default();
    let a = s.frame(1);
    let a_id = a.stamp();
    let t = s.target(0);
    let (t, ok) = s.submit(draw(t, a), |b, scene| {
        assert_eq!(b, scene);
        Ok::<_, ()>(())
    });
    assert!(ok.is_ok());
    let b = s.frame(2);
    let (t, err) = s.submit(draw(t, b.clone()), |_, _| Err("unmapped"));
    assert_eq!(err, Err(Rejection::Host("unmapped")));
    assert_eq!(s.accepted().unwrap().stamp(), a_id);
    assert_eq!(t.known(), None);
    let t = draw(t, b.clone()).discard();
    assert_eq!(t.known(), None);
    let (t, ok) = s.submit(draw(t, b), |_, _| Ok::<_, ()>(()));
    assert!(ok.is_ok());
    let accepted = s.accepted().unwrap();
    assert_eq!(*accepted.scene(), 2);
    assert_eq!(t.known(), Some(accepted.stamp()));
    // Exposure may require the same logical frame on a different backing.
    let (other, ok) = s.submit(draw(s.target(0), accepted.clone()), |_, _| Ok::<_, ()>(()));
    assert!(ok.is_ok());
    assert_eq!(other.known(), t.known());
}

#[test]
fn independent_targets_can_finish_out_of_order_but_cannot_rewind_accepted_input() {
    let mut s = Surface::default();
    let a = draw(s.target(0), s.frame(1));
    let b = draw(s.target(0), s.frame(2));
    let (new, ok) = s.submit(b, |_, _| Ok::<_, ()>(()));
    assert!(ok.is_ok());
    let (old, err) = s.submit(a, |_, _| -> Result<(), ()> {
        panic!("obsolete issue reached host")
    });
    assert_eq!(err, Err(Rejection::Obsolete));
    assert_eq!(old.known(), None);
    assert_eq!(new.known(), Some(s.accepted().unwrap().stamp()));
    let failure = old.draw(s.frame(3), |_, _, p| {
        *p = 42;
        Err("native finish failed")
    });
    let (old, err) = failure.err().unwrap();
    assert_eq!(err, Rejection::Host("native finish failed"));
    assert_eq!(old.known(), None);
    assert_eq!(*s.accepted().unwrap().scene(), 2);
}

#[test]
fn generation_rejects_wrong_surface_or_replaced_target_even_when_serials_match() {
    let mut a = Surface::default();
    let mut b = Surface::default();
    let f = a.frame(1);
    let (t, err) = b
        .target(0)
        .draw(f.clone(), |_, _, _| -> Result<(), ()> {
            panic!("wrong target drawn")
        })
        .err()
        .unwrap();
    assert_eq!(err, Rejection::Obsolete);
    assert_eq!(t.known(), None);
    let painted = draw(a.target(0), f);
    let (_, err) = b.submit(painted, |_, _| -> Result<(), ()> {
        panic!("wrong host called")
    });
    assert_eq!(err, Err(Rejection::Obsolete));
    let pending = draw(a.target(0), a.frame(2));
    a.reset();
    let (old, err) = a.submit(pending, |_, _| -> Result<(), ()> {
        panic!("stale mapping submitted")
    });
    assert_eq!(err, Err(Rejection::Obsolete));
    assert!(old.draw(a.frame(3), |_, _, _| Ok::<_, ()>(())).is_err());
    assert!(a.accepted().is_none());
}
