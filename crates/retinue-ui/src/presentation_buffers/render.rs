use super::{
    Lease,
    mapped::{MappedIssue, Receipt},
};
use retinue_render::{
    RenderHost, Wake,
    damage::Region,
    work::{Graph, OwnedOutput},
};
#[cfg(feature = "benchmark")]
use std::time::Instant;
use std::{
    num::{NonZeroU32, NonZeroUsize},
    sync::{Arc, mpsc},
};

pub struct Rendered {
    pub lease: Lease,
    pub submission: Receipt,
    #[cfg(feature = "benchmark")]
    pub finished: Instant,
}

/// Owns the graph through its native fence. Drop joins before a mapping or
/// hot-reloadable code can leave the process.
pub struct RenderJob {
    submission: retinue_render::work::Submission,
    result: OwnedOutput<Rendered>,
    finished: bool,
}
impl RenderJob {
    pub(super) fn submit_sections(
        host: &RenderHost,
        threads: NonZeroU32,
        mut lease: Lease,
        work: MappedIssue,
        size: (u32, u32),
        repair: &Region,
        scene: &Arc<retinue_frame::sections::Sections>,
        products: &retinue_frame::sections::SurfaceProducts,
        background: [u8; 4],
        wake: Wake,
    ) -> Result<Self, String> {
        let executor = host.executor();
        let threads = host.task_threads(threads);
        let width = NonZeroUsize::new(threads.get() as usize).unwrap();
        let mut graph = Graph::default();
        let result = scene.encode_surface(
            &mut graph,
            size,
            Some(repair),
            products,
            width,
            move |team, ink| {
                let pixels = lease.pixels().ok_or_else(|| {
                    retinue_render::work::Failure::Failed("leased target unavailable".into())
                })?;
                let submission = work
                    .paint(pixels, team, |p, _| {
                        if let Some(ink) = ink {
                            ink.paint_on(p, background)
                        }
                        Ok(())
                    })
                    .map_err(|e| retinue_render::work::Failure::Failed(e.into()))?;
                Ok(Rendered {
                    lease,
                    submission,
                    #[cfg(feature = "benchmark")]
                    finished: Instant::now(),
                })
            },
        );
        let notify = wake.clone();
        let submission = executor
            .submit_frame(graph, move || notify())
            .map_err(|e| format!("frame graph admission: {e:?}"))?;
        Ok(Self {
            submission,
            result,
            finished: false,
        })
    }

    pub fn poll(&mut self) -> Option<Result<Rendered, String>> {
        if self.finished {
            return None;
        }
        match self.submission.try_complete() {
            Err(mpsc::TryRecvError::Empty) => return None,
            Err(mpsc::TryRecvError::Disconnected) => {
                self.finished = true;
                return Some(Err("native executor disconnected".into()));
            }
            Ok(_) => self.finished = true,
        }
        Some(match self.result.take() {
            Some(Ok(frame)) => Ok(frame),
            Some(Err(error)) => Err(format!("native render: {error:?}")),
            None => Err("native completion preceded its result".into()),
        })
    }
}
impl Drop for RenderJob {
    fn drop(&mut self) {
        if !self.finished {
            self.submission.cancel();
            let _ = self.submission.wait();
        }
    }
}
