use super::Shell;
use crate::data::foundry::{Asset, Descriptor};
use retinue_render::thumbnails::{Key, Request, parse_digest};
use std::collections::HashSet;

#[derive(PartialEq)]
pub(super) struct Requests {
    pub assets: Vec<Asset>,
    pub images: Vec<Request>,
}

/// Only the grid has a cheap, exact demand key. The other pane can change
/// independently, so include its current requests in the comparison.
#[derive(Default)]
pub(super) struct Demand {
    last: Option<(super::foundry::DemandKey, Requests)>,
}

impl Demand {
    pub fn changed(&mut self, view: &Shell) -> Option<Requests> {
        let Some(key) = view.foundry.demand_key() else {
            self.last = None;
            return Some(requests(view));
        };
        let extra = Requests {
            assets: view.pages.assets(),
            images: view.pages.image_requests(),
        };
        if self
            .last
            .as_ref()
            .is_some_and(|(old, other)| *old == key && *other == extra)
        {
            return None;
        }
        let result = Requests {
            assets: combine_assets(view, extra.assets.iter().cloned()),
            images: combine_images(view, extra.images.iter().cloned()),
        };
        self.last = Some((key, extra));
        Some(result)
    }
}

pub(super) fn requests(view: &Shell) -> Requests {
    Requests {
        assets: assets(view),
        images: images(view),
    }
}

pub(super) fn assets(view: &Shell) -> Vec<Asset> {
    combine_assets(view, view.pages.assets())
}

fn combine_assets(view: &Shell, extra: impl IntoIterator<Item = Asset>) -> Vec<Asset> {
    let mut assets = view.foundry.desired_assets();
    assets.extend(extra);
    let mut seen = HashSet::new();
    assets.retain(|asset| seen.insert(asset.id.clone()));
    assets
}

pub(super) fn images(view: &Shell) -> Vec<Request> {
    combine_images(view, view.pages.image_requests())
}

fn combine_images(view: &Shell, extra: impl IntoIterator<Item = Request>) -> Vec<Request> {
    let mut images = view.foundry.image_requests();
    images.extend(extra);
    let mut seen = HashSet::new();
    images.retain(|image| seen.insert(image.key));
    images
}

#[derive(Default)]
pub(super) struct Publication {
    pub changed: bool,
    pub retry_submitted: bool,
}

pub(super) fn publish_descriptors(
    view: &mut Shell,
    mut descriptors: Vec<Descriptor>,
    submitted: &[Key],
) -> Publication {
    use crate::domain::media::DescriptorUpdate;
    let mut result = Publication::default();
    descriptors.retain(|d| {
        match view.pages.publish_descriptor(d) {
            DescriptorUpdate::Unchanged => return view.foundry.asset_errors.contains_key(&d.id),
            DescriptorUpdate::RetrySameDigest => {
                if let Some(digest) = parse_digest(&d.digest) {
                    result.retry_submitted |= submitted.iter().any(|key| key.digest == digest);
                }
            }
            DescriptorUpdate::Changed => (),
        }
        true
    });
    result.changed = !descriptors.is_empty();
    if result.changed {
        view.foundry.assets(descriptors);
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        data::{foundry, storage::Snapshot},
        presentation::shell::Page,
    };

    #[test]
    fn repeated_descriptor_delivery_does_not_restart_visible_thumbnails() {
        let mut shell = Shell::new(Some(Snapshot::fixture()), 1.0).unwrap();
        let mut d = Descriptor {
            id: "art".into(),
            path: "first.png".into(),
            digest: "ab".repeat(32),
        };
        let key = d.key(105).unwrap();
        let publish = |shell: &mut Shell, d: &Descriptor, submitted: &[Key]| {
            publish_descriptors(shell, vec![d.clone()], submitted)
        };
        let first = publish(&mut shell, &d, &[]);
        assert!(first.changed && !first.retry_submitted);
        let duplicate = publish(&mut shell, &d, &[key]);
        assert!(!duplicate.changed && !duplicate.retry_submitted);
        d.path = "relocated.png".into();
        let moved = publish(&mut shell, &d, &[key]);
        assert!(moved.changed && moved.retry_submitted);
        shell
            .pages
            .media
            .image_health(&[], &[(key, "missing".into())]);
        let retry = publish(&mut shell, &d, &[key]);
        assert!(retry.changed && retry.retry_submitted);
        let offscreen = publish(&mut shell, &d, &[]);
        assert!(offscreen.changed && !offscreen.retry_submitted);
        d.digest = "cd".repeat(32);
        let replaced = publish(&mut shell, &d, &[key]);
        assert!(replaced.changed && !replaced.retry_submitted);
    }

    #[test]
    fn demand_reuses_only_unchanged_visible_and_prefetch_membership() {
        let mut shell = Shell::new(Some(Snapshot::fixture()), 1.0).unwrap();
        shell.resize((1440, 900), 1.0).unwrap();
        shell.set_page(Page::Foundry);
        let mut fixture = foundry::fixture();
        for card in &mut fixture.items {
            card.asset = Some(Asset {
                id: card.id.clone(),
                ..Default::default()
            });
        }
        let mut demand = Demand::default();
        shell.foundry.update(fixture.clone());
        shell.prepare_paint();
        let first = demand.changed(&shell).unwrap();
        assert!(demand.changed(&shell).is_none());
        let mut d = Descriptor {
            id: first.assets[0].id.clone(),
            path: "first".into(),
            digest: "aa".repeat(32),
        };
        let key = d.key(105).unwrap();
        publish_descriptors(&mut shell, vec![d.clone()], &[]);
        assert!(
            demand
                .changed(&shell)
                .unwrap()
                .images
                .iter()
                .any(|r| r.key == key)
        );
        publish_descriptors(&mut shell, vec![d.clone()], &[key]);
        assert!(demand.changed(&shell).is_none());
        d.path = "other".into();
        assert!(publish_descriptors(&mut shell, vec![d], &[key]).retry_submitted);
        assert!(demand.changed(&shell).is_some());
        shell.foundry.jump(300.0);
        assert!(demand.changed(&shell).unwrap().assets != first.assets);
        assert!(demand.changed(&shell).is_none());
        fixture.items.swap(8, 9);
        shell.foundry.update(fixture);
        assert!(demand.changed(&shell).is_some());
        shell.foundry.resize((1440, 900), 1.2);
        assert!(demand.changed(&shell).is_some());
        shell.foundry.clear_images();
        assert!(demand.changed(&shell).is_some());
        shell.set_page(Page::Settings);
        assert!(demand.changed(&shell).is_some());
        shell.set_page(Page::Foundry);
        assert!(demand.changed(&shell).is_some());
    }

    #[test]
    fn requests_follow_visibility_scale_and_late_descriptors() {
        let mut shell = Shell::new(Some(Snapshot::fixture()), 1.0).unwrap();
        shell.resize((1440, 900), 1.0).unwrap();
        shell.set_page(Page::Foundry);
        let mut fixture = foundry::fixture();
        for card in &mut fixture.items {
            card.asset = Some(Asset {
                id: "shared-art".into(),
                ..Default::default()
            });
        }
        shell.foundry.update(fixture);
        shell.prepare_paint();
        assert_eq!(
            requests(&shell)
                .assets
                .iter()
                .filter(|a| a.id == "shared-art")
                .count(),
            1
        );
        let mut descriptor = foundry::Descriptor {
            id: "shared-art".into(),
            path: "not-read.png".into(),
            digest: "ab".repeat(32),
        };
        publish_descriptors(&mut shell, vec![descriptor.clone()], &[]);
        let page_asset = Asset {
            id: descriptor.id.clone(),
            ..Default::default()
        };
        assert_eq!(
            shell.pages.media.request(&page_asset, 105).unwrap().key,
            descriptor.key(105).unwrap()
        );
        let keys = |shell: &Shell| {
            requests(shell)
                .images
                .into_iter()
                .map(|r| r.key)
                .collect::<Vec<_>>()
        };
        let first = keys(&shell);
        assert!(first.contains(&descriptor.key(105).unwrap()));
        assert_eq!(first.iter().collect::<HashSet<_>>().len(), first.len());
        shell.foundry.resize((1000, 800), 1.2);
        assert!(keys(&shell).contains(&descriptor.key(126).unwrap()));
        descriptor.digest = "cd".repeat(32);
        publish_descriptors(&mut shell, vec![descriptor.clone()], &[]);
        assert_eq!(
            shell.pages.media.request(&page_asset, 126).unwrap().key,
            descriptor.key(126).unwrap()
        );
        assert!(keys(&shell).contains(&descriptor.key(126).unwrap()));
        shell.set_page(Page::Settings);
        assert!(!requests(&shell).assets.iter().any(|a| a.id == "shared-art"));
        shell.set_page(Page::Foundry);
        assert!(requests(&shell).assets.iter().any(|a| a.id == "shared-art"));
    }
}
