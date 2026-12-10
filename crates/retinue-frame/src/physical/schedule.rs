//! Bind logical versions to CPU memory before emitting work. An old version's
//! reader can have to run before a destructive writer declared *earlier*.
use super::{Need, Plan, Product};
use retinue_render::{
    Rect,
    damage::Region,
    work::{Graph, TaskId},
};
use std::{
    collections::{HashMap, VecDeque},
    sync::{Arc, OnceLock},
};

/// Fresh products have distinct storage. A fixed binding names a rectangle in
/// a canonical allocation coordinate space; version is content order, not a
/// pass index. Read-only leases (including compositor buffers) forbid writes.
#[derive(Clone, Copy)]
pub(crate) enum Binding {
    Fresh,
    Fixed {
        allocation: usize,
        version: u64,
        rect: Rect,
        preserve: bool,
        whole_write: bool,
    },
}

#[derive(Debug, PartialEq)]
pub(crate) enum Conflict {
    InPlaceSample,
    AmbiguousVersion,
    Preserved,
    Cycle,
}

#[derive(Clone, Copy)]
enum Mode {
    Write,
    Read { destination: Option<Product> },
}
struct Access {
    node: usize,
    product: Product,
    version: u64,
    region: Region,
    mode: Mode,
    imported: bool,
    preserve: bool,
    rect: Rect,
}

fn overlap(a: &Region, b: &Region) -> bool {
    a.rects().iter().any(|r| b.intersects(*r))
}
fn hazard(a: &Access, b: &Access) -> Result<Option<(usize, usize)>, Conflict> {
    if a.product == b.product || !overlap(&a.region, &b.region) {
        return Ok(None);
    }
    if matches!((a.mode, b.mode), (Mode::Read { .. }, Mode::Read { .. })) {
        if a.imported && b.imported && a.version != b.version {
            return Err(Conflict::AmbiguousVersion);
        }
        return Ok(None);
    }
    if a.version == b.version {
        return Err(Conflict::AmbiguousVersion);
    }
    let (old, new) = if a.version < b.version {
        (a, b)
    } else {
        (b, a)
    };
    if matches!(new.mode, Mode::Write) && old.preserve
        || new.imported && matches!(old.mode, Mode::Write)
    {
        return Err(Conflict::Preserved);
    }
    if old.node == new.node {
        // Destination loads are per-pixel and ordered within the kernel. A
        // sampled source, e.g. a translated self-blit, has no such guarantee.
        return if matches!(
            (old.mode, new.mode),
            (Mode::Read { destination: Some(p) }, Mode::Write) if p==new.product
        ) && old.rect == new.rect
        {
            Ok(None)
        } else {
            Err(Conflict::InPlaceSample)
        };
    }
    Ok(Some((old.node, new.node)))
}

type Cell<T> = Arc<OnceLock<T>>;
pub(crate) struct Reads<T>(Vec<(Product, Cell<T>)>);
impl<T> Reads<T> {
    pub(crate) fn empty() -> Self {
        Self(Vec::new())
    }
    pub fn get(&self, p: Product) -> &T {
        let i = self
            .0
            .binary_search_by_key(&p.0, |(id, _)| id.0)
            .expect("declared read");
        self.0[i].1.get().expect("completed producer")
    }
}
pub(crate) struct Output<T> {
    pub id: Product,
    pub need: Need,
    value: Cell<T>,
}
impl<T> Output<T> {
    pub fn publish(self, value: T) {
        assert!(self.value.set(value).is_ok(), "duplicate producer")
    }
}
pub(crate) struct Pass<T> {
    pub reads: Reads<T>,
    pub outputs: Vec<Output<T>>,
}
pub(crate) struct Schedule<T> {
    tasks: Vec<(Vec<usize>, Pass<T>)>,
}
impl<T> Schedule<T> {
    pub fn len(&self) -> usize {
        self.tasks.len()
    }
    /// Dependencies in Graph release only after the producer returns. Moving a
    /// Pass into its task pins each version through that task's native finish.
    pub fn encode(
        self,
        graph: &mut Graph,
        mut task: impl FnMut(&mut Graph, &[TaskId], Pass<T>) -> TaskId,
    ) {
        let mut named = Vec::with_capacity(self.tasks.len());
        let mut deps = vec![];
        for (parents, pass) in self.tasks {
            deps.clear();
            deps.extend(parents.into_iter().map(|i| named[i]));
            named.push(task(graph, &deps, pass));
        }
    }
}

impl<T> Plan<T> {
    pub fn bind(
        mut self,
        mut storage: impl FnMut(Product) -> Binding,
    ) -> Result<Schedule<T>, Conflict> {
        self.batches.reverse();
        let n = self.batches.len();
        let mut writers = vec![None; self.slots.len()];
        let mut cells: Vec<_> = self
            .slots
            .iter_mut()
            .map(|s| {
                s.need.as_ref().map(|_| {
                    let c = OnceLock::new();
                    if let Some(v) = s.value.take() {
                        let _ = c.set(v);
                    }
                    Arc::new(c)
                })
            })
            .collect();
        let mut incoming = vec![Vec::new(); n];
        let mut accesses: HashMap<usize, Vec<Access>> = HashMap::new();
        let binding: Vec<_> = cells
            .iter()
            .enumerate()
            .map(|(i, c)| c.as_ref().map(|_| storage(Product(i))))
            .collect();
        let mut access = |node, p: Product, need: &Need, mode, imported| {
            let Some(Binding::Fixed {
                allocation,
                version,
                rect,
                preserve,
                whole_write,
            }) = binding[p.0]
            else {
                return;
            };
            let region = match need {
                _ if whole_write && matches!(mode, Mode::Write) => rect.into(),
                Need::Whole => rect.into(),
                Need::Pixels(r) => r
                    .local((-(rect.x as i64), -(rect.y as i64)))
                    .intersection(rect),
            };
            accesses.entry(allocation).or_default().push(Access {
                node,
                product: p,
                version,
                region,
                mode,
                imported,
                preserve,
                rect,
            });
        };
        let mut passes = Vec::with_capacity(n);
        for (node, b) in self.batches.into_iter().enumerate() {
            let mut reads = vec![];
            for edge in b.inputs {
                let p = self.reads[edge];
                let cell = cells[p.0].as_ref().unwrap();
                if let Some(w) = writers[p.0] {
                    incoming[node].push(w);
                }
                let (need, dest) = &self.accesses[edge];
                access(
                    node,
                    p,
                    need,
                    Mode::Read { destination: *dest },
                    cell.get().is_some(),
                );
                reads.push((p, cell.clone()));
            }
            reads.sort_unstable_by_key(|(id, _)| id.0);
            reads.dedup_by_key(|(id, _)| id.0);
            let mut outputs = vec![];
            for i in b.outputs {
                let Some(cell) = &cells[i] else { continue };
                if cell.get().is_some() {
                    continue;
                }
                let p = Product(i);
                let need = self.slots[i].need.take().unwrap();
                writers[i] = Some(node);
                access(node, p, &need, Mode::Write, false);
                outputs.push(Output {
                    id: p,
                    need,
                    value: cell.clone(),
                });
            }
            passes.push(Some(Pass {
                reads: Reads(reads),
                outputs,
            }));
        }
        // A leased version is observable beyond this submission. This includes
        // imported roots with no local reader, and bytes outside a sparse read.
        for (i, b) in binding.iter().enumerate() {
            let Some(Binding::Fixed {
                allocation,
                version,
                rect,
                preserve: true,
                ..
            }) = b
            else {
                continue;
            };
            let imported = cells[i].as_ref().is_some_and(|c| c.get().is_some());
            if accesses.get(allocation).into_iter().flatten().any(|a| {
                a.product.0 != i
                    && matches!(a.mode, Mode::Write)
                    && a.region.intersects(*rect)
                    && (imported || a.version >= *version)
            }) {
                return Err(Conflict::Preserved);
            }
        }
        cells.clear();
        for uses in accesses.values() {
            for (i, a) in uses.iter().enumerate() {
                for b in &uses[..i] {
                    if let Some((before, after)) = hazard(a, b)? {
                        incoming[after].push(before)
                    }
                }
            }
        }
        let mut outgoing = vec![vec![]; n];
        let mut remaining = vec![];
        let mut ready = VecDeque::new();
        for (node, deps) in incoming.iter_mut().enumerate() {
            deps.sort_unstable();
            deps.dedup();
            for &d in deps.iter() {
                outgoing[d].push(node)
            }
            remaining.push(deps.len());
            if deps.is_empty() {
                ready.push_back(node)
            }
        }
        let mut positions = vec![0; n];
        let mut tasks = Vec::with_capacity(n);
        while let Some(node) = ready.pop_front() {
            positions[node] = tasks.len();
            tasks.push((
                incoming[node].iter().map(|&d| positions[d]).collect(),
                passes[node].take().unwrap(),
            ));
            for &next in &outgoing[node] {
                remaining[next] -= 1;
                if remaining[next] == 0 {
                    ready.push_back(next)
                }
            }
        }
        if tasks.len() != n {
            return Err(Conflict::Cycle);
        }
        Ok(Schedule { tasks })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::physical::{Read, Template};
    fn box_at(x: u32, w: u32) -> Rect {
        Rect {
            x,
            y: 0,
            width: w,
            height: 4,
        }
    }
    fn fixed(version: u64, rect: Rect) -> Binding {
        Binding::Fixed {
            allocation: 0,
            version,
            rect,
            preserve: false,
            whole_write: false,
        }
    }
    #[test]
    fn late_reader_precedes_earlier_declared_overwriter_only_on_overlapping_bytes() {
        let full = box_at(0, 16);
        for (x, count) in [(0, 1), (12, 0)] {
            let mut t = Template::default();
            let old = t.pass([]);
            let write = t.pass([]);
            let copy = t.pass([Read::Placed(old, full, (0, 0))]);
            let p = t.compile(
                [
                    (write, Need::Pixels(box_at(x, 4).into())),
                    (copy, Need::Pixels(box_at(0, 4).into())),
                ],
                |id, _| (id == old).then_some(()),
            );
            let s = p
                .bind(|id| {
                    if id == old {
                        fixed(0, full)
                    } else if id == write {
                        fixed(1, full)
                    } else {
                        Binding::Fresh
                    }
                })
                .unwrap();
            let (deps, _) = s
                .tasks
                .iter()
                .find(|(_, p)| p.outputs[0].id == write)
                .unwrap();
            assert_eq!(deps.len(), count);
            if let Some(&reader) = deps.first() {
                assert_eq!(s.tasks[reader].1.outputs[0].id, copy)
            }
        }
    }
    #[test]
    fn translated_self_sample_needs_independent_storage_but_blend_can_load_in_place() {
        let full = box_at(0, 16);
        for dest in [true, false] {
            let mut t = Template::default();
            let old = t.pass([]);
            let write = t.pass([if dest {
                Read::Destination {
                    prior: old,
                    extent: full,
                    overwrite: Rect::default(),
                }
            } else {
                Read::Placed(old, full, (1, 0))
            }]);
            let p = t.compile([(write, Need::Whole)], |id, _| (id == old).then_some(()));
            assert_eq!(
                p.bind(|id| fixed(id.0 as u64, full)).err(),
                (!dest).then_some(Conflict::InPlaceSample)
            );
        }
    }

    #[test]
    fn destination_load_does_not_authorize_a_sibling_output_to_clobber_the_source() {
        let full = box_at(0, 16);
        let mut t = Template::default();
        let old = t.pass([]);
        let [blend, sibling] = t.produce([
            vec![Read::Destination {
                prior: old,
                extent: full,
                overwrite: Rect::default(),
            }],
            vec![],
        ]);
        let p = t.compile([(blend, Need::Whole), (sibling, Need::Whole)], |id, _| {
            (id == old).then_some(())
        });
        assert_eq!(
            p.bind(|id| if id == blend {
                Binding::Fresh
            } else {
                fixed(id.0 as u64, full)
            })
            .err(),
            Some(Conflict::InPlaceSample)
        );
    }
    #[test]
    fn preserved_import_without_local_reader_protects_its_whole_lease() {
        let full = box_at(0, 16);
        let mut t = Template::default();
        let old = t.pass([]);
        let write = t.pass([]);
        let p = t.compile(
            [
                (old, Need::Pixels(box_at(0, 1).into())),
                (write, Need::Pixels(box_at(15, 1).into())),
            ],
            |id, _| (id == old).then_some(()),
        );
        assert_eq!(
            p.bind(|id| if id == old {
                Binding::Fixed {
                    allocation: 0,
                    version: 0,
                    rect: full,
                    preserve: true,
                    whole_write: false,
                }
            } else {
                fixed(1, full)
            })
            .err(),
            Some(Conflict::Preserved)
        );
    }
    #[test]
    fn whole_backing_writes_cannot_claim_disjoint_demand_and_create_a_cycle() {
        let full = box_at(0, 16);
        let mut t = Template::default();
        let old = t.pass([]);
        let write = t.pass([]);
        let read = t.pass([Read::Isolated(old, full), Read::Isolated(write, full)]);
        for separate in [true, false] {
            let p = t.compile([(read, Need::Whole)], |id, _| (id == old).then_some(()));
            assert_eq!(
                p.bind(|id| if id == old {
                    fixed(0, full)
                } else if id == write && !separate {
                    fixed(1, full)
                } else {
                    Binding::Fresh
                })
                .err(),
                (!separate).then_some(Conflict::Cycle)
            );
        }
        for whole_write in [true, false] {
            let mut t = Template::default();
            let old = t.pass([]);
            let write = t.pass([]);
            let copy = t.pass([Read::Placed(old, full, (0, 0))]);
            let p = t.compile(
                [
                    (write, Need::Pixels(box_at(8, 4).into())),
                    (copy, Need::Pixels(box_at(0, 4).into())),
                ],
                |id, _| (id == old).then_some(()),
            );
            let s = p
                .bind(|id| {
                    if id == old {
                        fixed(0, full)
                    } else if id == write {
                        Binding::Fixed {
                            allocation: 0,
                            version: 1,
                            rect: full,
                            preserve: false,
                            whole_write,
                        }
                    } else {
                        Binding::Fresh
                    }
                })
                .unwrap();
            assert_eq!(
                s.tasks
                    .iter()
                    .find(|(_, p)| p.outputs[0].id == write)
                    .unwrap()
                    .0
                    .len(),
                usize::from(whole_write)
            );
        }
    }
    #[test]
    fn overwrite_elides_backdrop_only_inside_opaque_coverage() {
        let full = box_at(0, 16);
        let mut t = Template::default();
        let old = t.pass([]);
        let write = t.pass([Read::Destination {
            prior: old,
            extent: full,
            overwrite: box_at(4, 8),
        }]);
        let p = t.compile([(write, Need::Whole)], |_, _| None::<()>);
        let Some(Need::Pixels(remaining)) = p.demand(old) else {
            panic!("missing backdrop")
        };
        assert_eq!(remaining.rects(), &[box_at(0, 4), box_at(12, 4)]);
        let p = t.compile(
            [(write, Need::Pixels(box_at(4, 8).into()))],
            |_, _| None::<()>,
        );
        assert!(p.demand(old).is_none());
    }
}
