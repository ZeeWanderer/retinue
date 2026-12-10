use super::{Bounds, Command, PaintKey, analysis::Analysis, paint::Pixels};
use crate::resources::ResourceId;
use std::{
    collections::HashMap,
    sync::{Arc, Weak},
};

mod hash;

#[derive(Clone, Copy, Debug, Hash, PartialEq, Eq, PartialOrd, Ord)]
pub struct ProgramId(ResourceId);

#[derive(Clone)]
pub struct PaintProgram {
    key: PaintKey,
    data: Arc<Program>,
}

struct Program {
    id: ProgramId,
    fingerprint: u64,
    size: (f32, f32),
    scale: f32,
    commands: Arc<Vec<Command>>,
    analysis: Analysis,
    logical_bounds: Bounds,
}

#[derive(Default)]
pub struct ProgramStore {
    entries: HashMap<u64, Vec<Weak<Program>>>,
    prune_at: usize,
    pub compiled: u64,
    pub reused: u64,
}

impl ProgramStore {
    pub fn record(
        &mut self,
        key: impl Into<PaintKey>,
        size: (f32, f32),
        scale: f32,
        commands: Arc<Vec<Command>>,
    ) -> Result<PaintProgram, &'static str> {
        if !scale.is_finite() || scale <= 0.0 {
            return Err("paint scale must be positive and finite");
        }
        if !size.0.is_finite() || !size.1.is_finite() || size.0 < 0.0 || size.1 < 0.0 {
            return Err("paint size must be finite and nonnegative");
        }
        Ok(self.compile(key.into(), size, scale, commands))
    }

    /// Compile validated geometry; `record` also validates arbitrary input dimensions.
    pub fn compile(
        &mut self,
        key: PaintKey,
        size: (f32, f32),
        scale: f32,
        commands: Arc<Vec<Command>>,
    ) -> PaintProgram {
        if self.entries.len() >= self.prune_at.max(64) {
            self.entries.retain(|_, versions| {
                versions.retain(|p| p.strong_count() != 0);
                !versions.is_empty()
            });
            self.prune_at = self.entries.len().saturating_mul(2).max(64);
        }
        let hash = hash::fingerprint(&commands, size, scale);
        let versions = self.entries.entry(hash).or_default();
        versions.retain(|p| p.strong_count() != 0);
        for data in versions.iter().filter_map(Weak::upgrade) {
            if data.size == size
                && data.scale == scale
                && (Arc::ptr_eq(&data.commands, &commands) || data.commands == commands)
            {
                self.reused += 1;
                return PaintProgram { key, data };
            }
        }
        let analysis = Analysis::new(&commands, scale);
        let logical_bounds = commands
            .iter()
            .map(Command::bounds)
            .reduce(Bounds::union)
            .unwrap_or_default();
        let data = Arc::new(Program {
            id: ProgramId(ResourceId::next()),
            fingerprint: hash,
            size,
            scale,
            commands,
            analysis,
            logical_bounds,
        });
        self.entries
            .entry(hash)
            .or_default()
            .push(Arc::downgrade(&data));
        self.compiled += 1;
        PaintProgram { key, data }
    }
}

impl PaintProgram {
    /// Commands use local logical coordinates. Change the key's revision when
    /// a retained frontend's content changes. Immutable resource versions are
    /// captured by the program, never inferred from allocator addresses.
    pub fn new(
        key: impl Into<PaintKey>,
        size: (f32, f32),
        scale: f32,
        commands: Arc<Vec<Command>>,
    ) -> Result<Self, &'static str> {
        ProgramStore::default().record(key, size, scale, commands)
    }

    pub fn key(&self) -> PaintKey {
        self.key
    }
    pub fn id(&self) -> ProgramId {
        self.data.id
    }
    pub(super) fn fingerprint(&self) -> u64 {
        self.data.fingerprint
    }
    pub(super) fn source_eq(&self, other: &Self) -> bool {
        self.id() == other.id()
            || (self.data.fingerprint == other.data.fingerprint
                && self.data.size == other.data.size
                && self.scale() == other.scale()
                && self.commands() == other.commands())
    }
    pub fn commands(&self) -> &Arc<Vec<Command>> {
        &self.data.commands
    }
    pub fn scale(&self) -> f32 {
        self.data.scale
    }
    pub fn size(&self) -> (f32, f32) {
        self.data.size
    }
    pub fn analysis(&self) -> &Analysis {
        &self.data.analysis
    }
    pub fn logical_bounds(&self) -> Bounds {
        self.data.logical_bounds
    }

    pub fn matches(&self, key: PaintKey, size: (f32, f32), scale: f32) -> bool {
        self.key == key && self.data.size == size && self.data.scale == scale
    }

    pub(super) fn signature(&self) -> (PaintKey, ProgramId) {
        (self.key, self.id())
    }
    pub fn bounds(&self) -> Pixels {
        self.data.analysis.effects.writes
    }
}

#[cfg(test)]
mod tests;
