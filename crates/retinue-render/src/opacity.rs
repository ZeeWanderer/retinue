use crate::PaintProgram;
use std::sync::Arc;

/// Retained during a transition, not an entry in the opportunistic raster cache.
pub struct OpacityGroup {
    pub(crate) program: PaintProgram,
}

impl OpacityGroup {
    pub fn program(&self) -> &PaintProgram {
        &self.program
    }
    pub fn new(program: PaintProgram) -> Result<Arc<Self>, &'static str> {
        if program.analysis().effects.barrier {
            return Err("cannot isolate external ink");
        }
        let b = program.bounds();
        if b.x == i32::MIN || b.y == i32::MIN {
            return Err("group origin exceeds local paint coordinates");
        }
        Ok(Arc::new(Self { program }))
    }
}
