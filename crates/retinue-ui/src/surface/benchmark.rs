//! Opt-in mapped-surface measurements, excluded from normal companion builds.
use super::Surface;
use rustix::time::{ClockId, clock_gettime};
use serde::Serialize;
use smithay_client_toolkit::seat::pointer::{PointerEvent, PointerEventKind};
use std::{
    cell::RefCell,
    rc::Rc,
    time::{Duration, Instant},
};
use wayland_client::{
    Connection, Dispatch, QueueHandle, globals::GlobalList, protocol::wl_surface,
};
use wayland_protocols::wp::presentation_time::client::{wp_presentation, wp_presentation_feedback};

const MAX_FRAMES: usize = 20_000;

impl Surface {
    pub(super) fn prepare_commit_reference(&mut self) -> Result<(), String> {
        if let Some(m) = self.measurement.as_ref().filter(|m| m.verify) {
            let size = crate::presentation_buffers::buffer_size(self.size, self.scale)?;
            // Direct-vs-direct transfer is exact. A finished translucent equivalent
            // can round differently from direct blending into the destination.
            self.buffers.reference(
                self.app.full_reference(size)?,
                if m.verify_direct { 0 } else { 2 },
            );
        }
        Ok(())
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Transfer {
    Full,
    Repair,
    #[default]
    Current,
    ReleasedLatest,
}

#[derive(Clone, Copy, Debug, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Policy {
    Polling,
    Deadlines,
}

impl Policy {
    pub fn wakes(self) -> bool {
        matches!(self, Self::Deadlines)
    }

    pub(super) fn timeout(self, mapped: bool, deadline: Option<Duration>) -> Option<Duration> {
        match self {
            Self::Polling => Some(Duration::from_millis(if mapped { 16 } else { 100 })),
            Self::Deadlines => deadline,
        }
    }
}

#[derive(Clone, Debug, Serialize)]
pub struct Frame {
    pub revision: Option<u64>,
    pub ready_ns: Option<u64>,
    pub paint_start_ns: u64,
    pub paint_end_ns: u64,
    pub submitted_ns: u64,
    pub submit_clock_ns: Option<u64>,
    pub presented_ns: Option<u64>,
    pub refresh_ns: Option<u32>,
    pub flags: Option<u32>,
    pub discarded: bool,
}

impl Frame {
    pub fn commit_to_present_ns(&self) -> Option<u64> {
        self.presented_ns?.checked_sub(self.submit_clock_ns?)
    }

    pub fn ready_to_present_ns(&self) -> Option<u64> {
        self.submitted_ns
            .checked_sub(self.ready_ns?)?
            .checked_add(self.commit_to_present_ns()?)
    }
}

#[derive(Clone, Serialize)]
pub struct Report {
    pub transfer: Transfer,
    pub peak_shm: usize,
    pub chosen_latest: u64,
    pub copied_pixels: u64,
    pub repaired_pixels: u64,
    pub damage_pixels: u64,
    pub planning_ns: u64,
    pub native_finish_ns: u64,
    pub clock_id: Option<u32>,
    pub dispatches: u64,
    pub coalesced_updates: u64,
    pub marked_updates: u64,
    pub pointer: PointerTraffic,
    pub overflow: u64,
    pub measurement: Option<Period>,
    pub frames: Vec<Frame>,
}

#[derive(Clone, Default, Serialize)]
pub struct PointerTraffic {
    pub batches_with_motion: u64,
    pub motion_samples: u64,
    pub adjacent_motion_samples: u64,
    pub motion_while_raster_pending: u64,
}

impl PointerTraffic {
    fn record(&mut self, samples: impl Iterator<Item = bool>, raster_pending: bool) {
        let mut previous = false;
        let mut count = 0;
        for motion in samples {
            count += u64::from(motion);
            self.adjacent_motion_samples += u64::from(previous && motion);
            previous = motion;
        }
        self.motion_samples += count;
        self.batches_with_motion += u64::from(count != 0);
        if raster_pending {
            self.motion_while_raster_pending += count;
        }
    }
}

#[derive(Clone, Serialize)]
pub struct Period {
    pub elapsed_ns: u64,
    pub process_cpu_ns: u64,
    pub caller_cpu_ns: u64,
    pub dispatches: u64,
}

struct Counters {
    at: Instant,
    process_cpu: u64,
    caller_cpu: u64,
    dispatches: u64,
}

struct State {
    verify: bool,
    start: Instant,
    clock: Option<ClockId>,
    pending: Option<(u64, Instant)>,
    rendering: Option<(u64, Instant)>,
    measurement: Option<Counters>,
    report: Report,
}

#[derive(Clone)]
pub struct Capture(Rc<RefCell<State>>);

impl Default for Capture {
    fn default() -> Self {
        Self(Rc::new(RefCell::new(State {
            verify: false,
            start: Instant::now(),
            clock: None,
            pending: None,
            rendering: None,
            measurement: None,
            report: Report {
                transfer: Transfer::Current,
                peak_shm: 0,
                chosen_latest: 0,
                copied_pixels: 0,
                repaired_pixels: 0,
                damage_pixels: 0,
                planning_ns: 0,
                native_finish_ns: 0,
                clock_id: None,
                dispatches: 0,
                coalesced_updates: 0,
                marked_updates: 0,
                pointer: PointerTraffic::default(),
                overflow: 0,
                measurement: None,
                frames: Vec::with_capacity(MAX_FRAMES),
            },
        })))
    }
}

impl Capture {
    pub fn select_transfer(&self, policy: Transfer, verify: bool) {
        let mut state = self.0.borrow_mut();
        state.report.transfer = policy;
        state.verify = verify;
    }
    pub fn begin_measurement(&self) {
        let mut state = self.0.borrow_mut();
        state.measurement = Some(Counters {
            at: Instant::now(),
            process_cpu: clock_ns(ClockId::ProcessCPUTime),
            caller_cpu: clock_ns(ClockId::ThreadCPUTime),
            dispatches: state.report.dispatches,
        });
    }

    pub fn mark(&self, revision: u64, ready: Instant) {
        let mut state = self.0.borrow_mut();
        state.report.marked_updates += 1;
        if state.pending.replace((revision, ready)).is_some() {
            state.report.coalesced_updates += 1;
        }
    }

    pub fn report(&self) -> Report {
        let state = self.0.borrow();
        let measurement = state.measurement.as_ref().map(|start| Period {
            elapsed_ns: start.at.elapsed().as_nanos() as u64,
            process_cpu_ns: clock_ns(ClockId::ProcessCPUTime) - start.process_cpu,
            caller_cpu_ns: clock_ns(ClockId::ThreadCPUTime) - start.caller_cpu,
            dispatches: state.report.dispatches - start.dispatches,
        });
        let mut report = state.report.clone();
        report.measurement = measurement;
        report
    }

    fn prepared(&self) {
        let mut state = self.0.borrow_mut();
        // A second preparation without a submission supersedes a discarded frame.
        if let Some(update) = state.pending.take()
            && state.rendering.replace(update).is_some()
        {
            state.report.coalesced_updates += 1;
        }
    }

    fn submitted(&self, start: Instant, end: Instant) -> Option<usize> {
        let mut state = self.0.borrow_mut();
        let painted = state.rendering.take();
        if state.report.frames.len() == MAX_FRAMES {
            state.report.overflow += 1;
            return None;
        }
        let clock = state.clock.map(clock_ns);
        let origin = state.start;
        let relative =
            |instant: Instant| instant.saturating_duration_since(origin).as_nanos() as u64;
        let frame = Frame {
            revision: painted.map(|p| p.0),
            ready_ns: painted.map(|p| relative(p.1)),
            paint_start_ns: relative(start),
            paint_end_ns: relative(end),
            submitted_ns: relative(Instant::now()),
            submit_clock_ns: clock,
            presented_ns: None,
            refresh_ns: None,
            flags: None,
            discarded: false,
        };
        let id = state.report.frames.len();
        state.report.frames.push(frame);
        Some(id)
    }
}

fn clock_ns(clock: ClockId) -> u64 {
    let time = clock_gettime(clock);
    time.tv_sec as u64 * 1_000_000_000 + time.tv_nsec as u64
}

pub(super) struct Measurement {
    pub policy: Policy,
    pub transfer: Transfer,
    pub verify: bool,
    pub verify_direct: bool,
    capture: Capture,
    presentation: wp_presentation::WpPresentation,
    pending: usize,
}

impl Measurement {
    pub fn storage(&self, bytes: usize, latest: bool) {
        let mut s = self.capture.0.borrow_mut();
        s.report.peak_shm = s.report.peak_shm.max(bytes);
        s.report.chosen_latest += u64::from(latest);
    }
    pub fn work(&self, frame: &crate::presentation_buffers::mapped::Work, damage: u64) {
        let mut s = self.capture.0.borrow_mut();
        if s.measurement.is_none() {
            return;
        }
        s.report.copied_pixels += frame.copied;
        s.report.repaired_pixels += frame.repaired;
        s.report.damage_pixels += damage;
        s.report.planning_ns += frame.planning.as_nanos() as u64;
        s.report.native_finish_ns += frame.native_finish.as_nanos() as u64;
    }
    pub fn pointer_frame(
        &self,
        events: &[PointerEvent],
        surface: &wl_surface::WlSurface,
        raster_pending: bool,
    ) {
        let mut state = self.capture.0.borrow_mut();
        if state.measurement.is_some() {
            state.report.pointer.record(
                events.iter().map(|event| {
                    &event.surface == surface
                        && matches!(event.kind, PointerEventKind::Motion { .. })
                }),
                raster_pending,
            );
        }
    }

    pub fn prepared(&self) {
        self.capture.prepared();
    }

    pub fn bind(
        globals: &GlobalList,
        qh: &QueueHandle<Surface>,
        capture: Capture,
        policy: Policy,
    ) -> Result<Self, Box<dyn std::error::Error>> {
        let presentation = globals.bind(qh, 1..=2, ())?;
        let transfer = capture.0.borrow().report.transfer;
        let verify = capture.0.borrow().verify;
        Ok(Self {
            policy,
            transfer,
            verify,
            verify_direct: verify && std::env::var_os("RETINUE_VERIFY_DIRECT").is_some(),
            capture,
            presentation,
            pending: 0,
        })
    }

    pub fn submit(
        &mut self,
        surface: &wl_surface::WlSurface,
        qh: &QueueHandle<Surface>,
        start: Instant,
        end: Instant,
    ) {
        if let Some(id) = self.capture.submitted(start, end) {
            self.presentation.feedback(surface, qh, id);
            self.pending += 1;
        }
    }

    pub fn dispatched(&self) {
        self.capture.0.borrow_mut().report.dispatches += 1;
    }

    pub fn pending(&self) -> bool {
        self.pending != 0
    }
}

impl Dispatch<wp_presentation::WpPresentation, ()> for Surface {
    fn event(
        state: &mut Self,
        _: &wp_presentation::WpPresentation,
        event: wp_presentation::Event,
        _: &(),
        _: &Connection,
        _: &QueueHandle<Self>,
    ) {
        if let wp_presentation::Event::ClockId { clk_id } = event
            && let Some(measurement) = &state.measurement
        {
            let mut state = measurement.capture.0.borrow_mut();
            state.report.clock_id = Some(clk_id);
            state.clock = i32::try_from(clk_id)
                .ok()
                .and_then(|id| ClockId::try_from(id).ok());
        }
    }
}

impl Dispatch<wp_presentation_feedback::WpPresentationFeedback, usize> for Surface {
    fn event(
        state: &mut Self,
        _: &wp_presentation_feedback::WpPresentationFeedback,
        event: wp_presentation_feedback::Event,
        id: &usize,
        _: &Connection,
        _: &QueueHandle<Self>,
    ) {
        let Some(measurement) = &mut state.measurement else {
            return;
        };
        let mut state = measurement.capture.0.borrow_mut();
        let Some(frame) = state.report.frames.get_mut(*id) else {
            return;
        };
        match event {
            wp_presentation_feedback::Event::Presented {
                tv_sec_hi,
                tv_sec_lo,
                tv_nsec,
                refresh,
                flags,
                ..
            } => {
                let seconds = (u64::from(tv_sec_hi) << 32) | u64::from(tv_sec_lo);
                frame.presented_ns = seconds
                    .checked_mul(1_000_000_000)
                    .and_then(|ns| ns.checked_add(u64::from(tv_nsec)));
                frame.refresh_ns = Some(refresh);
                frame.flags = Some(flags.into());
                measurement.pending -= 1;
            }
            wp_presentation_feedback::Event::Discarded => {
                frame.discarded = true;
                measurement.pending -= 1;
            }
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pointer_runs_end_at_boundaries_and_frame_end() {
        let mut traffic = PointerTraffic::default();
        traffic.record([true, true, false, true].into_iter(), true);
        traffic.record([true, false].into_iter(), false);
        assert_eq!(traffic.motion_samples, 4);
        assert_eq!(traffic.batches_with_motion, 2);
        assert_eq!(traffic.adjacent_motion_samples, 1);
        assert_eq!(traffic.motion_while_raster_pending, 3);
    }

    #[test]
    fn polling_restores_previous_mapped_and_hidden_intervals() {
        assert_eq!(
            Policy::Polling.timeout(true, None),
            Some(Duration::from_millis(16))
        );
        assert_eq!(
            Policy::Polling.timeout(false, None),
            Some(Duration::from_millis(100))
        );
        assert_eq!(Policy::Deadlines.timeout(true, None), None);
        assert_eq!(
            Policy::Deadlines.timeout(true, Some(Duration::ZERO)),
            Some(Duration::ZERO)
        );
    }

    #[test]
    fn capture_counts_coalescing_without_mixing_clock_domains() {
        let capture = Capture::default();
        let ready = Instant::now();
        capture.mark(1, ready);
        capture.mark(2, ready);
        capture.prepared();
        capture.submitted(ready, ready + Duration::from_millis(2));
        let report = capture.report();
        assert_eq!(report.coalesced_updates, 1);
        let mut frame = report.frames[0].clone();
        assert_eq!(frame.revision, Some(2));
        assert_eq!(frame.ready_to_present_ns(), None);
        frame.submit_clock_ns = Some(100_000);
        frame.presented_ns = Some(150_000);
        assert_eq!(
            frame.ready_to_present_ns(),
            Some(frame.submitted_ns - frame.ready_ns.unwrap() + 50_000)
        );
        frame.presented_ns = Some(99_999);
        assert_eq!(frame.ready_to_present_ns(), None);
    }

    #[test]
    fn a_later_update_is_not_attributed_to_an_older_render_job() {
        let capture = Capture::default();
        let now = Instant::now();
        capture.mark(1, now);
        capture.prepared();
        capture.mark(2, now);
        capture.submitted(now, now);
        capture.prepared();
        capture.submitted(now, now);
        let report = capture.report();
        assert_eq!(report.coalesced_updates, 0);
        assert_eq!(report.frames[0].revision, Some(1));
        assert_eq!(report.frames[1].revision, Some(2));
    }

    #[test]
    fn discarded_work_is_retried_unless_a_new_revision_supersedes_it() {
        let capture = Capture::default();
        let now = Instant::now();
        capture.mark(1, now);
        capture.prepared();
        capture.prepared();
        capture.submitted(now, now);
        capture.mark(2, now);
        capture.prepared();
        capture.mark(3, now);
        capture.prepared();
        capture.submitted(now, now);
        let report = capture.report();
        assert_eq!(report.coalesced_updates, 1);
        assert_eq!(report.frames[0].revision, Some(1));
        assert_eq!(report.frames[1].revision, Some(3));
    }

    #[test]
    fn trace_storage_is_bounded() {
        let capture = Capture::default();
        let now = Instant::now();
        for _ in 0..MAX_FRAMES {
            assert!(capture.submitted(now, now).is_some());
        }
        assert_eq!(capture.submitted(now, now), None);
        assert_eq!(capture.report().overflow, 1);
    }

    #[test]
    fn measured_period_excludes_warmup_dispatches() {
        let capture = Capture::default();
        capture.0.borrow_mut().report.dispatches = 100;
        capture.begin_measurement();
        capture.0.borrow_mut().report.dispatches += 3;
        assert_eq!(capture.report().measurement.unwrap().dispatches, 3);
        assert_eq!(capture.report().dispatches, 103);
    }
}
