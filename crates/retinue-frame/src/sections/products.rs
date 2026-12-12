//! Reuse by producer version, not by consumer or placement. A miss runs the
//! required producer. Only its successfully finished product can be retained.
use super::{CanvasInk, RasterImage, Rect, Section, bytes_for};
use lru::LruCache;
use std::{
    num::NonZeroUsize,
    sync::{Arc, Weak},
};

pub(super) enum Request<T> {
    Ready(Arc<RasterImage>),
    Produce(Option<T>),
}
pub(super) trait Products {
    type Offer;
    fn surface(&self) -> Option<&SurfaceProducts> {
        None
    }
    fn request(&mut self, s: &Section, b: Rect) -> Request<Self::Offer>;
    fn publish(&mut self, offer: Self::Offer, ready: &Arc<RasterImage>);
}

type Key = (usize, (i64, i64, u32, u32));
pub(super) struct Offer {
    version: Weak<CanvasInk>,
    key: Key,
    bytes: u64,
}
struct Resident {
    // Keep the address unique without owning the source or its dependencies.
    _version: Weak<CanvasInk>,
    image: Arc<RasterImage>,
    bytes: u64,
}
pub struct IsolationProducts {
    entries: LruCache<Key, Resident>,
    limit: u64,
    bytes: u64,
    evictions: usize,
    denied: usize,
}

/// Surface-scoped, optional retention of images already required for painting.
/// Lookup and publication may miss under contention; neither is a prerequisite
/// for the frame. A selected image is leased by the graph, not by this index.
#[derive(Clone)]
pub struct SurfaceProducts(Arc<Bank>);
struct Bank {
    bytes: u64,
    optional_limit: u64,
    entries: NonZeroUsize,
    retained: std::sync::atomic::AtomicU64,
    index: std::sync::Mutex<Option<IsolationProducts>>,
    equivalents: super::equivalents::Equivalents,
}
impl Default for SurfaceProducts {
    fn default() -> Self {
        Self::new(1024 * 1024, NonZeroUsize::new(256).unwrap())
    }
}
impl SurfaceProducts {
    #[cfg(feature = "product-census")]
    pub fn census(&self) -> [u64; 5] {
        self.0.equivalents.census()
    }
    /// Includes pending production and native readers after index eviction.
    pub fn optional_pixel_bytes(&self) -> u64 {
        self.0.equivalents.charged_bytes()
    }
    /// Bytes held by the isolation index plus optional pixels charged to producers and readers.
    /// A retained image and its readers are counted once, not once per consuming view.
    pub fn pixel_budget(&self) -> (u64, u64) {
        (
            self.0
                .retained
                .load(std::sync::atomic::Ordering::Relaxed)
                .saturating_add(self.optional_pixel_bytes()),
            self.0.bytes.saturating_add(self.0.optional_limit),
        )
    }
    pub fn new(bytes: u64, entries: NonZeroUsize) -> Self {
        Self::with_equivalents(
            bytes,
            entries,
            bytes,
            super::equivalents::Equivalents::new(bytes, entries),
        )
    }
    /// The foreground desktop has a larger working set than an in-game overlay.
    /// This is a ceiling on produced pixels, not a preallocation.
    pub fn desktop() -> Self {
        let optional = 16 * 1024 * 1024;
        Self::with_equivalents(
            1024 * 1024,
            256.try_into().unwrap(),
            optional,
            super::equivalents::Equivalents::with_batch(optional, 1024.try_into().unwrap(), 4),
        )
    }
    fn with_equivalents(
        bytes: u64,
        entries: NonZeroUsize,
        optional_limit: u64,
        equivalents: super::equivalents::Equivalents,
    ) -> Self {
        Self(Arc::new(Bank {
            retained: Default::default(),
            bytes,
            entries,
            index: Default::default(),
            equivalents,
            optional_limit,
        }))
    }
    pub(super) fn equivalents(&self) -> &super::equivalents::Equivalents {
        &self.0.equivalents
    }
}
impl Products for SurfaceProducts {
    type Offer = Offer;
    fn surface(&self) -> Option<&SurfaceProducts> {
        Some(self)
    }
    fn request(&mut self, s: &Section, b: Rect) -> Request<Offer> {
        if bytes_for(b.width, b.height) > self.0.bytes {
            return Request::Produce(None);
        }
        self.0
            .index
            .try_lock()
            .map_or(Request::Produce(None), |mut bank| {
                bank.get_or_insert_with(|| IsolationProducts::new(self.0.bytes, self.0.entries))
                    .request(s, b)
            })
    }
    fn publish(&mut self, offer: Offer, image: &Arc<RasterImage>) {
        if let Ok(mut bank) = self.0.index.try_lock()
            && let Some(mut bank) = bank.as_mut()
        {
            bank.publish(offer, image);
            self.0
                .retained
                .store(bank.retained_bytes(), std::sync::atomic::Ordering::Relaxed);
        }
    }
}
impl IsolationProducts {
    pub fn new(bytes: u64, entries: NonZeroUsize) -> Self {
        Self {
            entries: LruCache::new(entries),
            limit: bytes,
            bytes: 0,
            evictions: 0,
            denied: 0,
        }
    }
    pub fn retained_bytes(&self) -> u64 {
        self.bytes
    }
    pub fn pressure(&self) -> (usize, usize) {
        (self.evictions, self.denied)
    }
    /// End-of-trace diagnostic, not a discovery pass on the frame path.
    pub fn resident_versions_and_variants(&self) -> (usize, usize) {
        let versions = self
            .entries
            .iter()
            .map(|(k, _)| k.0)
            .collect::<std::collections::HashSet<_>>()
            .len();
        (versions, self.entries.len())
    }
}
impl Products for &mut IsolationProducts {
    type Offer = Offer;
    fn request(&mut self, s: &Section, b: Rect) -> Request<Offer> {
        let bytes = bytes_for(b.width, b.height);
        if bytes > self.limit {
            self.denied += 1;
            return Request::Produce(None);
        }
        let key = (Arc::as_ptr(&s.ink) as usize, s.local_crop(b));
        if let Some(ready) = self.entries.get(&key) {
            return Request::Ready(ready.image.clone());
        }
        Request::Produce(Some(Offer {
            version: Arc::downgrade(&s.ink),
            key,
            bytes,
        }))
    }
    fn publish(&mut self, offer: Offer, image: &Arc<RasterImage>) {
        let Offer {
            version,
            key,
            bytes,
        } = offer;
        if version.strong_count() == 0 || self.entries.contains(&key) {
            return;
        }
        while self.bytes > self.limit - bytes {
            self.evictions += 1;
            self.bytes -= self
                .entries
                .pop_lru()
                .expect("resident bytes have an owner")
                .1
                .bytes;
        }
        if let Some((_, old)) = self.entries.push(
            key,
            Resident {
                _version: version,
                image: image.clone(),
                bytes,
            },
        ) {
            self.bytes -= old.bytes;
            self.evictions += 1;
        }
        self.bytes += bytes;
    }
}
