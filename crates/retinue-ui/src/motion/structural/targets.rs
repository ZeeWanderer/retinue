use super::*;
use crate::ir::{InstanceGraph, Result};
use rustc_hash::FxHashSet;

/// Geometry and clip ownership belong to one accepted generation. Sampling
/// presentation between publications must not rediscover names or ancestry.
#[derive(Default)]
pub(crate) struct Targets {
    revision: Option<(u64, u64, u64)>,
    pub geometry: Vec<Geometry>,
    pub names: Map<Key, Key>,
    /// Scene geometry index to its presentation slot for live input routing.
    pub slots: Vec<usize>,
    pub(super) clips: Map<Key, (bool, bool)>,
    topology: Option<u64>,
    /// Scene root -> innermost replacement, and nested replacement -> outer slot.
    origins: Map<Key, Key>,
}
// Insert the virtual parent before its first root and union multi-root branches
// before motion samples the targets. It contributes no clip, paint or hit region.
fn place_origin(
    key: Key,
    origins: &Map<Key, Key>,
    indices: &mut Map<Key, usize>,
    geometry: &mut Vec<Geometry>,
    parent: Option<Key>,
    g: &Geometry,
) -> Option<Key> {
    let Some(&slot) = origins.get(&key) else {
        return parent;
    };
    let outer = place_origin(slot, origins, indices, geometry, parent, g);
    if let Some(&i) = indices.get(&slot) {
        geometry[i].layout = geometry[i].layout.union(g.layout);
    } else {
        indices.insert(slot, geometry.len());
        geometry.push(Geometry {
            key: slot,
            parent: outer,
            interactive: false,
            window_action: None,
            hit: Default::default(),
            paint: Default::default(),
            role: Default::default(),
            layout: g.layout,
            clip: g.clip,
        });
    }
    Some(slot)
}
impl Targets {
    pub fn refresh(&mut self, graph: &InstanceGraph, authored_ink: bool) -> Result<bool> {
        let rev = graph.presentation_revision();
        if self.revision == Some(rev) {
            return Ok(false);
        }
        self.revision = None;
        self.geometry.clear();
        self.names.clear();
        self.slots.clear();
        self.clips.clear();
        let mut unique = FxHashSet::default();
        let mut ancestor = Map::default();
        if self.topology != Some(graph.published_topology()) {
            graph.replacement_origins(&mut self.origins)?;
            self.topology = Some(graph.published_topology());
        }
        let mut indices = Map::default();
        let consumers = if authored_ink {
            graph.presentation_consumers()
        } else {
            Default::default()
        };
        for g in graph.scene().geometry() {
            let axes = graph.scene().clip_axes(g.key);
            let name = graph.authored_key(g.key);
            let parent = g.parent.and_then(|k| ancestor.get(&k).copied().flatten());
            let parent = place_origin(
                g.key,
                &self.origins,
                &mut indices,
                &mut self.geometry,
                parent,
                g,
            );
            if g.parent.is_some()
                && name.is_none()
                && axes == (false, false)
                && !consumers.contains(&g.key)
            {
                ancestor.insert(g.key, parent);
                if authored_ink {
                    self.slots.push(usize::MAX);
                }
                continue;
            }
            let key = name.unwrap_or(g.key);
            if !unique.insert(key) {
                return Err("structural presentation needs unique names");
            }
            self.names.insert(g.key, key);
            ancestor.insert(g.key, Some(key));
            if axes != (false, false) {
                self.clips.insert(key, axes);
            }
            if authored_ink {
                self.slots.push(self.geometry.len());
            }
            self.geometry.push(Geometry { key, parent, ..*g });
        }
        if indices.keys().any(|key| unique.contains(key)) {
            return Err("authored name collides with replacement slot");
        }
        self.revision = Some(rev);
        Ok(true)
    }
}
