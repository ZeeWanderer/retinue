use crate::presentation_buffers::Pixels;
use retinue_frame::surface::{
    Rejection, Stamp,
    mapped::{Finished, Issue, Mapped},
    repair::output::OutputPlan,
};
use retinue_render::{
    damage::{Damage, Region},
    painter::Painter,
    work::Parallelism,
};

pub struct SurfaceInk(
    pub std::sync::Arc<retinue_frame::sections::Sections>,
    pub [u8; 4],
);
impl SurfaceInk {
    pub fn changes(before: Option<&Self>, new: &Self) -> Damage {
        match before {
            Some(Self(a, bg)) if *bg == new.1 => {
                if std::sync::Arc::ptr_eq(a, &new.0) {
                    Damage::None
                } else {
                    a.changes(&new.0)
                }
            }
            _ => Damage::Full,
        }
    }
}
pub struct Receipt {
    pub frame: Finished<SurfaceInk>,
    #[cfg(feature = "benchmark")]
    pub work: Work,
}

#[cfg(feature = "benchmark")]
#[derive(Default)]
pub struct Work {
    pub copied: u64,
    pub repaired: u64,
    pub planning: std::time::Duration,
    pub native_finish: std::time::Duration,
}
pub struct MappedIssue {
    #[cfg(feature = "benchmark")]
    planning: std::time::Duration,
    plan: OutputPlan<SurfaceInk, usize>,
    source: Option<(usize, Stamp)>,
}
impl MappedIssue {
    /// Encode from the scene and extent bound to the ticket; hosts cannot submit
    /// a different scene while publishing this ticket's damage or input.
    pub fn submit(
        owner: &Mapped<SurfaceInk>,
        plan: Issue<SurfaceInk>,
        mut lease: super::Lease,
        host: &retinue_render::RenderHost,
        threads: std::num::NonZeroU32,
        products: &retinue_frame::sections::SurfaceProducts,
        wake: retinue_render::Wake,
    ) -> Result<super::render::RenderJob, String> {
        let work = Self::bind(owner, plan, &mut lease);
        let scene = work.plan.scene().0.clone();
        let bg = work.plan.scene().1;
        let size = work.plan.size();
        let repair = work.plan.repair().clone();
        super::render::RenderJob::submit_sections(
            host, threads, lease, work, size, &repair, &scene, products, bg, wake,
        )
    }
    fn bind(owner: &Mapped<SurfaceInk>, plan: Issue<SurfaceInk>, lease: &mut super::Lease) -> Self {
        #[cfg(feature = "benchmark")]
        let started = std::time::Instant::now();
        let source = lease
            .source_index()
            .and_then(|slot| Some((slot, owner.slot_stamp(slot)?)));
        let offer = source.and_then(|(_, stamp)| {
            owner.offer(&plan, stamp, |a, b| a.0.translated(&b.0, a.1, b.1))
        });
        let plan = plan.plan_output(source.map(|(_, stamp)| stamp), offer.as_ref());
        if !plan.reads_source() {
            lease.release_source();
        }
        Self {
            #[cfg(feature = "benchmark")]
            planning: started.elapsed(),
            plan,
            source,
        }
    }
}
impl MappedIssue {
    pub(super) fn paint<'a>(
        self,
        pixels: Pixels<'a>,
        team: &'a mut Parallelism,
        draw: impl FnOnce(&mut Painter<'a>, &Region) -> Result<(), String>,
    ) -> Result<Receipt, String> {
        let source = self
            .source
            .zip(pixels.source)
            .filter(|((slot, _), (bound, _))| slot == bound)
            .map(|((_, stamp), (_, bytes))| (stamp, bytes));
        #[cfg(feature = "benchmark")]
        let mut work = Work {
            planning: self.planning,
            ..Default::default()
        };
        let (w, h) = self.plan.size();
        let frame = self
            .plan
            .issue(source, |_, output, _| {
                #[cfg(feature = "benchmark")]
                {
                    work.copied = output.copied();
                    work.repaired = output.repair().area();
                }
                output.execute(pixels.target, |target, repair| {
                    let mut painter =
                        Painter::hosted(target, w, h, team).map_err(|e| e.to_string())?;
                    painter.repair(repair);
                    draw(&mut painter, repair)?;
                    #[cfg(feature = "benchmark")]
                    let start = std::time::Instant::now();
                    let result = painter.finish().map_err(|e| e.to_string());
                    #[cfg(feature = "benchmark")]
                    {
                        work.native_finish = start.elapsed();
                    }
                    result
                })
            })
            .map_err(|(_, e)| match e {
                Rejection::Host(e) => e,
                Rejection::Obsolete => "surface backing no longer matches its compiled copy".into(),
            })?;
        Ok(Receipt {
            frame,
            #[cfg(feature = "benchmark")]
            work,
        })
    }
}
