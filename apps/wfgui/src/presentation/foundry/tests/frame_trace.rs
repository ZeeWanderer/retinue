use super::*;

pub(super) const STEPS: [&str; 10] = [
    "open",
    "idle",
    "hover",
    "translate",
    "admit",
    "return",
    "reorder",
    "asset",
    "filter",
    "resize",
];

pub(super) fn descriptor() -> Descriptor {
    Descriptor {
        id: "fixture-portrait".into(),
        path: "fixture.png".into(),
        digest: "09".repeat(32),
    }
}

fn snapshot(reordered: bool) -> Snapshot {
    let mut snapshot = model::fixture();
    for c in snapshot.items.iter_mut().take(8) {
        c.asset = Some(Asset {
            id: descriptor().id,
            ..Default::default()
        });
    }
    if reordered {
        snapshot.items.swap(0, 1);
        snapshot.revision += 1;
    }
    snapshot
}

pub(super) fn image(scale: f32) -> (Key, Resource<RasterImage>) {
    let size = (105. * scale).round() as u32;
    let key = descriptor().key(size).unwrap();
    let mut cache = retinue_render::resources::ResourceCache::new(1024 * 1024);
    let image = RasterImage::from_rgba(retinue_render::image::RgbaImage::from_pixel(
        size,
        size,
        retinue_render::image::Rgba([12, 75, 90, 255]),
    ))
    .unwrap();
    (key, cache.insert(key, image))
}

pub(super) fn apply_with(
    view: &mut Foundry,
    step: &str,
    scale: f32,
    move_pointer: impl FnOnce(&mut Foundry, (f64, f64)) -> Damage,
) -> Damage {
    match step {
        "open" => {
            view.resize((1100, 640), scale);
            view.update(snapshot(false));
            view.assets(vec![descriptor()]);
            Damage::Full
        }
        "idle" => Damage::None,
        "hover" => move_pointer(view, (100., 300.)),
        "translate" | "admit" | "return" => {
            let now = Instant::now();
            view.scroll.to(
                match step {
                    "translate" => 9.,
                    "admit" => 233.,
                    _ => 0.,
                },
                false,
                now,
            );
            view.tick(now)
        }
        "reorder" => view.update(snapshot(true)),
        "asset" => {
            let damage = view.accept_images(vec![image(scale)], vec![]);
            assert_ne!(damage, Damage::None);
            damage
        }
        "filter" => {
            view.set_search("Mesa");
            Damage::Full
        }
        "resize" => {
            view.resize((608, 490), scale);
            Damage::Full
        }
        _ => unreachable!(),
    }
}
