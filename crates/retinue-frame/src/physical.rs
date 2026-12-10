//! The retained program declares producers in dependency order. Each surface
//! issue walks those declarations backwards from its observable outputs. A ready
//! import cuts only its own producer chain; disjoint branches remain independent.
use retinue_render::{Rect, damage::Region};
use std::ops::Range;
pub(crate) mod schedule;

#[derive(Clone, Copy, Debug, Eq, Hash, PartialEq)]
pub(crate) struct Product(pub usize);

#[derive(Clone)]
pub(crate) enum Need {
    Whole,
    Pixels(Region),
}

impl Need {
    fn include(slot: &mut Option<Self>, need: Self) {
        match (slot.as_mut(), need) {
            (_, Self::Pixels(r)) if r.is_empty() => (),
            (Some(Self::Whole), _) => (),
            (Some(Self::Pixels(r)), Self::Pixels(other)) => *r = r.union(&other),
            (_, need) => *slot = Some(need),
        }
    }
}

pub(crate) enum Read {
    Placed(Product, Rect, (i32, i32)),
    Isolated(Product, Rect),
    /// Prior destination in its own coordinates. Only a proven overwrite
    /// can discard the previous contents; a blend samples those pixels.
    Destination {
        prior: Product,
        extent: Rect,
        overwrite: Rect,
    },
}
impl Read {
    fn product(&self) -> Product {
        match self {
            Self::Placed(p, ..) | Self::Isolated(p, _) => *p,
            Self::Destination { prior, .. } => *prior,
        }
    }
    fn project(&self, need: &Need) -> Option<Need> {
        match self {
            Self::Placed(_, clip, origin) => {
                let r = match need {
                    Need::Pixels(r) => r.intersection(*clip),
                    Need::Whole => (*clip).into(),
                };
                let r = r.local((origin.0.into(), origin.1.into()));
                (!r.is_empty()).then_some(Need::Pixels(r))
            }
            Self::Isolated(_, clip) => match need {
                Need::Pixels(r) if !r.intersects(*clip) => None,
                _ if clip.is_empty() => None,
                _ => Some(Need::Whole),
            },
            Self::Destination {
                extent, overwrite, ..
            } => {
                let r = match need {
                    Need::Pixels(r) => r.intersection(*extent),
                    Need::Whole => Region::from(*extent),
                };
                let r = if overwrite.is_empty() {
                    r
                } else {
                    Region::new(r.rects().iter().flat_map(|rect| rect.outside(*overwrite)))
                };
                (!r.is_empty()).then_some(Need::Pixels(r))
            }
        }
    }
}

#[derive(Default)]
pub(crate) struct Template {
    // A pass may produce several independently demanded resource versions.
    passes: Vec<Range<usize>>,
    versions: Vec<Range<usize>>,
    reads: Vec<Read>,
}

impl Template {
    pub fn pass(&mut self, reads: impl IntoIterator<Item = Read>) -> Product {
        self.produce([reads])[0]
    }

    pub fn produce<const N: usize, I: IntoIterator<Item = Read>>(
        &mut self,
        outputs: [I; N],
    ) -> [Product; N] {
        assert!(N > 0, "observable effects also declare an output");
        let first = self.versions.len();
        let versions = outputs.map(|accesses| {
            let begin = self.reads.len();
            for access in accesses {
                assert!(
                    access.product().0 < first,
                    "read must name an earlier version"
                );
                self.reads.push(access);
            }
            let version = Product(self.versions.len());
            self.versions.push(begin..self.reads.len());
            version
        });
        self.passes.push(first..self.versions.len());
        versions
    }

    pub fn compile<T>(
        &self,
        roots: impl IntoIterator<Item = (Product, Need)>,
        mut import: impl FnMut(Product, &Need) -> Option<T>,
    ) -> Plan<T> {
        let mut slots: Vec<Slot<T>> = (0..self.versions.len()).map(|_| Slot::default()).collect();
        let mut batches = Vec::new();
        let mut reads = Vec::new();
        let mut accesses = Vec::new();
        for (p, need) in roots {
            Need::include(&mut slots[p.0].need, need);
        }
        for outputs in self.passes.iter().rev() {
            let (producers, later) = slots.split_at_mut(outputs.start);
            let first_read = reads.len();
            let mut issue = false;
            for (offset, slot) in later[..outputs.len()].iter_mut().enumerate() {
                let i = outputs.start + offset;
                let Some(need) = &slot.need else { continue };
                slot.value = import(Product(i), need);
                if slot.value.is_some() {
                    continue;
                }
                issue = true;
                for edge in &self.reads[self.versions[i].clone()] {
                    if let Some(need) = edge.project(need) {
                        let id = edge.product();
                        let source = &mut producers[id.0];
                        Need::include(&mut source.need, need.clone());
                        source.readers += 1;
                        reads.push(id);
                        accesses.push((
                            need,
                            matches!(edge, Read::Destination { .. }).then_some(Product(i)),
                        ));
                    }
                }
            }
            if issue {
                batches.push(Batch {
                    outputs: outputs.clone(),
                    inputs: first_read..reads.len(),
                });
            }
        }
        Plan {
            slots,
            reads,
            accesses,
            batches,
        }
    }
}

struct Slot<T> {
    need: Option<Need>,
    readers: usize,
    value: Option<T>,
}
impl<T> Default for Slot<T> {
    fn default() -> Self {
        Self {
            need: None,
            readers: 0,
            value: None,
        }
    }
}

pub(crate) struct Plan<T> {
    slots: Vec<Slot<T>>,
    reads: Vec<Product>,
    accesses: Vec<(Need, Option<Product>)>,
    batches: Vec<Batch>,
}

struct Batch {
    inputs: Range<usize>,
    outputs: Range<usize>,
}

pub(crate) struct Writes<'a, T> {
    first: usize,
    slots: &'a mut [Slot<T>],
}
impl<T> Writes<'_, T> {
    pub fn pending(&mut self) -> impl Iterator<Item = (Product, &Need, &mut Option<T>)> {
        self.slots.iter_mut().enumerate().filter_map(|(n, s)| {
            if s.value.is_some() {
                return None;
            }
            Some((Product(self.first + n), s.need.as_ref()?, &mut s.value))
        })
    }
}

pub(crate) struct Inputs<'a, T>(&'a [Slot<T>], &'a [Product]);
impl<T> Inputs<'_, T> {
    pub fn get(&self, p: Product) -> Option<&T> {
        debug_assert!(self.1.contains(&p), "producer read was not declared");
        self.0.get(p.0)?.value.as_ref()
    }
}

impl<T> Plan<T> {
    pub fn demand(&self, product: Product) -> Option<&Need> {
        self.slots[product.0].need.as_ref()
    }

    /// This executor is for passes that return *after* completing their reads.
    /// An asynchronous issuer must move the reads into its completion lease.
    pub fn run<E>(
        mut self,
        mut finish: impl FnMut(Writes<'_, T>, Inputs<'_, T>) -> Result<(), E>,
    ) -> Result<(), E> {
        for batch in self.batches.into_iter().rev() {
            let (prior, tail) = self.slots.split_at_mut(batch.outputs.start);
            let out = &mut tail[..batch.outputs.len()];
            finish(
                Writes {
                    first: batch.outputs.start,
                    slots: out,
                },
                Inputs(prior, &self.reads[batch.inputs.clone()]),
            )?;
            for slot in out {
                assert!(
                    slot.need.is_none() || slot.value.is_some(),
                    "producer omitted a demanded output"
                );
                if slot.readers == 0 {
                    slot.value = None;
                }
            }
            for &Product(j) in &self.reads[batch.inputs] {
                prior[j].readers -= 1;
                if prior[j].readers == 0 {
                    prior[j].value = None;
                }
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::rc::Rc;

    #[test]
    fn complete_readers_retire_imports_and_unreachable_producers_never_bind() {
        let clip = Rect {
            width: 8,
            height: 8,
            ..Rect::default()
        };
        let mut graph = Template::default();
        let ink = graph.pass([]);
        let raster = graph.pass([Read::Isolated(ink, clip)]);
        let unused = graph.pass([]);
        let a = graph.pass([Read::Isolated(raster, clip)]);
        let b = graph.pass([Read::Isolated(raster, clip)]);
        let commit = graph.pass([Read::Isolated(a, clip), Read::Isolated(b, clip)]);
        let keep = Rc::new(());
        for available in [true, false] {
            let mut bound = vec![];
            let plan = graph.compile([(commit, Need::Whole)], |id, _| {
                bound.push(id);
                (id == raster && available).then(|| keep.clone())
            });
            assert!(!bound.contains(&unused));
            assert_eq!(plan.demand(ink).is_none(), available);
            let mut issued = vec![];
            plan.run(|mut writes, reads| -> Result<_, ()> {
                for (id, _, out) in writes.pending() {
                    issued.push(id);
                    if id == a || id == b {
                        assert!(Rc::ptr_eq(reads.get(raster).unwrap(), &keep));
                    }
                    if id == commit {
                        assert_eq!(Rc::strong_count(&keep), 1, "last reader has finished");
                    }
                    *out = Some(if id == raster {
                        keep.clone()
                    } else {
                        Rc::new(())
                    });
                }
                Ok(())
            })
            .unwrap();
            assert_eq!(
                issued,
                if available {
                    vec![a, b, commit]
                } else {
                    vec![ink, raster, a, b, commit]
                }
            );
        }
    }

    #[test]
    fn distinct_outputs_share_a_pass_but_do_not_keep_each_others_producers_alive() {
        let mut graph = Template::default();
        let clip = Rect {
            width: 8,
            height: 1,
            ..Rect::default()
        };
        let glyphs = graph.pass([]);
        let geometry = graph.pass([]);
        let [ink, hit] = graph.produce([
            [Read::Isolated(glyphs, clip)],
            [Read::Isolated(geometry, clip)],
        ]);
        for cached in [false, true] {
            let plan = graph.compile([(ink, Need::Whole), (hit, Need::Whole)], |id, _| {
                (id == ink && cached).then_some(())
            });
            assert_eq!(plan.demand(glyphs).is_none(), cached);
            let mut calls = vec![];
            plan.run(|mut writes, _| -> Result<_, ()> {
                let mut batch = vec![];
                for (id, _, out) in writes.pending() {
                    batch.push(id);
                    *out = Some(());
                }
                calls.push(batch);
                Ok(())
            })
            .unwrap();
            assert_eq!(
                calls,
                if cached {
                    vec![vec![geometry], vec![hit]]
                } else {
                    vec![vec![glyphs], vec![geometry], vec![ink, hit]]
                }
            );
        }
    }
}
