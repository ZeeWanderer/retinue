use super::*;
use crate::physical::{Need, Plan, Product, Read, Template, schedule::Binding};
use retinue_render::work::{Failure, Graph, OwnedOutput};
use std::num::NonZeroUsize;

type Image = Arc<RasterImage>;
struct Prepared<O> {
    plan: Plan<Option<Image>>,
    offers: Vec<Option<O>>,
    stats: IssueStats,
}

pub(super) struct Placement {
    layer: usize,
    bounds: Rect,
    source: Product,
    opacity: u8,
}

pub(super) enum Producer {
    Leaf(Section, Rect),
    Group {
        program: Arc<Sections>,
        crop: Rect,
        placements: Vec<Placement>,
    },
}
impl Producer {
    pub(super) fn leaf(&self) -> Option<(&Section, Rect)> {
        match self {
            Self::Leaf(s, b) => Some((s, *b)),
            _ => None,
        }
    }
    fn extent(&self) -> Rect {
        match self {
            Self::Leaf(_, b) | Self::Group { crop: b, .. } => *b,
        }
    }
}
pub(super) struct Declaration {
    graph: Template,
    destination: Product,
    pub(super) sources: Vec<Producer>,
    placements: Vec<Placement>,
}

impl Declaration {
    pub fn new(scene: &Sections) -> Self {
        let mut graph = Template::default();
        let mut sources = Vec::new();
        let placements = Self::declare(scene, Position::ROOT.clip, &mut graph, &mut sources);
        let destination = graph.pass(
            placements
                .iter()
                .map(|p| Read::Isolated(p.source, p.bounds)),
        );
        Self {
            graph,
            destination,
            sources,
            placements,
        }
    }
    fn declare(
        scene: &Sections,
        crop: Rect,
        graph: &mut Template,
        sources: &mut Vec<Producer>,
    ) -> Vec<Placement> {
        let mut placements = Vec::new();
        let mut visibility = scene.visibility();
        let mut base = 0;
        for (run, at) in scene.runs() {
            if let Some(kind) = &run.special {
                if let Special::Group(local, program, opacity) = kind {
                    let bounds = visibility.clip(base, at.rect(*local)).intersection(crop);
                    if !bounds.is_empty() {
                        let crop = Rect {
                            x: (i64::from(bounds.x) - i64::from(at.origin.0)) as u32,
                            y: (i64::from(bounds.y) - i64::from(at.origin.1)) as u32,
                            ..bounds
                        };
                        let existing = sources.iter().position(|p| matches!(p, Producer::Group{program:other,crop:c,..} if Arc::ptr_eq(other,program) && *c==crop));
                        let source = existing.map(Product).unwrap_or_else(|| {
                            let inputs = Self::declare(program, crop, graph, sources);
                            let id = graph
                                .pass(inputs.iter().map(|p| Read::Isolated(p.source, p.bounds)));
                            sources.push(Producer::Group {
                                program: program.clone(),
                                crop,
                                placements: inputs,
                            });
                            id
                        });
                        placements.push(Placement {
                            layer: base,
                            bounds,
                            source,
                            opacity: *opacity,
                        });
                    }
                }
                base += 1;
                continue;
            }
            for &layer in &run.isolates {
                let local = &run.layers[layer];
                let mut s = Section {
                    key: local.key,
                    ink: local.ink.clone(),
                    origin: at.point(local.origin),
                    clip: visibility.clip(base + layer, at.rect(local.clip)),
                    opacity: local.opacity,
                };
                let bounds = s.ink.bounds().visible(s.origin, s.clip).intersection(crop);
                if bounds.is_empty() {
                    continue;
                }
                let source_bounds = if s.opacity == 255
                    && let Some(local) = Section::full_effect(&s.ink)
                {
                    s.origin = (0, 0);
                    s.clip = local;
                    local
                } else {
                    bounds
                };
                // Consumer bounds drive demand, not necessarily image size.
                let crop = s.local_crop(source_bounds);
                let existing = sources.iter().position(|p| {
                    p.leaf().is_some_and(|(other, b)| {
                        Arc::ptr_eq(&s.ink, &other.ink) && crop == other.local_crop(b)
                    })
                });
                let source = existing.map(Product).unwrap_or_else(|| {
                    sources.push(Producer::Leaf(s, source_bounds));
                    graph.pass([])
                });
                placements.push(Placement {
                    layer: base + layer,
                    bounds,
                    source,
                    opacity: local.opacity,
                });
            }
            base += run.layers.len();
        }
        placements
    }

    fn select<P: Products>(
        &self,
        size: (u32, u32),
        products: &mut P,
        repair: Option<&Region>,
    ) -> Prepared<P::Offer> {
        let surface = Rect {
            width: size.0,
            height: size.1,
            ..Rect::default()
        };
        let area = repair.map_or_else(|| Region::from(surface), |r| r.intersection(surface));
        let mut stats = IssueStats::default();
        let mut offers: Vec<_> = self.sources.iter().map(|_| None).collect();
        let plan = self
            .graph
            .compile([(self.destination, Need::Pixels(area))], |id, _| {
                let (s, b) = self.sources.get(id.0)?.leaf()?;
                match products.request(s, b) {
                    Request::Ready(image) => {
                        stats.ready += 1;
                        Some(Some(image))
                    }
                    Request::Produce(offer) => {
                        offers[id.0] = offer;
                        None
                    }
                }
            });
        Prepared {
            plan,
            offers,
            stats,
        }
    }

    fn image<'a>(
        source: &Producer,
        samples: &[equivalents::Sample],
        executor: &mut IssueExecutor<'_>,
        image: impl Fn(Product) -> &'a RasterImage,
    ) -> Result<Image, PainterError> {
        let b = source.extent();
        let mut bits = vec![0; b.width as usize * b.height as usize * 4];
        let mut p = executor.begin(&mut bits, (b.width, b.height))?;
        match source {
            Producer::Leaf(group, _) => group.ink.issue(
                &mut p,
                (group.origin.0 - b.x as i32, group.origin.1 - b.y as i32),
            ),
            Producer::Group {
                program,
                placements,
                ..
            } => p.translated((-(b.x as i32), -(b.y as i32)), |p| {
                Self::replay(placements, samples, program, p, &Region::from(b), image)
            }),
        }
        p.finish()?;
        Ok(Arc::new(RasterImage::from_bgra(bits, b.width, b.height)?))
    }

    fn replay<'a>(
        mut placements: &[Placement],
        mut samples: &[equivalents::Sample],
        scene: &Sections,
        painter: &mut Painter<'_>,
        area: &Region,
        image: impl Fn(Product) -> &'a RasterImage,
    ) {
        let mut visibility = scene.visibility();
        let mut base = 0;
        for (run, at) in scene.runs() {
            let end = base + run.layers.len() + usize::from(run.special.is_some());
            if !area.intersects(at.clip) {
                placements = &placements[placements.partition_point(|p| p.layer < end)..];
                samples = &samples[samples.partition_point(|p| p.layer < end)..];
                base = end;
                continue;
            }
            if let Some(kind) = &run.special {
                match kind {
                    Special::Native(b, draw) => {
                        let clip = at.rect(*b);
                        if area.intersects(clip) {
                            painter.viewport(clip, at.origin, |p| {
                                if let Err(e) = draw(p) {
                                    p.fail(e)
                                }
                            });
                        }
                    }
                    Special::Group(..) => {
                        if let Some(place) = placements.first().filter(|p| p.layer == base) {
                            placements = &placements[1..];
                            let b = place.bounds;
                            if area.intersects(b) {
                                painter.draw_image_alpha(
                                    image(place.source),
                                    b.x,
                                    b.y,
                                    b.width,
                                    b.height,
                                    place.opacity,
                                );
                            }
                        }
                    }
                }
            }
            for (i, s) in run.layers.iter().enumerate() {
                if let Some(place) = placements.first().filter(|v| v.layer == base + i) {
                    placements = &placements[1..];
                    let b = place.bounds;
                    if area.intersects(b) {
                        let src = image(place.source);
                        let (w, h) = src.dimensions();
                        if (w, h) == (b.width, b.height) {
                            painter.draw_image_alpha(src, b.x, b.y, w, h, s.opacity);
                        } else {
                            debug_assert!(Section::full_effect(&s.ink).is_some());
                            painter
                                .viewport(b, at.point(s.origin), |p| p.draw_image(src, 0, 0, w, h));
                        }
                    }
                } else if s.opacity == 255 {
                    if let Some(sample) = samples.first().filter(|s| s.layer == base + i) {
                        let b = sample.bounds;
                        painter.draw_image(&sample.image, b.x, b.y, b.width, b.height);
                        samples = &samples[1..];
                        continue;
                    }
                    let origin = at.point(s.origin);
                    let clip = visibility.clip(base + i, at.rect(s.clip));
                    if area.intersects(s.ink.coverage(origin, clip)) {
                        painter.viewport(clip, (0, 0), |p| s.ink.issue(p, origin));
                    }
                }
            }
            base = end;
        }
    }

    pub fn prepare<'a, P: Products + 'a>(
        &'a self,
        scene: &'a Sections,
        size: (u32, u32),
        mut products: P,
        repair: Option<&Region>,
    ) -> impl FnOnce(&mut [u8], IssueExecutor<'_>) -> Result<IssueStats, PainterError> + 'a {
        let clip = repair.is_some();
        let Prepared {
            plan,
            mut offers,
            mut stats,
        } = self.select(size, &mut products, repair);
        move |pixels, mut executor| {
            plan.run(|mut writes, inputs| -> Result<_, PainterError> {
                for (id, demand, out) in writes.pending() {
                    if let Some(source) = self.sources.get(id.0) {
                        let b = source.extent();
                        let image = Self::image(source, &[], &mut executor, |id| {
                            inputs
                                .get(id)
                                .and_then(Option::as_deref)
                                .expect("declared image")
                        })?;
                        if let Some(offer) = offers[id.0].take() {
                            products.publish(offer, &image);
                        }
                        stats.isolated += 1;
                        stats.scratch_pixels += u64::from(b.width) * u64::from(b.height);
                        *out = Some(Some(image));
                        continue;
                    }
                    let Need::Pixels(area) = demand else {
                        unreachable!("target has pixel demand")
                    };
                    let mut p = executor.begin(pixels, size)?;
                    if clip {
                        p.repair(area);
                    }
                    let covered = scene.initialize(&mut p, area, [0; 4]);
                    Self::replay(&self.placements, &[], scene, &mut p, area, |id| {
                        inputs
                            .get(id)
                            .and_then(Option::as_deref)
                            .expect("declared group read")
                    });
                    p.finish()?;
                    stats.cleared_pixels = area.area() - area.intersection(covered).area();
                    *out = Some(None);
                }
                Ok(())
            })?;
            Ok(stats)
        }
    }
}

/// An empty repair returns the untouched lease without entering the worker pool.
pub enum Target<B> {
    Unchanged(B),
    Pending(OwnedOutput<B>),
}
pub struct TargetInk {
    scene: Arc<Sections>,
    reads: crate::physical::schedule::Reads<Option<Image>>,
    area: Region,
    clip: bool,
    samples: Vec<equivalents::Sample>,
}
impl TargetInk {
    pub fn sampled_sections(&self) -> usize {
        self.samples.len()
    }
    pub fn paint(&self, p: &mut Painter<'_>) {
        self.paint_on(p, [0; 4]);
    }
    pub fn paint_on(&self, p: &mut Painter<'_>, background: [u8; 4]) {
        if self.clip {
            p.repair(&self.area);
        }
        self.scene.initialize(p, &self.area, background);
        self.composite(p);
    }
    /// Overlay the prepared reads without clearing or replacing the caller's clip.
    /// The caller's current clip must be within the area used to prepare this ink.
    pub fn composite(&self, p: &mut Painter<'_>) {
        Declaration::replay(
            &self.scene.physical.get().unwrap().placements,
            &self.samples,
            &self.scene,
            p,
            &self.area,
            |id| self.reads.get(id).as_deref().expect("declared image"),
        );
    }
}
impl Sections {
    /// The destination load is a producer too. Remove only pixels that a
    /// later write replaces. The repair clip and presentation damage stay intact.
    fn initialize(&self, p: &mut Painter<'_>, area: &Region, background: [u8; 4]) -> Rect {
        let bounds = area.bounds();
        let write = self.overwrite.intersection(bounds);
        let initialize = |p: &mut Painter<'_>, r: Rect| {
            if background[3] != 255 {
                p.clear();
            }
            if background[3] != 0 {
                p.fill_rounded_rect(r.x, r.y, r.width, r.height, 0, background);
            }
        };
        if write.is_empty() {
            initialize(p, bounds);
        } else {
            for r in bounds.outside(write) {
                if background[3] == 255 {
                    initialize(p, r);
                } else {
                    p.viewport(r, (0, 0), |p| initialize(p, r));
                }
            }
        }
        write
    }

    fn samples(
        &self,
        bank: &SurfaceProducts,
        epoch: u64,
        target: Rect,
        area: &Region,
        spare: &mut retinue_render::work::SpareWork,
    ) -> equivalents::PassProducts {
        bank.equivalents().plan(
            epoch,
            self.equivalents
                .get_or_init(|| equivalents::Candidate::declare(self)),
            target,
            area,
            spare,
        )
    }
    /// A compositor-owned, borrowed destination cannot be sent to a worker.
    /// Resolve its declared image reads first; inline-only frames need no dispatch.
    pub fn borrowed_target(
        self: &Arc<Self>,
        size: (u32, u32),
        repair: &Region,
        products: &SurfaceProducts,
        executor: &retinue_render::work::Executor,
        lanes: NonZeroUsize,
    ) -> Result<Option<TargetInk>, String> {
        let area = repair.intersection(Rect {
            width: size.0,
            height: size.1,
            ..Default::default()
        });
        if area.is_empty() {
            return Ok(None);
        }
        let d = self.physical.get_or_init(|| Declaration::new(self));
        if !d.placements.iter().any(|p| area.intersects(p.bounds)) {
            let mut work = Default::default();
            let samples = self.samples(
                products,
                products.equivalents().begin_issue(),
                Rect {
                    width: size.0,
                    height: size.1,
                    ..Default::default()
                },
                &area,
                &mut work,
            );
            executor.offer(work);
            return Ok(Some(TargetInk {
                scene: self.clone(),
                reads: crate::physical::schedule::Reads::empty(),
                area,
                clip: true,
                samples: samples.finish(None),
            }));
        }
        let mut graph = Graph::default();
        let mut result =
            self.encode_surface(&mut graph, size, Some(repair), products, lanes, |_, ink| {
                Ok(ink)
            });
        executor
            .submit_frame(graph, || {})
            .map_err(|e| format!("frame admission: {e:?}"))?
            .wait()
            .map_err(|e| e.to_string())?;
        result
            .take()
            .ok_or("frame dependency did not complete")?
            .map_err(|e| format!("frame dependency: {e:?}"))
    }
    /// Independent callers must not contend for one executor's single
    /// in-flight frame. Mapped surfaces use their own render host instead.
    pub fn serial_target(
        self: &Arc<Self>,
        size: (u32, u32),
        repair: &Region,
        products: &SurfaceProducts,
    ) -> Result<Option<TargetInk>, String> {
        use retinue_render::work::{Executor, Limits};
        thread_local! {
            static OWNER: Executor = Executor::new(Limits {
                participants: NonZeroUsize::MIN,
                tasks: 1,
            });
        }
        OWNER.with(|pool| self.borrowed_target(size, repair, products, pool, NonZeroUsize::MIN))
    }
    pub fn enqueue<B: AsMut<[u8]> + Send + 'static>(
        self: &Arc<Self>,
        graph: &mut Graph,
        target: B,
        size: (u32, u32),
        repair: Option<&Region>,
        selection: &Selection,
        lanes: NonZeroUsize,
    ) -> Target<B> {
        self.enqueue_with(graph, target, size, repair, selection.clone(), lanes)
    }
    pub fn enqueue_surface<B: AsMut<[u8]> + Send + 'static>(
        self: &Arc<Self>,
        graph: &mut Graph,
        target: B,
        size: (u32, u32),
        repair: Option<&Region>,
        products: &SurfaceProducts,
        lanes: NonZeroUsize,
    ) -> Target<B> {
        self.enqueue_with(graph, target, size, repair, products.clone(), lanes)
    }
    fn enqueue_with<B: AsMut<[u8]> + Send + 'static, P: Products + Clone + Send + 'static>(
        self: &Arc<Self>,
        graph: &mut Graph,
        target: B,
        size: (u32, u32),
        repair: Option<&Region>,
        products: P,
        lanes: NonZeroUsize,
    ) -> Target<B>
    where
        P::Offer: Send + 'static,
    {
        let mut target = target;
        let rect = Rect {
            width: size.0,
            height: size.1,
            ..Rect::default()
        };
        if rect.is_empty() || repair.is_some_and(|r| !r.intersects(rect)) {
            return Target::Unchanged(target);
        }
        Target::Pending(self.encode_with(
            graph,
            size,
            repair,
            products,
            lanes,
            move |scope, ink| {
                let mut p = Painter::hosted(target.as_mut(), size.0, size.1, scope)
                    .map_err(native_error)?;
                ink.expect("nonempty target").paint(&mut p);
                p.finish().map_err(native_error)?;
                Ok(target)
            },
        ))
    }
    /// Emit the graph up to its host-owned destination. The sink must return
    /// after its native fence, so the graph owns sampled images until then.
    pub fn encode_surface<R: Send + 'static>(
        self: &Arc<Self>,
        graph: &mut Graph,
        size: (u32, u32),
        repair: Option<&Region>,
        products: &SurfaceProducts,
        lanes: NonZeroUsize,
        finish: impl FnOnce(&mut Parallelism, Option<TargetInk>) -> Result<R, Failure> + Send + 'static,
    ) -> OwnedOutput<R> {
        self.encode_with(graph, size, repair, products.clone(), lanes, finish)
    }
    fn encode_with<R: Send + 'static, P: Products + Clone + Send + 'static>(
        self: &Arc<Self>,
        graph: &mut Graph,
        size: (u32, u32),
        repair: Option<&Region>,
        mut products: P,
        lanes: NonZeroUsize,
        finish: impl FnOnce(&mut Parallelism, Option<TargetInk>) -> Result<R, Failure> + Send + 'static,
    ) -> OwnedOutput<R>
    where
        P::Offer: Send + 'static,
    {
        let d = self.physical.get_or_init(|| Declaration::new(self));
        let Prepared {
            plan, mut offers, ..
        } = d.select(size, &mut products, repair);
        if plan.demand(d.destination).is_none() {
            return graph
                .add_parallel_owned(&[], NonZeroUsize::MIN, move |_, scope| finish(scope, None));
        }
        let rect = Rect {
            width: size.0,
            height: size.1,
            ..Rect::default()
        };
        let schedule = plan
            .bind(|id| {
                if id == d.destination {
                    Binding::Fixed {
                        allocation: 0,
                        version: 1,
                        rect,
                        preserve: false,
                        whole_write: false,
                    }
                } else {
                    Binding::Fresh
                }
            })
            .expect("fresh isolation images, unique destination");
        let scratch_lanes =
            NonZeroUsize::new((lanes.get() / schedule.len().saturating_sub(1).max(1)).max(1))
                .unwrap();
        let mut finish = Some(finish);
        let mut sink = None;
        let clip = repair.is_some();
        let epoch = products
            .surface()
            .map(|b| b.equivalents().begin_issue())
            .unwrap_or_default();
        schedule.encode(graph, |g, deps, pass| {
            let scene = self.clone();
            let mut outputs = pass.outputs.into_iter();
            let out = outputs.next().expect("section writes one version");
            debug_assert!(outputs.next().is_none());
            if out.id == d.destination {
                let finish = finish.take().expect("one target writer");
                let samples = match (products.surface(), &out.need) {
                    (Some(bank), Need::Pixels(area)) => {
                        scene.samples(bank, epoch, rect, area, &mut g.spare)
                    }
                    _ => Default::default(),
                };
                let output = g.add_parallel_owned(deps, lanes, move |_, scope| {
                    let Need::Pixels(area) = &out.need else {
                        unreachable!()
                    };
                    let ink = TargetInk {
                        scene,
                        reads: pass.reads,
                        area: area.clone(),
                        clip,
                        samples: samples.finish(Some(scope)),
                    };
                    let result = finish(scope, Some(ink))?;
                    out.publish(None);
                    Ok(result)
                });
                let id = output.id();
                sink = Some(output);
                id
            } else {
                let id = out.id;
                let offer = offers[out.id.0].take();
                let mut publisher = products.clone();
                let samples = match (&d.sources[id.0], products.surface()) {
                    (Producer::Group { program, crop, .. }, Some(bank)) => {
                        program.samples(bank, epoch, *crop, &Region::from(*crop), &mut g.spare)
                    }
                    _ => Default::default(),
                };
                g.add_parallel_owned(deps, scratch_lanes, move |_, scope| {
                    let samples = samples.finish(Some(scope));
                    let image = Declaration::image(
                        &scene.physical.get().unwrap().sources[id.0],
                        &samples,
                        &mut IssueExecutor::Cooperative(scope),
                        |id| {
                            pass.reads
                                .get(id)
                                .as_deref()
                                .expect("declared nested image")
                        },
                    )
                    .map_err(native_error)?;
                    if let Some(offer) = offer {
                        publisher.publish(offer, &image);
                    }
                    out.publish(Some(image));
                    Ok(())
                })
                .id()
            }
        });
        sink.expect("demanded target")
    }
}
fn native_error(e: PainterError) -> Failure {
    Failure::Failed(e.to_string().into())
}
