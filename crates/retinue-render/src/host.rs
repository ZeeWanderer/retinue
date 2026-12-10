use crate::work::{Executor, Limits};
use std::{
    num::{NonZeroU32, NonZeroUsize},
    sync::Arc,
};

#[derive(Clone, Copy, Debug)]
pub struct HostPolicy {
    /// Includes the participant issuing the native commands.
    pub threads: u32,
    /// Maximum outstanding ordinary jobs; a frame is admitted as a graph.
    pub tasks: usize,
}

impl HostPolicy {
    pub const fn desktop() -> Self {
        Self {
            threads: 6,
            tasks: 17,
        }
    }
    pub const fn overlay() -> Self {
        Self {
            threads: 2,
            tasks: 5,
        }
    }
}

/// Shared layout, preparation and native execution budget for one host.
/// Surface products belong to the surface, not to the executor.
#[derive(Clone)]
pub struct RenderHost {
    executor: Arc<Executor>,
    participants: NonZeroU32,
}

impl RenderHost {
    pub fn new(policy: HostPolicy) -> Self {
        let participants = crate::painter::render_thread_budget(policy.threads);
        let executor = Arc::new(Executor::new(Limits {
            participants: NonZeroUsize::new(participants.get() as usize).unwrap(),
            tasks: policy.tasks.max(1),
        }));
        Self {
            executor,
            participants,
        }
    }

    pub fn executor(&self) -> Arc<Executor> {
        self.executor.clone()
    }

    pub fn task_threads(&self, preferred: NonZeroU32) -> NonZeroU32 {
        preferred.min(self.participants)
    }
}
