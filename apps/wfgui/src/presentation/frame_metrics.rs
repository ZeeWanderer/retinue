//! One opt-in test per process. Take resource readings before dropping the UI.
use rustix::time::{ClockId, clock_gettime};
use serde::Serialize;
use serde_json::json;
use std::{env, fs};

fn kib(file: &str, key: &str) -> u64 {
    fs::read_to_string(file)
        .unwrap()
        .lines()
        .find_map(|line| {
            line.strip_prefix(key)?
                .split_whitespace()
                .next()?
                .parse()
                .ok()
        })
        .expect("Linux process memory metric")
}
fn cpu() -> u64 {
    let t = clock_gettime(ClockId::ProcessCPUTime);
    t.tv_sec as u64 * 1_000_000_000 + t.tv_nsec as u64
}
pub(super) fn block<T: Serialize>(run: impl FnOnce(&str, f32, &str, &mut dyn FnMut()) -> T) {
    assert!(!cfg!(debug_assertions), "use a release test executable");
    let path = env::var("FRAME_LAB_PATH").unwrap();
    let scale: u32 = env::var("FRAME_LAB_SCALE").unwrap().parse().unwrap();
    let event = env::var("FRAME_LAB_CASE").unwrap();
    let initial = kib("/proc/self/smaps_rollup", "Pss:");
    let mut live = None;
    let start = cpu();
    let samples = run(&path, scale as f32 / 100., &event, &mut || {
        let used = cpu() - start;
        assert!(
            live.replace((
                used,
                kib("/proc/self/smaps_rollup", "Pss:"),
                kib("/proc/self/status", "VmHWM:")
            ))
            .is_none()
        );
    });
    let (cpu_ns, pss_kib, peak_rss_kib) = live.expect("missing live measurement");
    let report = json!({"path":path,"scale_pct":scale,"case":event,"cpu_ns":cpu_ns,
        "initial_pss_kib":initial,"live_pss_kib":pss_kib,"peak_rss_kib":peak_rss_kib,"samples":samples});
    fs::write(
        env::var_os("FRAME_LAB_REPORT").unwrap(),
        serde_json::to_vec(&report).unwrap(),
    )
    .unwrap();
}
