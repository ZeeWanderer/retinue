//! One writer accepts submissions. Issuers own their target mapping; neither
//! preparing an epoch nor finishing native drawing changes active input.
use std::sync::atomic::{AtomicU64, Ordering};

pub mod mapped;
pub mod offscreen;
pub mod repair;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Stamp {
    generation: u64,
    serial: u64,
}

#[derive(Clone)]
pub struct Frame<S> {
    stamp: Stamp,
    scene: S,
}

impl<S> Frame<S> {
    pub fn scene(&self) -> &S {
        &self.scene
    }
    pub fn stamp(&self) -> Stamp {
        self.stamp
    }
}

pub struct Surface<S> {
    generation: u64,
    serial: u64,
    accepted: Option<Frame<S>>,
}

impl<S> Default for Surface<S> {
    fn default() -> Self {
        // Unique across windows, and across teardown/resize with jobs in flight.
        // No atomic operations are needed to prepare or submit a frame.
        static NEXT: AtomicU64 = AtomicU64::new(1);
        let generation = NEXT
            .try_update(Ordering::Relaxed, Ordering::Relaxed, |g| g.checked_add(1))
            .expect("exhausted surface generations");
        Self {
            generation,
            serial: 0,
            accepted: None,
        }
    }
}

impl<S> Surface<S> {
    pub fn reset(&mut self) {
        *self = Self::default();
    }

    pub fn frame(&mut self, scene: S) -> Frame<S> {
        self.serial = self.serial.checked_add(1).expect("exhausted frame serials");
        Frame {
            stamp: Stamp {
                generation: self.generation,
                serial: self.serial,
            },
            scene,
        }
    }

    /// Wrap each new backing allocation once. Replacing the allocation means
    /// creating a new target, not reusing the provenance of its old contents.
    pub fn target<B>(&self, backing: B) -> Target<B> {
        Target {
            generation: self.generation,
            known: None,
            backing,
        }
    }

    pub fn accepted(&self) -> Option<&Frame<S>> {
        self.accepted.as_ref()
    }

    /// The callback means the host accepted the buffer, NOT that it reached
    /// scanout. Both the known pixels and the input snapshot advance together.
    pub fn submit<B, E>(
        &mut self,
        drawn: Drawn<S, B>,
        present: impl FnOnce(&mut B, &S) -> Result<(), E>,
    ) -> (Target<B>, Result<(), Rejection<E>>) {
        let Drawn { frame, mut target } = drawn;
        let stamp = frame.stamp;
        let result = self.accept(frame, |scene| present(&mut target.backing, scene));
        if result.is_ok() {
            target.known = Some(stamp);
        }
        (target, result)
    }

    fn accept<E>(
        &mut self,
        frame: Frame<S>,
        host: impl FnOnce(&S) -> Result<(), E>,
    ) -> Result<(), Rejection<E>> {
        if frame.stamp.generation != self.generation
            || self
                .accepted
                .as_ref()
                .is_some_and(|f| f.stamp.serial > frame.stamp.serial)
        {
            return Err(Rejection::Obsolete);
        }
        host(&frame.scene).map_err(Rejection::Host)?;
        self.accepted = Some(frame);
        Ok(())
    }
}

pub struct Target<B> {
    generation: u64,
    known: Option<Stamp>,
    backing: B,
}

pub struct Drawn<S, B> {
    frame: Frame<S>,
    target: Target<B>,
}

#[derive(Debug, PartialEq, Eq)]
pub enum Rejection<E> {
    Obsolete,
    Host(E),
}

impl<B> Target<B> {
    pub fn readable(&self) -> Option<(Stamp, &B)> {
        self.known.map(|s| (s, &self.backing))
    }
    pub fn known(&self) -> Option<Stamp> {
        self.known
    }
    /// All native work must be joined before the write callback returns. Caller
    /// may move this operation, including the owned mapping, to a bounded job.
    pub fn draw<S, E>(
        mut self,
        frame: Frame<S>,
        write: impl FnOnce(&S, Option<Stamp>, &mut B) -> Result<(), E>,
    ) -> Result<Drawn<S, B>, (Self, Rejection<E>)> {
        if self.generation != frame.stamp.generation {
            return Err((self, Rejection::Obsolete));
        }
        let previous = self.known.take();
        match write(&frame.scene, previous, &mut self.backing) {
            Ok(()) => Ok(Drawn {
                frame,
                target: self,
            }),
            Err(e) => Err((self, Rejection::Host(e))),
        }
    }
}

impl<S, B> Drawn<S, B> {
    pub fn discard(self) -> Target<B> {
        self.target
    }
}

#[cfg(test)]
mod tests;
