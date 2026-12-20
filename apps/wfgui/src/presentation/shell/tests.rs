use super::*;

#[test]
fn mounted_scroll_reads_match_the_accepted_window() {
    use retinue_frame::{
        sections::{Sections, SurfaceProducts},
        surface::repair::RepairSurface,
    };
    use retinue_render::work::{Executor, Limits};
    let size = (1280, 720);
    let screen = Rect {
        width: size.0,
        height: size.1,
        ..Rect::default()
    };
    let lanes = std::num::NonZeroUsize::MIN;
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 1,
    });
    let paint = |scene: &std::sync::Arc<Sections>,
                 buf: &mut [u8],
                 region: &retinue_render::damage::Region| {
        if let Some(ink) = scene
            .borrowed_target(size, region, &SurfaceProducts::default(), &pool, lanes)
            .unwrap()
        {
            let mut p = Painter::new(buf, size.0, size.1).unwrap();
            p.repair(region);
            ink.paint_on(&mut p, BACKGROUND);
            p.finish().unwrap();
        }
    };
    for scale in [1., 1.2] {
        let mut shell = view(scale, size);
        shell.pages.fixture();
        shell.set_page(Page::Foundry);
        shell.foundry.update(crate::data::foundry::fixture());
        let mut db = retinue_ui::lowering::programs::Programs::default();
        let mut surface = RepairSurface::new(3);
        let mut targets = [Some(surface.target(())), Some(surface.target(()))];
        let mut previous = vec![0; (size.0 * size.1 * 4) as usize];
        let mut backings = [vec![0xa5; previous.len()], vec![0x5a; previous.len()]];
        let mut used = 0;
        for (i, offset) in [0., 13., 41., 98., 43., 0.].into_iter().enumerate() {
            shell.foundry.jump(offset);
            let c = shell.geometry.center;
            shell.pointer_move(((c.x + 115) as f64, (c.y + 190) as f64));
            shell.prepare_paint();
            let scene = db.root(|db| shell.program(db)).unwrap();
            let mut full = vec![0; previous.len()];
            paint(&scene, &mut full, &screen.into());
            let f = surface.frame(scene, size, |a, b| a.changes(b));
            let offer = surface.offer(&f, |a, b| a.translated(b, BACKGROUND, BACKGROUND));
            let plan = surface.plan(targets[i % 2].take().unwrap(), f);
            // Start with the real contents of this alternating target.
            let actual = &mut backings[i % 2];
            let source = surface.accepted_stamp().map(|s| (s, previous.as_slice()));
            let done = plan
                .issue_output(source, offer.as_ref(), |s, out, _| {
                    if out.translated_pixels() > 0 {
                        used += 1;
                    }
                    out.execute(actual, |buf, r| {
                        paint(s, buf, r);
                        Ok::<_, ()>(())
                    })
                })
                .ok()
                .unwrap();
            assert!(
                actual.iter().zip(&full).all(|(a, b)| a.abs_diff(*b) <= 1),
                "incorrect output at offset {offset}, scale {scale}"
            );
            let (target, result) = surface.submit(done, |_, _, _| Ok::<_, ()>(()));
            result.unwrap();
            targets[i % 2] = Some(target);
            previous.copy_from_slice(actual);
        }
        assert!(
            used >= 3,
            "no effective production viewport transfers at {scale}: {used}"
        );
    }
}
#[test]
fn mounted_window_repairs_navigation_against_its_own_full_output() {
    use retinue_frame::sections::{Sections, SurfaceProducts};
    use retinue_render::{
        damage::Region,
        work::{Executor, Limits},
    };
    let size = (1280, 800);
    let screen = Rect {
        width: size.0,
        height: size.1,
        ..Default::default()
    };
    let mut shell = view(1.2, size);
    shell.pages.fixture();
    shell.foundry.update(crate::data::foundry::fixture());
    let mut db = retinue_ui::lowering::programs::Programs::default();
    let lanes = std::num::NonZeroUsize::MIN;
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 1,
    });
    let bank = SurfaceProducts::default();
    let paint = |scene: &std::sync::Arc<Sections>, buf: &mut [u8], repair: &Region| {
        if let Some(ink) = scene
            .borrowed_target(size, repair, &bank, &pool, lanes)
            .unwrap()
        {
            let mut p = Painter::new(buf, size.0, size.1).unwrap();
            ink.paint_on(&mut p, BACKGROUND);
            p.finish().unwrap();
        }
    };
    let mut previous: Option<std::sync::Arc<Sections>> = None;
    let mut actual = vec![0x52; size.0 as usize * size.1 as usize * 4];
    let mut last_full: Option<Vec<u8>> = None;
    for page in [
        Page::Inventory,
        Page::Foundry,
        Page::Relics,
        Page::Market,
        Page::Builds,
        Page::Mastery,
        Page::Settings,
        Page::Inventory,
    ] {
        shell.set_page(page);
        shell.prepare_paint();
        let program = db.root(|db| shell.program(db)).unwrap();
        let damage = previous.as_ref().map_or_else(
            || Region::from(screen),
            |p| p.changes(&program).regions(size),
        );
        assert!(
            !damage.is_empty(),
            "page switch publishes no changed ink: {page:?}"
        );
        let before = actual.clone();
        paint(&program, &mut actual, &damage);
        let mut full = vec![0xca; actual.len()];
        paint(&program, &mut full, &screen.into());
        let mut touched = vec![false; full.len() / 4];
        for r in damage.rects() {
            for y in r.y..r.y + r.height {
                let start = (y * size.0 + r.x) as usize;
                touched[start..start + r.width as usize].fill(true);
            }
        }
        for (n, (&a, &b)) in full.iter().zip(&actual).enumerate() {
            if touched[n / 4] {
                // Clipping native geometry at a repair edge can round coverage by one level.
                assert!(
                    a.abs_diff(b) <= 1,
                    "{page:?} repaired channel {n}: {a} vs {b}"
                );
            } else {
                assert_eq!(b, before[n], "{page:?} wrote outside repair at byte {n}");
                assert_eq!(
                    a,
                    last_full.as_ref().unwrap()[n],
                    "{page:?} missed changed ink at byte {n}"
                );
            }
        }
        let center = shell.geometry.center;
        let colors: std::collections::HashSet<_> = (center.y..center.y + center.height)
            .step_by(4)
            .flat_map(|y| {
                (center.x..center.x + center.width)
                    .step_by(4)
                    .map(move |x| ((y * size.0 + x) * 4) as usize)
            })
            .map(|n| &full[n..n + 4])
            .collect();
        assert!(colors.len() > 10, "missing page ink: {page:?}");
        last_full = Some(full);
        previous = Some(program);
    }
}

struct WindowInk {
    size: (u32, u32),
    products: retinue_frame::sections::SurfaceProducts,
    pool: retinue_render::work::Executor,
}
impl WindowInk {
    fn new(size: (u32, u32)) -> Self {
        Self {
            size,
            products: Default::default(),
            pool: retinue_render::work::Executor::new(retinue_render::work::Limits {
                participants: std::num::NonZeroUsize::MIN,
                tasks: 1,
            }),
        }
    }
    fn bind(
        &self,
        scene: &std::sync::Arc<retinue_frame::sections::Sections>,
        repair: &retinue_render::damage::Region,
    ) -> Option<retinue_frame::sections::TargetInk> {
        scene
            .borrowed_target(
                self.size,
                repair,
                &self.products,
                &self.pool,
                std::num::NonZeroUsize::MIN,
            )
            .unwrap()
    }
    fn paint(
        &self,
        scene: &std::sync::Arc<retinue_frame::sections::Sections>,
        buf: &mut [u8],
        repair: &retinue_render::damage::Region,
    ) {
        if let Some(ink) = self.bind(scene, repair) {
            let mut p = Painter::new(buf, self.size.0, self.size.1).unwrap();
            ink.paint_on(&mut p, BACKGROUND);
            p.finish().unwrap();
        }
    }
}

#[test]
fn bound_page_ink_survives_resize_and_owner_drop() {
    use retinue_render::damage::Region;
    for scale in [1.0, 1.2] {
        for page in [
            Page::Foundry,
            Page::Inventory,
            Page::Mastery,
            Page::Relics,
            Page::Market,
            Page::Builds,
            Page::Settings,
        ] {
            for sparse in [false, true] {
                let size = (1280, 800);
                let mut shell = view(scale, size);
                shell.pages.fixture();
                shell.set_page(page);
                shell.foundry.update(crate::data::foundry::fixture());
                shell.prepare_paint();
                let repair = if sparse {
                    Region::new([
                        Rect {
                            x: 20,
                            y: 10,
                            width: 630,
                            height: 100,
                        },
                        Rect {
                            x: 310,
                            y: 170,
                            width: 820,
                            height: 550,
                        },
                    ])
                } else {
                    Region::from(Rect {
                        width: size.0,
                        height: size.1,
                        ..Rect::default()
                    })
                };
                let scene = retinue_ui::lowering::programs::Programs::default()
                    .root(|db| shell.program(db))
                    .unwrap();
                let target = WindowInk::new(size);
                let ink = target.bind(&scene, &repair).unwrap();
                let mut expected = vec![0x57; (size.0 * size.1 * 4) as usize];
                target.paint(&scene, &mut expected, &repair);
                drop(scene);
                drop(target);
                shell.set_page(Page::Foundry);
                shell.resize((960, 600), 1.0).unwrap();
                drop(shell);
                let actual = std::thread::spawn(move || {
                    let mut pixels = vec![0x57; (size.0 * size.1 * 4) as usize];
                    let mut painter = Painter::with_threads(
                        &mut pixels,
                        size.0,
                        size.1,
                        std::num::NonZeroU32::MIN,
                    )
                    .unwrap();
                    ink.paint_on(&mut painter, BACKGROUND);
                    painter.finish().unwrap();
                    pixels
                })
                .join()
                .unwrap();
                let mismatch = actual.iter().zip(&expected).position(|(a, b)| a != b);
                assert_eq!(mismatch, None, "{page:?}, scale {scale}, sparse {sparse}");
            }
        }
    }
}

#[test]
fn nested_page_scroll_matches_full_draw_on_three_backings() {
    for transfer in [false, true] {
        check_nested_page_scroll(transfer);
    }
}

fn check_nested_page_scroll(transfer: bool) {
    for scale in [1.0, 1.25] {
        for page in [Page::Foundry, Page::Inventory, Page::Mastery, Page::Relics] {
            let mut shell = view(scale, (1920, 1080));
            shell.pages.fixture();
            if page != Page::Foundry {
                let listing = match page {
                    Page::Inventory => &mut shell.pages.inventory,
                    Page::Mastery => &mut shell.pages.mastery,
                    Page::Relics => &mut shell.pages.relics,
                    _ => unreachable!(),
                };
                let source = serde_json::to_value(&listing.items[0]).unwrap();
                let rows: Vec<_> = (0..80)
                    .map(|n| {
                        let mut row = source.clone();
                        row["id"] = serde_json::json!(format!("test-{n}"));
                        row["name"] = serde_json::json!(format!(
                            "{} {n:03}",
                            source["name"].as_str().unwrap()
                        ));
                        row
                    })
                    .collect();
                listing.replace_fixture(serde_json::json!({"items":rows}), &shell.pages.quotes);
            }
            shell.set_page(page);
            shell.foundry.update(crate::data::foundry::fixture());
            let size = shell.size;
            let count = (size.0 * size.1 * 4) as usize;
            let mut buffers = [0x57, 0xa5, 0x91].map(|tag| vec![tag; count]);
            let mut db = retinue_ui::lowering::programs::Programs::default();
            let mut surface = retinue_frame::surface::repair::RepairSurface::new(3);
            let target = WindowInk::new(size);
            let mut slots = std::array::from_fn::<_, 3, _>(|_| Some(surface.target(())));
            let mut expected = vec![0; count];
            let screen = Damage::Full.regions(size);
            let mut reduced = false;
            let mut moved = false;
            for step in 0..12 {
                if page == Page::Foundry {
                    shell.foundry.jump(step as f32 * 9.0);
                } else {
                    let listing = match page {
                        Page::Inventory => &mut shell.pages.inventory,
                        Page::Mastery => &mut shell.pages.mastery,
                        Page::Relics => &mut shell.pages.relics,
                        _ => unreachable!(),
                    };
                    let now = Instant::now();
                    if page == Page::Inventory && step == 5 {
                        let mut rows = serde_json::to_value(&listing.items).unwrap();
                        let title = rows[3]["name"].as_str().unwrap();
                        rows[3]["name"] = serde_json::json!(format!("{title} revised"));
                        listing.replace_fixture(
                            serde_json::json!({"items":rows}),
                            &shell.pages.quotes,
                        );
                    }
                    listing.scroll.to(step as f32 * 9.0, false, now);
                    listing.tick(now);
                    shell.pages.dirty = true;
                    shell.pages.layout();
                }
                let center = shell.geometry.center;
                shell.pointer_move(((center.x + 130) as f64, (center.y + 180) as f64));
                shell.prepare_paint();
                let program = db.root(|db| shell.program(db)).unwrap();
                target.paint(&program, &mut expected, &screen);
                let epoch = surface.frame(program, size, |a, b| a.changes(b));
                let offer = surface.offer(&epoch, |a, b| a.translated(b, BACKGROUND, BACKGROUND));
                let slot = step % slots.len();
                let plan = surface.plan(slots[slot].take().unwrap(), epoch);
                let [actual, prior] = buffers.get_disjoint_mut([slot, (slot + 2) % 3]).unwrap();
                let source = surface
                    .accepted_stamp()
                    .filter(|_| transfer)
                    .map(|s| (s, prior.as_slice()));
                let mut residual = None;
                let drawn = plan
                    .issue_output(source, offer.as_ref(), |scene, out, _| {
                        residual = Some(out.repair().clone());
                        moved |= out.translated_pixels() != 0;
                        out.execute(actual, |buf, repair| {
                            reduced |= repair.area() < u64::from(size.0) * u64::from(size.1);
                            target.paint(scene, buf, repair);
                            Ok::<_, ()>(())
                        })
                    })
                    .ok()
                    .unwrap();
                if let Some(n) = actual
                    .iter()
                    .zip(&expected)
                    .position(|(a, b)| a.abs_diff(*b) > 1)
                {
                    let x = (n / 4) as u32 % size.0;
                    let y = (n / 4) as u32 / size.0;
                    let max_error = actual
                        .iter()
                        .zip(&expected)
                        .map(|(a, b)| a.abs_diff(*b))
                        .max()
                        .unwrap();
                    panic!(
                        "transfer={transfer}, page={page:?}, scale={scale}, step={step}, pixel ({x},{y}): {} != {}, max error {max_error}, repair: {:?}",
                        actual[n],
                        expected[n],
                        residual.as_ref().map(|r| r.rects())
                    );
                }
                let (slot_target, result) = surface.submit(drawn, |_, _, _| Ok::<_, ()>(()));
                result.unwrap();
                slots[slot] = Some(slot_target);
            }
            assert!(reduced, "nested page must participate without app hints");
            if page == Page::Foundry {
                assert_eq!(
                    moved, transfer,
                    "clipped cells must not disable viewport transfer"
                );
            }
        }
    }
}

#[test]
fn chrome_layout_keeps_fractional_device_pixel_positions() {
    for scale in [1.1, 1.25, 1.5] {
        let shell = view(scale, (2560, 1440));
        let tree = shell.composition.tree.borrow();
        let id = tree
            .unique(composition::control_key(Control::Left))
            .unwrap()
            .unwrap();
        let bounds = tree.geometry(id).unwrap().layout;
        assert_eq!(bounds.width, 30.0);
        assert_eq!(bounds.height, 30.0);
        assert_eq!(bounds.x, 36.0);
        assert_eq!(bounds.y, 5.0);
    }
}

#[test]
fn page_switch_preserves_stationary_chrome_hover_without_capture() {
    let mut shell = view(1.0, (1920, 1080));
    let (_, rect, _) = shell
        .controls()
        .into_iter()
        .find(|(control, _, _)| *control == Control::Mastery)
        .unwrap();
    shell.pointer_move((
        (rect.x + rect.width / 2) as f64,
        (rect.y + rect.height / 2) as f64,
    ));
    assert_eq!(shell.hover, Some(Control::Mastery));
    shell.pointer_button(true, Instant::now());
    shell.pointer_button(false, Instant::now());
    assert_eq!(shell.page, Page::Mastery);
    assert_eq!(shell.press, None);
    assert_eq!(shell.hover, Some(Control::Mastery));
}

#[test]
fn chrome_capture_preserves_physical_hover_but_does_not_activate_on_drag_out() {
    let mut shell = view(1.0, (1920, 1080));
    let point = |control| {
        let (_, r, _) = shell
            .controls()
            .into_iter()
            .find(|(c, _, _)| *c == control)
            .unwrap();
        ((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64)
    };
    let (first, second) = (point(Control::Mastery), point(Control::Inventory));
    let page = shell.page;
    let now = Instant::now();
    shell.pointer_move(first);
    shell.pointer_button(true, now);
    shell.pointer_move(second);
    assert_eq!(shell.press, Some(PressOwner::Chrome(Control::Mastery)));
    assert_eq!(shell.hover, Some(Control::Inventory));
    shell.pointer_button(false, now);
    assert_eq!(shell.press, None);
    assert_eq!(shell.page, page);
}

#[test]
fn page_switch_cancels_the_shell_press_owner() {
    let mut shell = view(1.0, (1920, 1080));
    shell.set_page(Page::Foundry);
    shell.foundry.update(crate::data::foundry::fixture());
    present_page(&shell);
    let grid = shell.foundry.capture_bounds("foundry.grid").unwrap();
    let center = shell.geometry.center;
    let point = (
        (center.x + center.width - shell.px(9.0)) as f64,
        (center.y + grid.y + shell.px(3.0)) as f64,
    );
    shell.pointer_move(point);
    shell.pointer_button(true, Instant::now());
    assert_eq!(shell.press, Some(PressOwner::Page));
    shell.set_page(Page::Settings);
    assert_eq!(shell.press, None);
}

#[test]
fn modal_interrupts_a_rail_press_without_activating_it() {
    let mut shell = view(1.0, (1920, 1080));
    shell.set_page(Page::Settings);
    let rect = shell
        .pages
        .rail
        .buttons
        .iter()
        .find(|b| b.key == "rail:tab:market")
        .unwrap()
        .rect;
    let right = shell.geometry.right;
    shell.pointer_move((
        (right.x + rect.x + rect.width / 2) as f64,
        (right.y + rect.y + rect.height / 2) as f64,
    ));
    shell.pointer_button(true, Instant::now());
    assert_eq!(shell.press, Some(PressOwner::Rail));
    shell.settings.activate(settings::Action::ClearRendered);
    present_page(&shell);
    shell.pointer_button(false, Instant::now());
    assert_eq!(shell.press, None);
    assert!(!shell.pages.rail_tab);
    shell.settings.activate(settings::Action::Cancel);
    present_page(&shell);
    shell.pages.button(true, false);
    assert!(
        !shell.pages.rail_tab,
        "interrupted child capture must be canceled too"
    );
    shell.pointer_button(true, Instant::now());
    shell.pointer_button(false, Instant::now());
    assert!(
        shell.pages.rail_tab,
        "a new click needs no intervening motion"
    );
}

#[test]
fn page_switch_cancels_a_rail_press_but_allows_the_next_click_without_motion() {
    let mut shell = view(1.0, (1920, 1080));
    let rect = shell
        .pages
        .rail
        .buttons
        .iter()
        .find(|b| b.key == "rail:tab:market")
        .unwrap()
        .rect;
    let right = shell.geometry.right;
    shell.pointer_move((
        (right.x + rect.x + rect.width / 2) as f64,
        (right.y + rect.y + rect.height / 2) as f64,
    ));
    shell.pointer_button(true, Instant::now());
    assert_eq!(shell.press, Some(PressOwner::Rail));
    shell.set_page(Page::Mastery);
    shell.pointer_button(false, Instant::now());
    assert_eq!(shell.press, None);
    assert!(!shell.pages.rail_tab);
    shell.pointer_button(true, Instant::now());
    shell.pointer_button(false, Instant::now());
    assert!(shell.pages.rail_tab);
}

#[test]
fn foundry_scrollbar_drag_moves_content_at_fractional_scales() {
    for scale in [0.9, 0.95, 1.0, 1.05, 1.1, 1.15, 1.2, 1.25, 1.3, 1.5, 2.0] {
        let mut shell = view(scale, (2560, 1440));
        shell.set_page(Page::Foundry);
        shell.foundry.update(crate::data::foundry::fixture());
        present_page(&shell);
        let center = shell.geometry.center;
        let grid = shell.foundry.capture_bounds("foundry.grid").unwrap();
        let x = (center.x + center.width - shell.px(9.0)) as f64;
        let y = (center.y + grid.y + shell.px(3.0)) as f64;
        shell.pointer_move((x, y));
        shell.pointer_button(true, Instant::now());
        let before = shell.foundry.offset;
        shell.pointer_move((x - 100.0, y + grid.height as f64 / 3.0));
        assert!(
            shell.foundry.offset > before,
            "scrollbar did not move content at {scale}"
        );
        shell.pointer_button(false, Instant::now());
        let released = shell.foundry.offset;
        shell.pointer_move((x - 100.0, y + grid.height as f64 / 2.0));
        assert_eq!(
            shell.foundry.offset, released,
            "released scrollbar moved at {scale}"
        );
    }
}

#[test]
fn page_drag_release_over_right_rail_reaches_its_owner() {
    for scale in [1.0, 1.25, 2.0] {
        let mut shell = view(scale, (2560, 1440));
        shell.set_page(Page::Foundry);
        shell.foundry.update(crate::data::foundry::fixture());
        present_page(&shell);
        let center = shell.geometry.center;
        let grid = shell.foundry.capture_bounds("foundry.grid").unwrap();
        let x = (center.x + center.width - shell.px(9.0)) as f64;
        let y = (center.y + grid.y + shell.px(3.0)) as f64;
        let now = Instant::now();
        shell.pointer_move((x, y));
        shell.pointer_button(true, now);
        assert_eq!(shell.press, Some(PressOwner::Page));
        for event in 0..1800 {
            let fraction = (event % 120).min(120 - event % 120) as f64 / 120.0;
            shell.pointer_move((x - 100.0, y + fraction * grid.height as f64));
            shell.tick(now + Duration::from_millis(event * 17));
        }
        let right = shell.geometry.right;
        assert!(right.width > 0);
        shell.pointer_move(((right.x + right.width / 2) as f64, y + 200.0));
        shell.pointer_button(false, now + Duration::from_secs(31));
        assert_eq!(shell.press, None, "page capture retained at {scale}");
        let offset = shell.foundry.offset;
        shell.pointer_move((x - 100.0, y + 400.0));
        assert_eq!(
            shell.foundry.offset, offset,
            "released thumb still follows pointer"
        );
    }
}

#[test]
fn rail_animation_does_not_dirty_unchanged_title_paint() {
    let mut shell = Shell::new(Some(Snapshot::fixture()), 1.0).unwrap();
    render(&shell);
    let now = Instant::now();
    shell.activate(Control::Left, now);
    let damage = shell
        .tick(now + Duration::from_millis(85))
        .bounds(shell.size)
        .unwrap();
    assert!(
        damage.y >= shell.geometry.title.height,
        "unexpected damage: {damage:?}"
    );
}

#[test]
fn composition_geometry_drives_chrome_and_local_damage() {
    for scale in [1.0, 1.25, 2.0] {
        let shell = view(scale, (2560, 1440));
        for (control, rect, _) in shell.controls() {
            let key = composition::control_key(control);
            assert_eq!(shell.composition.rect(key), rect);
            if !rect.is_empty() {
                assert_eq!(
                    shell.composition.hit_test((
                        (rect.x + rect.width / 2) as f64,
                        (rect.y + rect.height / 2) as f64
                    )),
                    Some(key)
                );
            }
            if control == Control::Smaller || control == Control::Larger {
                assert_eq!(rect.y, shell.px(7.5));
            }
        }
        assert_eq!(
            shell.page_damage(Damage::Full),
            Damage::rect(shell.geometry.center)
        );
        assert_eq!(
            shell.page_damage(Damage::rect(Rect {
                x: 3,
                y: 4,
                width: 10,
                height: 12
            })),
            Damage::rect(Rect {
                x: shell.geometry.center.x + 3,
                y: shell.geometry.center.y + 4,
                width: 10,
                height: 12
            })
        );
    }
}

#[test]
fn scaled_minimum_keeps_the_mastery_grid_visible() {
    for scale in [1.0, 1.25, 2.0] {
        let mut shell = view(scale, (2560, 1440));
        let minimum = shell.minimum_size();
        assert_eq!(minimum, ((1024.0 * scale) as u32, (600.0 * scale) as u32));
        shell.resize(minimum, 1.0).unwrap();
        shell.pages.fixture();
        shell.set_page(Page::Mastery);
        let grid = shell.pages.ui.bounds("page.grid").unwrap();
        assert!(grid.height >= shell.px(100.0), "{scale}: {grid:?}");
        shell.resize((minimum.0 * 2, minimum.1 * 2), 2.0).unwrap();
        assert_eq!(shell.minimum_size(), minimum, "window minimum is logical");
    }
}

#[test]
fn explicit_market_navigation_opens_a_drawer_when_the_rail_does_not_fit() {
    let mut shell = view(1.25, (1200, 800));
    assert!(!shell.right_available);
    let center = shell.geometry.center;
    shell.show_market_rail();
    shell.tick(Instant::now() + MOTION);
    assert!(shell.right_available);
    assert_eq!(shell.geometry.center, center);
    assert_eq!(shell.geometry.right.width, shell.px(400.0));
    shell.activate(Control::Right, Instant::now());
    shell.tick(Instant::now() + MOTION);
    assert_eq!(shell.geometry.right.width, 0);
}

#[test]
fn fractional_wheel_retargets_until_redraw_and_pixels_apply_immediately() {
    for scale in [1.0, 1.2, 2.0] {
        let mut shell = view(scale, (1280, 720));
        shell.set_page(Page::Foundry);
        shell.foundry.update(crate::data::foundry::fixture());
        let now = Instant::now();
        let interval = Duration::from_millis(6);
        for i in 0..8 {
            let at = now + Duration::from_millis(12 * i);
            let input = ScrollInput::wheel(shell.wheel_step() / 8., at, interval);
            assert_eq!(shell.center_wheel(input), Damage::None);
        }
        assert_eq!(shell.foundry.offset, 0);
        assert!(shell.foundry.deadline().is_some());
        shell.tick(now + Duration::from_millis(100));
        assert!((1..(60. * scale) as u32).contains(&shell.foundry.offset));
        let end = now + Duration::from_millis(300);
        shell.tick(end);
        assert_eq!(shell.foundry.offset, (60. * scale) as u32);
        shell.center_wheel(ScrollInput::pixels(7.25, end));
        assert_eq!(shell.foundry.offset, (60. * scale) as u32 + 7);
    }
}

fn render(shell: &Shell) -> Vec<u8> {
    let size = shell.size;
    shell.prepare_paint();
    let program = retinue_ui::lowering::programs::Programs::default()
        .root(|db| shell.program(db))
        .unwrap();
    let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
    WindowInk::new(size).paint(&program, &mut pixels, &Damage::Full.regions(size));
    pixels
}

#[test]
fn filter_dismissal_consumes_chrome_press_and_release() {
    for control in [Control::Left, Control::Settings, Control::Larger] {
        let mut shell = view(1.25, (1920, 1080));
        shell.set_page(Page::Foundry);
        shell.foundry.update(crate::data::foundry::fixture());
        shell.foundry.open_filters();
        let (_, r, _) = shell
            .controls()
            .into_iter()
            .find(|(c, _, _)| *c == control)
            .unwrap();
        shell.pointer_move(((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64));
        shell.pointer_button(true, Instant::now());
        shell.pointer_button(false, Instant::now());
        assert!(!shell.foundry.filters_open());
        assert_eq!(shell.page, Page::Foundry);
        assert!(!shell.left_collapsed);
        assert_eq!(shell.scale(), 1.25);
        assert_eq!(
            shell.focus(),
            Some(Focus::Foundry(foundry::Action::Filters))
        );
    }
}

#[test]
fn ordinary_listing_hover_invalidates_the_card_not_the_pane() {
    for page in [Page::Inventory, Page::Mastery, Page::Relics] {
        let mut shell = view(1.2, (1920, 1080));
        shell.pages.fixture();
        shell.set_page(page);
        let card = shell.pages.ui.bounds("page.card").unwrap();
        let inside = ((card.x + 5) as f64, (card.y + 5) as f64);
        let pane = shell.pages.ui.size;
        shell.pages.pointer(false, (-1.0, -1.0));
        shell.pages.tick(Instant::now());
        let hover = shell.pages.pointer(false, inside).regions(pane);
        assert!(
            hover.area() > 0 && hover.area() < u64::from(pane.0) * u64::from(pane.1),
            "{page:?}"
        );
        assert_eq!(shell.pages.input_dirty.0.regions(pane), hover);
        assert_eq!(shell.pages.pointer(false, inside), Damage::None);
        assert_eq!(
            shell.pages.pointer(false, (-1.0, -1.0)).regions(pane),
            hover
        );
    }
}

#[test]
fn listing_menu_dismisses_across_rails_without_activating_the_background() {
    for page in [Page::Inventory, Page::Mastery, Page::Relics] {
        for control in [Control::Left, Control::Settings, Control::Larger] {
            let mut shell = view(1.25, (1920, 1080));
            shell.pages.fixture();
            shell.set_page(page);
            let card = shell.pages.ui.bounds("page.card").unwrap();
            let center = shell.geometry.center;
            shell.pointer_move((
                (center.x + card.x + 5) as f64,
                (center.y + card.y + 5) as f64,
            ));
            assert!(shell.open_context_menu(false));
            assert!(shell.pages.ui.bounds("page.menu").is_some());
            let (_, r, _) = shell
                .controls()
                .into_iter()
                .find(|(c, _, _)| *c == control)
                .unwrap();
            shell.pointer_move(((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64));
            shell.pointer_button(true, Instant::now());
            shell.pointer_button(false, Instant::now());
            assert!(shell.pages.ui.bounds("page.menu").is_none());
            assert_eq!(shell.page, page);
            assert!(!shell.left_collapsed);
            assert_eq!(shell.scale(), 1.25);
        }
    }
}

#[test]
fn context_menu_takes_keyboard_focus_from_the_chrome_or_other_rail() {
    for page in [Page::Inventory, Page::Mastery, Page::Relics] {
        for owner in [
            KeyboardOwner::Chrome(Control::Settings),
            KeyboardOwner::Rail,
        ] {
            let mut shell = view(1.25, (1920, 1080));
            shell.pages.fixture();
            shell.set_page(page);
            shell.take_keyboard(owner);
            if owner == KeyboardOwner::Rail {
                shell.pages.rail.focus = Some("rail:tab:market".into());
            }
            let card = shell.pages.ui.bounds("page.card").unwrap();
            shell.pointer_move((
                (shell.geometry.center.x + card.x + 5) as f64,
                (shell.geometry.center.y + card.y + 5) as f64,
            ));
            assert!(shell.open_context_menu(false));
            assert_eq!(shell.keyboard, KeyboardOwner::Page);
            assert_eq!(shell.pages.rail.focus, None);
            assert!(shell.pages.ui.modal_open());
        }
    }
}

#[test]
fn settings_navigation_is_transparent_and_all_pages_share_hover_edges() {
    for scale in [1.0, 1.25, 2.0] {
        let mut shell = view(scale, (2560, 1440));
        shell.set_page(Page::Foundry);
        for control in [Control::Settings, Control::Inventory] {
            let rect = shell
                .controls()
                .into_iter()
                .find(|(c, _, _)| *c == control)
                .unwrap()
                .1;
            shell.pointer_move((-1.0, -1.0));
            let pixels = render(&shell);
            let width = shell.size.0;
            let pixel = |pixels: &[u8], x: u32, y: u32| -> [u8; 4] {
                pixels[((y * width + x) * 4) as usize..((y * width + x) * 4 + 4) as usize]
                    .try_into()
                    .unwrap()
            };
            let x = shell.geometry.left.x + shell.geometry.left.width - shell.px(1.0);
            let y = rect.y + rect.height / 2;
            assert_eq!(pixel(&pixels, x, y), BACKGROUND);
            shell.pointer_move(((rect.x + rect.width / 2) as f64, y as f64));
            let pixels = render(&shell);
            assert_eq!(pixel(&pixels, x, y), crate::presentation::style::NAV_HOVER);
        }
    }
}

#[test]
fn navigation_hover_damage_includes_the_trailing_indicator_immediately() {
    for scale in [1.0, 1.25, 2.0] {
        let mut shell = view(scale, (2560, 1440));
        shell.set_page(Page::Foundry);
        for control in [Control::Relics, Control::Settings] {
            let r = shell
                .controls()
                .into_iter()
                .find(|(c, _, _)| *c == control)
                .unwrap()
                .1;
            shell.pointer_move((-1.0, -1.0));
            let mut pixels = render(&shell);
            let damage =
                shell.pointer_move(((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64));
            let repair = damage.bounds(shell.size).unwrap();
            let edge = (
                shell.geometry.left.x + shell.geometry.left.width - shell.px(1.0),
                r.y + r.height / 2,
            );
            assert!(repair.contains(edge.0 as f64, edge.1 as f64));
            shell.prepare_paint();
            let program = retinue_ui::lowering::programs::Programs::default()
                .root(|db| shell.program(db))
                .unwrap();
            WindowInk::new(shell.size).paint(&program, &mut pixels, &repair.into());
            let expected = render(&shell);
            let mismatch = pixels
                .iter()
                .zip(expected)
                .position(|(a, b)| a.abs_diff(b) > 1);
            assert_eq!(mismatch, None, "hover {control:?} at {scale}");
            let damage = shell.pointer_move((-1.0, -1.0));
            assert!(
                damage
                    .bounds(shell.size)
                    .unwrap()
                    .contains(edge.0 as f64, edge.1 as f64)
            );
        }
    }
}

#[test]
fn title_scale_edits_shared_preferences_and_warning_survives_data_refresh() {
    let mut shell = view(1.25, (1920, 1080));
    shell.activate(Control::Larger, Instant::now());
    assert_eq!(shell.preferences.scale(), 1.3);
    assert_eq!(shell.settings.ui_scale, 1.3);
    assert!(!shell.preferences.take_changes().is_empty());
    shell
        .settings
        .set_preference_error(Some("Preferences not saved".into()));
    shell.settings.update(crate::domain::storage::Update {
        snapshot: Snapshot::fixture(),
        error: None,
    });
    assert!(shell.settings.preference_error.is_some());
    assert!(
        shell
            .label(Control::Settings)
            .contains("could not be saved")
    );
    shell.settings.set_preference_error(None);
    assert_eq!(shell.label(Control::Settings), "Settings");
}

fn capture_focus(name: &str, shell: &Shell, pixels: &[u8], bounds: Rect) {
    let Some(directory) = std::env::var_os("GUI_FOCUS_CAPTURES") else {
        return;
    };
    let directory = std::path::PathBuf::from(directory);
    std::fs::create_dir_all(&directory).unwrap();
    let image = retinue_render::image::RgbImage::from_fn(bounds.width, bounds.height, |x, y| {
        let i = ((y + bounds.y) as usize * shell.size.0 as usize + (x + bounds.x) as usize) * 4;
        retinue_render::image::Rgb([pixels[i + 2], pixels[i + 1], pixels[i]])
    });
    image
        .save(directory.join(format!("{name}-{}.png", (shell.scale() * 100.0).round())))
        .unwrap();
}

#[test]
fn pointer_focus_is_invisible_and_keyboard_rings_are_shared_across_pages() {
    use retinue_ui::{desktop::winit::keyboard::Key, desktop::winit::keyboard::NamedKey};
    for scale in [1.0, 1.25, 2.0] {
        let mut shell = view(scale, (1920, 1080));
        for (name, focus) in [
            ("title", Focus::Chrome(Control::Close)),
            ("settings", Focus::Settings(settings::Action::ClearMemory)),
            ("foundry", Focus::Foundry(foundry::Action::Filters)),
        ] {
            if matches!(focus, Focus::Foundry(_)) {
                shell.set_page(Page::Foundry);
                shell.foundry.update(crate::data::foundry::fixture());
            }
            let baseline = render(&shell);
            shell.focus_visible.pointer_down();
            shell.set_focus(Some(focus));
            let pointer = render(&shell);
            let check = match name {
                "title" => shell.geometry.title,
                "foundry" => {
                    let rect = shell.foundry.capture_bounds("foundry.toolbar").unwrap();
                    Rect {
                        x: rect.x + shell.geometry.center.x,
                        y: rect.y + shell.geometry.center.y,
                        ..rect
                    }
                }
                _ => shell.geometry.center,
            };
            let ink = match name {
                "foundry" => shell
                    .foundry
                    .text_ink((shell.geometry.center.x, shell.geometry.center.y), check),
                _ => Vec::new(),
            };
            assert_eq!(
                crate::presentation::pixel_tests::mismatch(
                    &pointer,
                    &baseline,
                    shell.size.0,
                    check,
                    &ink
                ),
                None,
                "mouse focus drew a ring: {name}/{scale}"
            );
            shell.note_keyboard(Key::Named(NamedKey::Tab));
            let keyboard = render(&shell);
            assert!(keyboard != pointer, "missing keyboard ring: {name}/{scale}");
            assert!(keyboard.chunks_exact(4).any(|pixel| pixel == rgb(0xaa9af9)));
            let bounds = if name == "title" {
                shell.geometry.title
            } else {
                shell.geometry.center
            };
            capture_focus(&format!("{name}-pointer"), &shell, &pointer, bounds);
            capture_focus(&format!("{name}-keyboard"), &shell, &keyboard, bounds);
            shell.set_focus(None);
        }
        shell.focus_visible.pointer_down();
        shell.set_focus(Some(Focus::Foundry(foundry::Action::Search)));
        assert!(
            render(&shell)
                .chunks_exact(4)
                .any(|pixel| pixel == rgb(0xaa9af9))
        );
    }
}

#[test]
fn keyboard_modality_survives_hover_and_focus_transfer_but_ignores_shortcuts() {
    use retinue_ui::{desktop::winit::keyboard::Key, desktop::winit::keyboard::NamedKey};
    let mut shell = view(1.0, (1440, 900));
    shell.pointer_move((50.0, 20.0));
    shell.pointer_button(true, Instant::now());
    shell.pointer_move((300.0, 20.0));
    shell.pointer_button(false, Instant::now());
    assert!(!shell.focus_visible.shows(true, false));
    shell.note_keyboard(Key::Named(NamedKey::Shift));
    assert!(!shell.focus_visible.shows(true, false));
    for modifiers in [
        ModifiersState::CONTROL,
        ModifiersState::ALT,
        ModifiersState::META,
    ] {
        shell.modifiers = modifiers;
        shell.note_keyboard(Key::Character("r"));
        assert!(!shell.focus_visible.shows(true, false));
    }
    shell.modifiers = ModifiersState::SHIFT;
    shell.note_keyboard(Key::Named(NamedKey::Tab));
    assert!(shell.focus_visible.shows(true, false));
    shell.pointer_move((400.0, 40.0));
    shell.set_focus(Some(Focus::Settings(settings::Action::ClearRendered)));
    assert!(shell.focus_visible.shows(true, false));
    shell.settings.activate(settings::Action::ClearRendered);
    assert_eq!(shell.settings.focus, Some(settings::Action::Cancel));
    assert!(shell.focus_visible.shows(true, false));
    present_page(&shell);
    shell.settings.activate(settings::Action::Cancel);
    assert_eq!(shell.settings.focus, Some(settings::Action::ClearRendered));
    assert!(shell.focus_visible.shows(true, false));
}

#[test]
fn rail_and_window_buttons_have_matching_highlight_bounds() {
    for scale in [1.0, 1.25, 1.5, 2.0] {
        let mut shell = view(scale, (2560, 1440));
        let controls = shell.controls();
        let reference = controls
            .iter()
            .find(|(c, _, _)| *c == Control::Close)
            .unwrap()
            .1;
        let layout = |shell: &Shell, control| {
            let tree = shell.composition.tree.borrow();
            let id = tree
                .unique(composition::control_key(control))
                .unwrap()
                .unwrap();
            tree.geometry(id).unwrap().layout
        };
        let reference_layout = layout(&shell, Control::Close);
        for control in [
            Control::Left,
            Control::Right,
            Control::Minimize,
            Control::Maximize,
        ] {
            let bounds = controls.iter().find(|(c, _, _)| *c == control).unwrap().1;
            let layout = layout(&shell, control);
            assert_eq!(
                (layout.y, layout.width, layout.height),
                (
                    reference_layout.y,
                    reference_layout.width,
                    reference_layout.height
                )
            );
            assert_eq!(bounds.y, reference.y);
            assert_eq!(bounds.height, reference.height);
            assert!(bounds.width.abs_diff(reference.width) <= 1);
            if std::env::var_os("GUI_FOCUS_CAPTURES").is_some() {
                shell.pointer_move((
                    bounds.x as f64 + bounds.width as f64 / 2.0,
                    bounds.y as f64 + bounds.height as f64 / 2.0,
                ));
                let pixels = render(&shell);
                capture_focus(
                    &format!("hover-{control:?}"),
                    &shell,
                    &pixels,
                    bounds.expanded(shell.px(4.0)),
                );
            }
        }
        assert_eq!(
            shell.icons.get(Icon::Left, true).width,
            (16.0 * scale).round() as u32
        );
        assert_eq!(
            shell.icons.get(Icon::Right, true).width,
            (16.0 * scale).round() as u32
        );
    }
}

#[test]
fn rail_damage_repairs_alternating_buffers_like_a_full_repaint() {
    use retinue_frame::surface::mapped::ByAge;
    use retinue_ui::presentation_buffers::mapped::SurfaceInk;
    let size = (1440, 900);
    let full = Damage::Full.regions(size);
    for scale in [1.0, 1.25] {
        let mut shell = view(scale, size);
        let mut buffers = [0xa5, 0x5a].map(|p| vec![p; (size.0 * size.1 * 4) as usize]);
        let mut history = ByAge::default();
        let mut programs = retinue_ui::lowering::programs::Programs::default();
        let window = WindowInk::new(size);
        let origin = Instant::now();
        let mut presents = 0;
        let mut partial = false;
        for (cycle, control) in [Control::Left, Control::Right, Control::Left, Control::Right]
            .into_iter()
            .enumerate()
        {
            let now = origin + Duration::from_secs(cycle as u64);
            shell.activate(control, now);
            for frame in 0..=5 {
                shell.tick(now + MOTION.mul_f32(frame as f32 / 5.0));
                shell.prepare_paint();
                let scene = programs.root(|db| shell.program(db)).unwrap();
                let ink = SurfaceInk(scene.clone(), BACKGROUND);
                let Some(bind) = history.resolve(size, ink, SurfaceInk::changes) else {
                    continue;
                };
                let plan = bind(if presents < 2 { 0 } else { 2 });
                let repair = plan.repair().clone();
                partial |= repair.area() < full.area();
                let actual = &mut buffers[presents % 2];
                let done = plan
                    .issue(|_, _, _| {
                        window.paint(&scene, actual, &repair);
                        Ok::<_, ()>(())
                    })
                    .ok()
                    .unwrap();
                let mut expected = vec![0; actual.len()];
                window.paint(&scene, &mut expected, &full);
                let mismatch = actual
                    .iter()
                    .zip(expected)
                    .position(|(a, b)| a.abs_diff(b) > 1);
                assert_eq!(
                    mismatch, None,
                    "scale={scale}, cycle={cycle}, frame={frame}"
                );
                history.present(done, |_| Ok::<_, ()>(())).unwrap();
                presents += 1;
            }
        }
        assert!(
            presents > 2 && partial,
            "exercise buffer-age repair at {scale}"
        );
    }
}

fn view(scale: f32, size: (u32, u32)) -> Shell {
    let mut view = Shell::new(Some(Snapshot::fixture()), scale).unwrap();
    view.resize(size, 1.0).unwrap();
    present_page(&view);
    view
}
fn present_page(shell: &Shell) {
    shell.prepare_paint();
    if let Some(accept) = shell.presentation_receipt() {
        accept();
    }
}

#[test]
fn static_chrome_survives_page_activity_but_not_chrome_or_profile_changes() {
    let mut shell = view(1.0, (1440, 900));
    shell.prepare_paint();
    shell.pages.dirty = true;
    assert!(!shell.chrome.changed(&shell));
    shell.hover = Some(Control::Left);
    assert!(shell.chrome.changed(&shell));
    assert!(!shell.chrome.changed(&shell));
    shell.press = Some(PressOwner::Chrome(Control::Left));
    assert!(shell.chrome.changed(&shell));
    shell
        .foundry
        .snapshot
        .profile
        .get_or_insert_default()
        .player_name
        .push('!');
    assert!(shell.chrome.changed(&shell));
    shell.resize((1280, 720), 1.0).unwrap();
    assert!(shell.chrome.changed(&shell));
}

#[test]
fn rails_reverse_without_jumping_and_preserve_responsive_preferences() {
    let mut shell = view(1.0, (1440, 900));
    let now = Instant::now();
    assert_eq!(shell.geometry.left.width, 142);
    assert_eq!(shell.geometry.right.width, 400);
    shell.activate(Control::Left, now);
    shell.tick(now + MOTION / 2);
    assert_eq!(shell.geometry.left.width, 97);
    let before = shell.geometry;
    shell.activate(Control::Left, now + MOTION / 2);
    shell.tick(now + MOTION / 2);
    assert_eq!(shell.geometry, before);
    shell.tick(now + MOTION * 2);
    assert_eq!(shell.geometry.left.width, 142);
    assert_eq!(shell.composition.deadline(now + MOTION * 2, FRAME), None);
    shell.set_collapsed(true, false);
    shell.resize((960, 600), 1.0).unwrap();
    assert_eq!(shell.geometry.right.width, 0);
    shell.resize((1440, 900), 1.0).unwrap();
    assert_eq!(shell.geometry.left.width, 52);
    assert_eq!(shell.geometry.right.width, 400);
    shell.set_collapsed(true, true);
    shell.resize((1920, 1080), 1.0).unwrap();
    assert_eq!(shell.geometry.right.width, 0);
    shell.resize((1024, 700), 1.0).unwrap();
    shell.set_collapsed(false, false);
    let now = Instant::now();
    shell.activate(Control::Left, now);
    for elapsed in [Duration::ZERO, MOTION / 2, MOTION] {
        shell.tick(now + elapsed);
        assert_eq!(shell.geometry.right.width, 0);
    }
    shell.show_market_rail();
    assert_eq!(shell.geometry.right.width, 400);
    let now = Instant::now();
    shell.activate(Control::Right, now);
    shell.tick(now + MOTION);
    assert_eq!(shell.geometry.right.width, 0);
    assert!(!shell.force_right);
    assert!(!shell.right_available);
    assert_eq!(shell.composition.deadline(now + MOTION, FRAME), None);
}

#[test]
fn scaled_chrome_does_not_overlap_and_edges_survive_restore() {
    for (scale, size) in [
        (1.0, (1440, 900)),
        (1.25, (1920, 1080)),
        (1.5, (2560, 1440)),
        (2.0, (960, 600)),
    ] {
        let mut shell = view(scale, size);
        let g = shell.geometry;
        assert_eq!(g.center.y + g.center.height, size.1);
        assert!(g.left.x + g.left.width < g.center.x);
        assert!(g.center.width >= shell.px(360.0));
        assert!(g.center.x + g.center.width <= g.right.x);
        let controls = shell.controls();
        for (i, (control, rect, _)) in controls.iter().enumerate() {
            assert!(rect.x + rect.width <= size.0);
            for (next, other, _) in &controls[i + 1..] {
                assert!(
                    rect.intersection(*other).is_empty(),
                    "{control:?} {rect:?} overlaps {next:?} {other:?} at {scale}"
                );
            }
        }
        let close = controls
            .iter()
            .find(|(c, _, _)| *c == Control::Close)
            .unwrap()
            .1;
        assert_eq!(
            shell.resize_direction((close.x as f64 + 1.0, close.y as f64 + 1.0)),
            None
        );
        assert_eq!(
            shell.resize_direction((1.0, 1.0)),
            Some(ResizeDirection::NorthWest)
        );
        shell.maximized = true;
        assert_eq!(shell.resize_direction((1.0, 1.0)), None);
        shell.maximized = false;
        assert_eq!(
            shell.resize_direction((1.0, 1.0)),
            Some(ResizeDirection::NorthWest)
        );
        shell.activate(Control::Larger, Instant::now());
        if scale < 2.0 {
            assert!((shell.settings.ui_scale - (scale + 0.05)).abs() < 0.001);
        }
    }
}

#[test]
fn settings_confirmation_blocks_chrome_and_keeps_focus_inside_the_modal() {
    let mut shell = view(1.25, (1920, 1080));
    shell.set_focus(Some(Focus::Settings(settings::Action::ClearRendered)));
    present_page(&shell);
    shell.settings.activate(settings::Action::ClearRendered);
    shell.activate(Control::Left, Instant::now());
    assert!(!shell.left_collapsed);
    present_page(&shell);
    assert_eq!(shell.settings.focus, Some(settings::Action::Cancel));
    shell.focus_next_group();
    assert_eq!(shell.keyboard, KeyboardOwner::Page);
    assert_eq!(shell.settings.focus, Some(settings::Action::Cancel));
    shell.focus_next(false);
    assert_eq!(shell.settings.focus, Some(settings::Action::Confirm));
    shell.focus_next(true);
    assert_eq!(shell.settings.focus, Some(settings::Action::Cancel));
}

#[test]
fn group_navigation_enters_foundry_and_does_not_escape_filters() {
    let mut shell = view(1.0, (1440, 900));
    shell.set_page(Page::Foundry);
    shell.set_focus(Some(Focus::Chrome(Control::Foundry)));
    shell.focus_next_group();
    assert!(matches!(shell.focus(), Some(Focus::Foundry(_))));
    shell.foundry.activate(foundry::Action::Filters);
    let first = shell.foundry.focus;
    assert!(shell.foundry.popup_open() && first.is_some());
    shell.focus_next_group();
    assert_eq!(shell.foundry.focus, first);
    assert_eq!(shell.keyboard, KeyboardOwner::Page);
}

#[test]
fn chrome_release_on_page_does_not_activate_and_disabled_controls_do_not_focus() {
    let mut shell = view(1.0, (1000, 760));
    let now = Instant::now();
    shell.pointer_move((50.0, 20.0));
    shell.pointer_button(true, now);
    shell.pointer_move((500.0, 300.0));
    shell.pointer_button(false, now);
    assert!(!shell.left_collapsed);
    assert_eq!(shell.press, None);
    let rect = shell
        .controls()
        .into_iter()
        .find(|(c, _, _)| *c == Control::Right)
        .unwrap()
        .1;
    shell.set_focus(None);
    shell.pointer_move((rect.x as f64 + 3.0, rect.y as f64 + 3.0));
    shell.pointer_button(true, now);
    assert_eq!(shell.focus(), None);
}

#[test]
fn rail_click_ends_page_editing_and_never_forwards_unhandled_keys() {
    use retinue_ui::desktop::winit::keyboard::{Key, NamedKey};
    let mut shell = view(1.0, (1440, 900));
    shell.set_page(Page::Foundry);
    shell.set_focus(Some(Focus::Foundry(foundry::Action::Search)));
    shell.key_pressed(Key::Character("a"), false);
    assert_eq!(shell.foundry.query(), "a");
    let rail = shell.geometry.right;
    let tab = shell.pages.rail.bounds("rail:tab:market").unwrap();
    shell.pointer_move((
        (rail.x + tab.x + tab.width / 2) as f64,
        (rail.y + tab.y + tab.height / 2) as f64,
    ));
    shell.pointer_button(true, Instant::now());
    shell.pointer_button(false, Instant::now());
    assert_eq!(shell.keyboard, KeyboardOwner::Rail);
    assert_eq!(shell.foundry.focus, None);
    shell.key_pressed(Key::Character("b"), false);
    assert_eq!(shell.foundry.query(), "a");
    shell.resize((960, 720), 1.).unwrap();
    assert_eq!(shell.keyboard, KeyboardOwner::Page);
    assert_eq!(shell.pages.rail.focus, None);
    shell.key_pressed(Key::Named(NamedKey::F6), false);
    assert_eq!(shell.keyboard, KeyboardOwner::Chrome(Control::Foundry));
}

#[test]
fn tab_continues_from_the_current_page_selection() {
    use retinue_ui::desktop::winit::keyboard::{Key, NamedKey};
    let mut shell = view(1.0, (1440, 900));
    shell.set_page(Page::Foundry);
    shell.foundry.update(crate::data::foundry::fixture());
    let controls = shell.foundry.controls();
    shell.foundry.focus_action(Some(controls[0].0));
    shell.key_pressed(Key::Named(NamedKey::Tab), false);
    assert_eq!(shell.foundry.focus, Some(controls[1].0));
    shell.modifiers = ModifiersState::SHIFT;
    shell.key_pressed(Key::Named(NamedKey::Tab), false);
    assert_eq!(shell.foundry.focus, Some(controls[0].0));
}

#[test]
fn shell_renders_all_rail_states_at_fractional_scales() {
    for scale in [1.0, 1.25, 1.5] {
        let mut shell = view(scale, (1920, 1080));
        let now = Instant::now();
        shell.activate(Control::Left, now);
        shell.activate(Control::Right, now);
        for elapsed in [Duration::ZERO, MOTION / 2, MOTION] {
            shell.tick(now + elapsed);
            let pixels = render(&shell);
            assert!(pixels.chunks_exact(4).all(|p| p[3] == 255));
        }
    }
}
