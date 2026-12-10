use super::Key;
use std::{collections::HashSet, ops::Range};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum CacheHint {
    #[default]
    Dynamic,
    Stable,
    Conditional,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum CollectionMotion {
    #[default]
    Steady,
    Translating,
    Reordering,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CollectionRow {
    pub key: Key,
    /// Indices in the frame, not relative to the group.
    pub instances: Range<usize>,
}

/// Advisory structure in resolved pixel coordinates, independent of the layout engine.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct CollectionContext {
    /// Screen position of content (0, 0), after scaling and pixel snapping.
    pub origin: (i32, i32),
    pub rows: Vec<CollectionRow>,
    pub motion: CollectionMotion,
}

impl CollectionContext {
    pub(super) fn validate(&self, range: &Range<usize>) -> Result<(), &'static str> {
        if self.rows.is_empty() {
            return Ok(());
        }
        let mut keys = HashSet::new();
        let mut start = range.start;
        for row in &self.rows {
            if !keys.insert(row.key) {
                return Err("duplicate collection row");
            }
            if row.instances.start != start
                || row.instances.is_empty()
                || row.instances.end > range.end
            {
                return Err("collection rows must partition their instance range");
            }
            start = row.instances.end;
        }
        if start != range.end {
            return Err("collection rows must partition their instance range");
        }
        Ok(())
    }
}
