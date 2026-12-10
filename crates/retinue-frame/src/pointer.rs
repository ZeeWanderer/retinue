//! Primary-button release activation. Geometry belongs to the accepted frame;
//! this owner retains only the key that actually received the press.
pub struct Press<K>(Option<K>);
impl<K> Default for Press<K> {
    fn default() -> Self {
        Self(None)
    }
}
impl<K: Copy + Eq> Press<K> {
    pub fn captured(&self) -> Option<K> {
        self.0
    }
    pub fn down(&mut self, hit: Option<K>) {
        self.0 = hit;
    }
    pub fn up(&mut self, hit: Option<K>) -> Option<K> {
        self.0.take().filter(|k| Some(*k) == hit)
    }
    pub fn cancel(&mut self) {
        self.0 = None;
    }
    pub fn retain(&mut self, eligible: impl FnOnce(K) -> bool) {
        self.0 = self.0.filter(|&k| eligible(k));
    }
}
