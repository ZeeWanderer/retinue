//! Retain one already-required isolation result. Identity and local crop
//! determine reuse; entering, exiting and live groups use the same rule.
use super::products::Request;
use super::{CanvasInk, RasterImage, Rect, Section, Sections, bytes_for};
use std::sync::{Arc, Mutex, Weak};

#[derive(Clone)]
struct Source {
    ink: Weak<CanvasInk>,
    crop: (i64, i64, u32, u32),
}
impl Source {
    fn matches(&self, s: &Section, b: Rect) -> bool {
        self.ink.as_ptr() == Arc::as_ptr(&s.ink) && self.crop == s.local_crop(b)
    }
}
type Slot = Mutex<Option<Arc<RasterImage>>>;
#[derive(Clone)]
pub(super) enum Choice {
    Ready(Arc<RasterImage>),
    Offer(Weak<Slot>),
}
#[derive(Default, Clone)]
pub struct Selection(Option<(Source, Choice)>);
impl Selection {
    pub(super) fn for_section(&self, s: &Section, b: Rect) -> Option<&Choice> {
        self.0
            .as_ref()
            .and_then(|(k, c)| k.matches(s, b).then_some(c))
    }
}
impl super::products::Products for &Selection {
    type Offer = Weak<Slot>;
    fn request(&mut self, s: &Section, b: Rect) -> Request<Self::Offer> {
        match self.for_section(s, b) {
            Some(Choice::Ready(image)) => Request::Ready(image.clone()),
            Some(Choice::Offer(offer)) => Request::Produce(Some(offer.clone())),
            None => Request::Produce(None),
        }
    }
    fn publish(&mut self, offer: Self::Offer, image: &Arc<RasterImage>) {
        if let Some(slot) = offer.upgrade()
            && let Ok(mut ready) = slot.try_lock()
            && ready.is_none()
        {
            *ready = Some(image.clone());
        }
    }
}
impl super::products::Products for Selection {
    type Offer = Weak<Slot>;
    fn request(&mut self, s: &Section, b: Rect) -> Request<Self::Offer> {
        (&*self).request(s, b)
    }
    fn publish(&mut self, offer: Self::Offer, image: &Arc<RasterImage>) {
        (&*self).publish(offer, image);
    }
}
struct Pending {
    source: Source,
    cell: Arc<Slot>,
}
pub struct Advice {
    budget: u64,
    slot: Option<Pending>,
}
impl Advice {
    pub fn new(bytes: u64) -> Self {
        Self {
            budget: bytes,
            slot: None,
        }
    }
    pub fn set_budget(&mut self, bytes: u64) {
        self.budget = bytes;
        if self
            .slot
            .as_ref()
            .is_some_and(|p| bytes_for(p.source.crop.2, p.source.crop.3) > bytes)
        {
            self.slot = None;
        }
    }
    /// Sample readiness once, before issue. An unfinished, obsolete or evicted
    /// offer always leaves the direct path available. Held selections pin only
    /// the resource used by that issue, never the accepted input snapshot.
    pub fn choose(&mut self, scene: &Sections) -> Selection {
        let Some((s, b, _)) = scene
            .physical
            .get_or_init(|| super::issue::Declaration::new(scene))
            .sources
            .iter()
            .filter_map(|p| {
                let (s, b) = p.leaf()?;
                let bytes = bytes_for(b.width, b.height);
                (bytes != 0 && bytes <= self.budget).then_some((s, b, bytes))
            })
            .max_by_key(|(_, _, bytes)| *bytes)
        else {
            self.slot = None;
            return Selection::default();
        };
        if !self.slot.as_ref().is_some_and(|p| p.source.matches(s, b)) {
            self.slot = Some(Pending {
                source: Source {
                    ink: Arc::downgrade(&s.ink),
                    crop: s.local_crop(b),
                },
                cell: Arc::default(),
            });
        }
        let slot = self.slot.as_mut().unwrap();
        let ready = slot.cell.try_lock().ok().and_then(|cell| cell.clone());
        let choice = ready.map_or_else(|| Choice::Offer(Arc::downgrade(&slot.cell)), Choice::Ready);
        Selection(Some((slot.source.clone(), choice)))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_render::{Bounds, Color, Command, Key};

    #[test]
    fn a_translated_live_group_can_reuse_its_pixels_while_opacity_changes() {
        use crate::sections::{LocalSection, SectionSource};
        struct Badge(i32, u8);
        impl SectionSource for Badge {
            fn visit_sections(&self, mut visit: impl FnMut(LocalSection<'_>)) {
                visit(LocalSection {
                    key: Key::new("badge", 0),
                    origin: (self.0, 2),
                    clip: Rect {
                        width: 20,
                        height: 10,
                        ..Rect::default()
                    },
                    opacity: self.1,
                    ink: Some(&[Command::Fill {
                        bounds: Bounds::new(0., 0., 4., 4.),
                        radius: 0.,
                        color: Color::rgba(12, 34, 56, 255),
                    }]),
                });
            }
        }
        let mut fonts = Default::default();
        let first = Sections::resolve(Badge(2, 80), None, &mut fonts);
        let second = Sections::resolve(Badge(6, 140), Some(&first), &mut fonts);
        let opaque = Sections::resolve(Badge(6, 255), Some(&second), &mut fonts);
        assert_eq!(second.isolates, [0]);
        assert!(opaque.isolates.is_empty());
        assert!(Arc::ptr_eq(&first.layers[0].ink, &second.layers[0].ink));
        let mut advice = Advice::new(64);
        let area = |s: &Section| s.ink.bounds().visible(s.origin, s.clip);
        let offer = advice.choose(&first);
        let Some(Choice::Offer(slot)) = offer.for_section(&first.layers[0], area(&first.layers[0]))
        else {
            panic!("expected required isolation")
        };
        *slot.upgrade().unwrap().lock().unwrap() =
            Some(Arc::new(RasterImage::from_bgra(vec![0; 64], 4, 4).unwrap()));
        assert!(matches!(
            advice
                .choose(&second)
                .for_section(&second.layers[0], area(&second.layers[0])),
            Some(Choice::Ready(_))
        ));
    }

    #[test]
    fn busy_or_replaced_slot_cannot_hold_up_issue_or_receive_a_late_raster() {
        let fill = Command::Fill {
            bounds: Bounds::new(0., 0., 4., 4.),
            radius: 0.,
            color: Color::rgba(20, 30, 40, 255),
        };
        let bounds = Rect {
            x: 0,
            y: 0,
            width: 4,
            height: 4,
        };
        let mut scene = Sections {
            layers: vec![Section {
                key: Key::new("exit", 0),
                ink: Arc::new(CanvasInk::prepare(&[fill], 1., &mut Default::default())),
                origin: (0, 0),
                clip: bounds,
                opacity: 128,
            }],
            isolates: vec![0],
            ..Default::default()
        };
        let mut advice = Advice::new(64);
        let first = advice.choose(&scene);
        let Some(Choice::Offer(offer)) = first.for_section(&scene.layers[0], bounds) else {
            panic!("first issue must draw")
        };
        let cell = offer.upgrade().unwrap();
        let mut producer = cell.lock().unwrap();
        let busy = advice.choose(&scene);
        *producer = Some(Arc::new(RasterImage::from_bgra(vec![0; 64], 4, 4).unwrap()));
        drop(producer);
        assert!(matches!(
            busy.for_section(&scene.layers[0], bounds),
            Some(Choice::Offer(_))
        ));
        let ready = advice.choose(&scene);
        assert!(matches!(
            ready.for_section(&scene.layers[0], bounds),
            Some(Choice::Ready(_))
        ));
        let mut fonts = Default::default();
        let input = |red| Command::Fill {
            bounds: Bounds::new(0., 0., 4., 4.),
            radius: 0.,
            color: Color::rgba(red, 30, 40, 255),
        };
        scene.layers[0].ink =
            CanvasInk::resolve(Some(&scene.layers[0].ink), &[input(20)], 1., &mut fonts);
        assert!(matches!(
            ready.for_section(&scene.layers[0], bounds),
            Some(Choice::Ready(_))
        ));
        let original = scene.layers[0].ink.clone();
        scene.layers[0].ink = CanvasInk::resolve(Some(&original), &[input(21)], 1., &mut fonts);
        assert!(
            ready.for_section(&scene.layers[0], bounds).is_none(),
            "same crop, changed source"
        );
        scene.layers[0].ink = original;
        drop(cell);
        scene.layers[0].clip.width = 3;
        scene.physical.take();
        let crop = scene.layers[0].clip;
        assert!(ready.for_section(&scene.layers[0], crop).is_none());
        advice.choose(&scene);
        assert!(offer.upgrade().is_none());
    }
}
