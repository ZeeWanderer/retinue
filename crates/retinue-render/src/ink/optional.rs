//! Owner-pumped, bounded work for products whose absence never blocks issue.
use crate::work::{Executor, Graph, Submission};
use std::{
    num::NonZeroUsize,
    sync::mpsc::{self, Receiver, SyncSender, TryRecvError},
};

pub(crate) trait Opportunity: Send + 'static {
    fn produce(self);
}

pub(crate) struct Queue<T> {
    pending: Receiver<T>,
    flight: Option<Submission>,
}
pub(crate) fn queue<T>(pending: usize) -> (SyncSender<T>, Queue<T>) {
    let (tx, rx) = mpsc::sync_channel(pending);
    (
        tx,
        Queue {
            pending: rx,
            flight: None,
        },
    )
}
impl<T: Opportunity> Queue<T> {
    pub(crate) fn finish_admitted(&mut self) {
        if let Some(flight) = self.flight.take() {
            flight.wait().expect("optional task completion");
        }
    }
    /// A single optional lane. Bound the work between admission points and
    /// never drain a queue that producers may be refilling concurrently.
    pub(crate) fn pump(&mut self, pool: &Executor, foreground_nodes: NonZeroUsize) -> bool {
        if self
            .flight
            .as_ref()
            .is_some_and(|s| matches!(s.try_complete(), Err(TryRecvError::Empty)))
        {
            return false;
        }
        self.flight = None;
        let Ok(first) = self.pending.try_recv() else {
            return false;
        };
        let rest: [Option<T>; 3] = std::array::from_fn(|_| self.pending.try_recv().ok());
        let mut graph = Graph::default();
        graph.add(&[], NonZeroUsize::MIN, move |cancel| {
            for offer in std::iter::once(first).chain(rest.into_iter().flatten()) {
                if cancel.is_cancelled() {
                    break;
                }
                offer.produce();
            }
            Ok(())
        });
        self.flight = pool.submit_spare(graph, foreground_nodes).ok();
        self.flight.is_some()
    }
}
impl<T> Drop for Queue<T> {
    fn drop(&mut self) {
        if let Some(s) = &self.flight {
            s.cancel();
        }
    }
}
