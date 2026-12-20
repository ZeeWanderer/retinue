use super::graph::{Cancellation, Failure, Graph, Job};
use std::{
    collections::{HashMap, VecDeque},
    num::NonZeroUsize,
    sync::{Arc, Condvar, Mutex, Weak, mpsc},
    thread::JoinHandle,
};

#[derive(Clone, Copy, Debug)]
pub struct Limits {
    pub participants: NonZeroUsize,
    /// Admitted nodes, including completed nodes retained by unfinished graphs.
    pub tasks: usize,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Priority {
    Foreground,
    Background,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SubmitError {
    Full,
    Stopped,
    Participants,
    Unavailable(String),
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Report {
    pub completed: usize,
    pub failed: usize,
    pub cancelled: usize,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Stats {
    pub retained: usize,
    pub queued: usize,
    pub running: usize,
    pub participants: usize,
    pub background_participants: usize,
}

pub struct Submission {
    cancellation: Cancellation,
    completed: mpsc::Receiver<Report>,
}

impl Submission {
    pub fn cancel(&self) {
        self.cancellation.cancel();
    }
    pub fn try_complete(&self) -> Result<Report, mpsc::TryRecvError> {
        self.completed.try_recv()
    }

    /// For synchronous consumers outside the pool. Event loops should poll and wake instead.
    pub fn wait(&self) -> Result<Report, mpsc::RecvError> {
        self.completed.recv()
    }
}

type Complete = Box<dyn FnOnce(Report) + Send>;

struct Active {
    frame: bool,
    graph: Graph,
    priority: Priority,
    left: usize,
    report: Report,
    complete: Complete,
}

#[derive(Default)]
struct State {
    graphs: HashMap<u64, Active>,
    ready: [VecDeque<(u64, usize)>; 2],
    stats: Stats,
    paused: usize,
    stopped: bool,
}

struct Shared {
    state: Mutex<State>,
    idle: Condvar,
    pool: Mutex<Weak<rayon::ThreadPool>>,
    limits: Limits,
}

pub(super) struct Admission<'a> {
    pub width: NonZeroUsize,
    shared: &'a Arc<Shared>,
    priority: Priority,
}

impl Admission<'_> {
    pub(super) fn batches(self, preferred: NonZeroUsize) -> Batches {
        debug_assert_eq!(self.width, NonZeroUsize::MIN);
        Batches {
            shared: self.shared.clone(),
            preferred: match self.priority {
                Priority::Foreground => preferred.min(self.shared.limits.participants),
                Priority::Background => NonZeroUsize::MIN,
            },
            peak: self.width,
            local: std::marker::PhantomData,
        }
    }
}

/// A serial job with occasional independent work. Batches use idle capacity
/// without waiting for other jobs or delaying a queued foreground predecessor.
pub struct Batches {
    shared: Arc<Shared>,
    preferred: NonZeroUsize,
    peak: NonZeroUsize,
    local: std::marker::PhantomData<std::rc::Rc<()>>,
}

impl Batches {
    /// Partitioning limit, not a reservation.
    pub fn preferred(&self) -> NonZeroUsize {
        self.preferred
    }

    /// Largest team admitted so far, including this job's caller.
    pub fn peak(&self) -> NonZeroUsize {
        self.peak
    }

    pub fn for_each<T: Send>(&mut self, items: &mut [T], work: impl Fn(&mut T) + Sync) {
        let wanted = self.preferred.get().min(items.len()).saturating_sub(1);
        let extra = ExtraLanes::borrow(&self.shared, wanted);
        let width = NonZeroUsize::new(1 + extra.count).unwrap();
        self.peak = self.peak.max(width);
        super::Parallelism::new(width).for_each(items, work);
    }
}

struct ExtraLanes<'a> {
    shared: &'a Arc<Shared>,
    count: usize,
}

impl<'a> ExtraLanes<'a> {
    fn borrow(shared: &'a Arc<Shared>, wanted: usize) -> Self {
        let mut lease = Self { shared, count: 0 };
        if wanted != 0 {
            let mut state = shared.state.lock().unwrap();
            if !state.stopped && state.ready[0].is_empty() {
                lease.count =
                    wanted.min(shared.limits.participants.get() - state.stats.participants);
                state.stats.participants += lease.count;
            }
        }
        lease
    }
}

impl Drop for ExtraLanes<'_> {
    fn drop(&mut self) {
        if self.count == 0 {
            return;
        }
        let mut state = self.shared.state.lock().unwrap();
        state.stats.participants -= self.count;
        let ready = state.ready.iter().any(|queue| !queue.is_empty());
        drop(state);
        if ready {
            Shared::dispatch(self.shared);
        }
    }
}

/// One bounded pool per host/process, not one pool per frame or surface.
/// Keep ownership outside its jobs; owner teardown joins the worker threads.
pub struct Executor {
    shared: Arc<Shared>,
    pool: Mutex<Option<Arc<rayon::ThreadPool>>>,
    threads: Arc<Mutex<Vec<JoinHandle<()>>>>,
}

pub struct Pause {
    shared: Arc<Shared>,
    pub participants: usize,
}

impl Pause {
    /// New background admissions are paused; outstanding native work cannot
    /// be preempted. This width fits even if none of that work has retired.
    pub fn available_width(&self, preferred: NonZeroUsize) -> NonZeroUsize {
        preferred.min(
            NonZeroUsize::new(self.shared.limits.participants.get() - self.participants)
                .expect("background admission leaves a foreground lane"),
        )
    }
}

impl Drop for Pause {
    fn drop(&mut self) {
        self.shared.state.lock().unwrap().paused -= 1;
        Shared::dispatch(&self.shared);
    }
}

impl Executor {
    pub fn new(limits: Limits) -> Self {
        Self {
            shared: Arc::new(Shared {
                state: Mutex::new(State::default()),
                idle: Condvar::new(),
                pool: Mutex::new(Weak::new()),
                limits,
            }),
            pool: Mutex::new(None),
            threads: Arc::new(Mutex::new(Vec::new())),
        }
    }

    fn start(&self) -> Result<(), SubmitError> {
        let mut target = self.pool.lock().unwrap();
        if target.is_some() {
            return Ok(());
        }
        let worker_handles = self.threads.clone();
        let pool = rayon::ThreadPoolBuilder::new()
            .num_threads(self.shared.limits.participants.get())
            .spawn_handler(move |worker| {
                let handle = std::thread::Builder::new()
                    .name(format!("retinue-cpu-{}", worker.index()))
                    .spawn(move || worker.run())?;
                worker_handles.lock().unwrap().push(handle);
                Ok(())
            })
            .build();
        let pool = match pool {
            Ok(pool) => Arc::new(pool),
            Err(error) => {
                for thread in self.threads.lock().unwrap().drain(..) {
                    let _ = thread.join();
                }
                return Err(SubmitError::Unavailable(error.to_string()));
            }
        };
        *self.shared.pool.lock().unwrap() = Arc::downgrade(&pool);
        *target = Some(pool);
        Ok(())
    }

    pub fn stats(&self) -> Stats {
        self.shared.state.lock().unwrap().stats
    }

    pub(super) fn is_worker(&self) -> bool {
        self.pool
            .lock()
            .unwrap()
            .as_ref()
            .is_some_and(|pool| pool.current_thread_index().is_some())
    }

    /// Pause new background work without waiting for an already executing job.
    pub fn pause_background(&self) -> Pause {
        let mut state = self.shared.state.lock().unwrap();
        state.paused += 1;
        Pause {
            shared: self.shared.clone(),
            participants: state.stats.background_participants,
        }
    }

    pub fn submit(
        &self,
        graph: Graph,
        priority: Priority,
        wake: impl FnOnce() + Send + 'static,
    ) -> Result<Submission, SubmitError> {
        self.submit_reserved(graph, priority, 0, false, wake)
    }

    /// One dependency graph for the frame in flight. Required passes are not
    /// optional preparation jobs: admission limits concurrent frames, not the
    /// number of dependencies described by one scene. Lane limits still apply.
    pub fn submit_frame(
        &self,
        mut graph: Graph,
        wake: impl FnOnce() + Send + 'static,
    ) -> Result<Submission, SubmitError> {
        let spare = std::mem::take(&mut graph.spare);
        let ticket = self.submit_reserved(graph, Priority::Foreground, 0, true, wake)?;
        self.offer(spare);
        Ok(ticket)
    }

    /// Borrowed foreground targets execute on the owner rather than in a graph.
    pub fn offer(&self, spare: super::SpareWork) {
        if let Some(spare) = spare.0 {
            let _ = self.submit_reserved(*spare, Priority::Background, 1, false, || {});
        }
    }
    pub(crate) fn submit_spare(
        &self,
        graph: Graph,
        foreground_nodes: NonZeroUsize,
    ) -> Result<Submission, SubmitError> {
        self.submit_reserved(
            graph,
            Priority::Background,
            foreground_nodes.get(),
            false,
            || {},
        )
    }

    fn submit_reserved(
        &self,
        mut graph: Graph,
        priority: Priority,
        reserve_nodes: usize,
        frame: bool,
        wake: impl FnOnce() + Send + 'static,
    ) -> Result<Submission, SubmitError> {
        if !graph.nodes.is_empty()
            && let Err(error) = self.start()
        {
            graph.reject();
            return Err(error);
        }
        let (send, completed) = mpsc::channel();
        let submission = Submission {
            cancellation: graph.cancellation(),
            completed,
        };
        let complete: Complete = Box::new(move |report| {
            let _ = send.send(report);
            wake();
        });
        let mut state = self.shared.state.lock().unwrap();
        let capacity = self.shared.limits.participants.get();
        let max_width = match priority {
            Priority::Foreground => capacity,
            Priority::Background => capacity.saturating_sub(1),
        };
        let error = if state.stopped {
            Some(SubmitError::Stopped)
        } else if graph.nodes.iter().any(|node| node.participants > max_width) {
            Some(SubmitError::Participants)
        } else if (frame && state.graphs.values().any(|g| g.frame))
            || (!frame
                && graph.nodes.len()
                    > self
                        .shared
                        .limits
                        .tasks
                        .saturating_sub(reserve_nodes)
                        .saturating_sub(state.stats.retained))
        {
            Some(SubmitError::Full)
        } else {
            None
        };
        if let Some(error) = error {
            drop(state);
            graph.reject();
            return Err(error);
        }
        if graph.nodes.is_empty() {
            drop(state);
            complete(Report::default());
            return Ok(submission);
        }
        for (index, node) in graph.nodes.iter().enumerate() {
            if node.remaining == 0 {
                state.ready[priority as usize].push_back((graph.id, index));
            }
        }
        let left = graph.nodes.len();
        state.stats.retained += left;
        state.stats.queued += left;
        state.graphs.insert(
            graph.id,
            Active {
                frame,
                graph,
                priority,
                left,
                report: Report::default(),
                complete,
            },
        );
        drop(state);
        Shared::dispatch(&self.shared);
        Ok(submission)
    }
}

struct Ready {
    graph: u64,
    index: usize,
    participants: usize,
    priority: Priority,
    cancellation: Cancellation,
    skip: Option<Failure>,
    job: Job,
}

impl Shared {
    fn dispatch(shared: &Arc<Self>) {
        let Some(pool) = shared.pool.lock().unwrap().upgrade() else {
            return;
        };
        let mut state = shared.state.lock().unwrap();
        let mut ready = Vec::new();
        'priority: for queue in 0..2 {
            if queue == 1 && state.paused != 0 && !state.stopped {
                break;
            }
            let capacity = shared
                .limits
                .participants
                .get()
                .saturating_sub(usize::from(queue == 1));
            loop {
                let available = capacity.saturating_sub(state.stats.participants);
                // Share the free lanes among ready elastic peers. A downstream pass
                // does not compete until its prerequisites finish. Fixed-width jobs
                // retain FIFO priority, including when they cannot yet start.
                let elastic_limit = if queue == 0 {
                    let peers = state.ready[queue]
                        .iter()
                        .take(available)
                        .take_while(|&&(id, index)| state.graphs[&id].graph.nodes[index].elastic)
                        .count();
                    available.div_ceil(peers.max(1)).max(1)
                } else {
                    capacity
                };
                let width = |node: &super::graph::Node| {
                    if node.elastic {
                        node.participants.min(elastic_limit)
                    } else {
                        node.participants
                    }
                };
                let fits = |&(id, index): &(u64, usize)| {
                    let active = &state.graphs[&id];
                    active.graph.cancellation.is_cancelled()
                        || width(&active.graph.nodes[index]) <= available
                };
                let candidate = if queue == 0 {
                    state.ready[queue]
                        .front()
                        .filter(|entry| fits(entry))
                        .map(|_| 0)
                } else {
                    state.ready[queue].iter().position(fits)
                };
                let Some(candidate) = candidate else {
                    if queue == 0 && !state.ready[queue].is_empty() {
                        break 'priority;
                    }
                    break;
                };
                let (id, index) = state.ready[queue].remove(candidate).unwrap();
                let active = state.graphs.get_mut(&id).unwrap();
                let cancellation = active.graph.cancellation();
                let node = &mut active.graph.nodes[index];
                let skip = if cancellation.is_cancelled() {
                    Some(Failure::Cancelled)
                } else if node.blocked {
                    Some(Failure::Dependency)
                } else {
                    None
                };
                let participants = if skip.is_some() { 0 } else { width(node) };
                ready.push(Ready {
                    graph: id,
                    index,
                    participants,
                    priority: active.priority,
                    cancellation,
                    skip,
                    job: node.job.take().unwrap(),
                });
                state.stats.queued -= 1;
                state.stats.running += 1;
                state.stats.participants += participants;
                if queue == 1 {
                    state.stats.background_participants += participants;
                }
            }
        }
        drop(state);
        for ready in ready {
            let shared = shared.clone();
            pool.spawn(move || {
                let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                    let admission = match ready.skip {
                        Some(failure) => Err(failure),
                        None => Ok(Admission {
                            width: NonZeroUsize::new(ready.participants).unwrap(),
                            shared: &shared,
                            priority: ready.priority,
                        }),
                    };
                    (ready.job)(admission, &ready.cancellation)
                }))
                .unwrap_or(Err(Failure::Panicked));
                let mut state = shared.state.lock().unwrap();
                state.stats.running -= 1;
                state.stats.participants -= ready.participants;
                if ready.priority == Priority::Background {
                    state.stats.background_participants -= ready.participants;
                }
                let active = state.graphs.get_mut(&ready.graph).unwrap();
                match result {
                    Ok(()) => active.report.completed += 1,
                    Err(Failure::Cancelled) => active.report.cancelled += 1,
                    Err(_) => active.report.failed += 1,
                }
                active.left -= 1;
                let successors = std::mem::take(&mut active.graph.nodes[ready.index].successors);
                let mut new_ready = Vec::new();
                for successor in successors {
                    let node = &mut active.graph.nodes[successor];
                    node.remaining -= 1;
                    node.blocked |= result.is_err();
                    if node.remaining == 0 {
                        new_ready.push((ready.graph, successor));
                    }
                }
                let finished = active.left == 0;
                state.ready[ready.priority as usize].extend(new_ready);
                let completed = finished.then(|| {
                    let active = state.graphs.remove(&ready.graph).unwrap();
                    state.stats.retained -= active.graph.nodes.len();
                    active
                });
                drop(state);
                if let Some(active) = completed {
                    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                        (active.complete)(active.report)
                    }));
                }
                Shared::dispatch(&shared);
                shared.idle.notify_all();
            });
        }
    }
}

impl Drop for Executor {
    fn drop(&mut self) {
        let mut state = self.shared.state.lock().unwrap();
        state.stopped = true;
        for active in state.graphs.values() {
            active.graph.cancellation.cancel();
        }
        drop(state);
        Shared::dispatch(&self.shared);
        let mut state = self.shared.state.lock().unwrap();
        while !state.graphs.is_empty() {
            state = self.shared.idle.wait(state).unwrap();
        }
        drop(state);
        self.pool.get_mut().unwrap().take();
        for thread in self.threads.lock().unwrap().drain(..) {
            let _ = thread.join();
        }
    }
}
