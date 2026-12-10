//! A version is the immutable local product itself. Only compare identities
//! while both epochs are leased. Coverage includes clipping and all affected ink.
use retinue_render::{
    Rect,
    damage::{Damage, Region},
};

pub struct Placed<'a, T> {
    pub product: &'a T,
    pub origin: (i32, i32),
    pub coverage: Rect,
    pub opacity: u8,
}
impl<T> Placed<'_, T> {
    pub fn unchanged(&self, next: &Self) -> bool {
        std::ptr::eq(self.product, next.product)
            && self.origin == next.origin
            && self.coverage == next.coverage
            && self.opacity == next.opacity
    }
}

#[derive(Default)]
pub struct Changes(Vec<Rect>);
impl Changes {
    pub fn include(&mut self, rect: Rect) {
        if !rect.is_empty() {
            self.0.push(rect);
        }
    }
    /// Match in painter order. Admission/reorder can conservatively damage
    /// several slots; identity alone is not proof that stacking is unchanged.
    pub fn ordered<'a, T: 'a>(
        &mut self,
        old: impl IntoIterator<Item = Placed<'a, T>>,
        new: impl IntoIterator<Item = Placed<'a, T>>,
    ) {
        let mut old = old.into_iter();
        let mut new = new.into_iter();
        loop {
            match (old.next(), new.next()) {
                (None, None) => break,
                (Some(a), Some(b)) if a.unchanged(&b) => (),
                (a, b) => {
                    for p in a.into_iter().chain(b) {
                        if p.opacity != 0 {
                            self.include(p.coverage);
                        }
                    }
                }
            }
        }
    }
    pub fn finish(self) -> Damage {
        Damage::region(Region::new(self.0))
    }
}
