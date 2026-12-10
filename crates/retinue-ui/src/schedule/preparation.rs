#[derive(Default)]
enum Phase {
    #[default]
    Idle,
    Waiting,
    Resuming,
}

/// Input and clocks request a new scene. They do not establish pixel damage.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SceneRequest {
    Idle,
    Resolve,
}
impl SceneRequest {
    pub fn when(changed: bool) -> Self {
        if changed { Self::Resolve } else { Self::Idle }
    }
}

#[derive(Default)]
pub(crate) struct FramePreparation {
    phase: Phase,
    requested: bool,
}
impl FramePreparation {
    pub fn waiting(&self) -> bool {
        matches!(self.phase, Phase::Waiting)
    }
    pub fn ready(&self) -> bool {
        matches!(self.phase, Phase::Resuming) || (self.requested && self.can_sample())
    }
    pub fn can_sample(&self) -> bool {
        matches!(self.phase, Phase::Idle)
    }
    pub fn request(&mut self, request: SceneRequest) {
        self.requested |= request == SceneRequest::Resolve;
    }
    pub fn start(&mut self) {
        if self.can_sample() {
            self.requested = false;
        }
    }
    pub fn pending(&mut self) {
        self.phase = Phase::Waiting;
    }
    pub fn wake(&mut self) {
        self.phase = Phase::Resuming;
    }
    pub fn finish(&mut self) {
        self.phase = Phase::Idle;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn scene_requests_coalesce_without_losing_input_during_an_unfinished_sample() {
        let mut frame = FramePreparation::default();
        frame.request(SceneRequest::Resolve);
        frame.request(SceneRequest::Idle);
        assert!(frame.ready());
        frame.start();
        frame.pending();
        frame.request(SceneRequest::Resolve);
        assert!(!frame.ready());
        frame.wake();
        frame.start();
        frame.finish();
        assert!(frame.ready());
        frame.start();
        frame.finish();
        assert!(!frame.ready());
    }

    #[test]
    fn completion_resumes_the_same_sample_instead_of_restarting_its_animation() {
        let mut frame = FramePreparation::default();
        assert!(frame.can_sample());
        frame.pending();
        assert!(frame.waiting());
        assert!(!frame.can_sample());
        frame.wake();
        assert!(!frame.waiting());
        assert!(frame.ready());
        assert!(!frame.can_sample());
        frame.pending();
        frame.wake();
        frame.finish();
        assert!(frame.can_sample());
        assert!(!frame.ready());
    }

    #[test]
    fn work_started_by_input_can_wake_a_host_before_its_first_preparation_poll() {
        let mut frame = FramePreparation::default();
        frame.wake();
        frame.wake();
        assert!(frame.ready());
        assert!(!frame.can_sample());
        frame.finish();
        assert!(frame.can_sample());
    }
}
