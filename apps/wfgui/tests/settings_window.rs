#[path = "support/pixel.rs"]
mod pixel;
#[path = "support/pointer.rs"]
mod pointer;
#[path = "support/scroll.rs"]
mod scroll;
use std::{
    process::{Child, Command},
    time::{Duration, Instant},
};

struct App(Child);
impl Drop for App {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}
fn observe(probe: &mut pixel::Probe, app: &mut App, at: (i32, i32), expected: [u8; 3], what: &str) {
    let start = Instant::now();
    loop {
        let rgb = probe.pixel(at.0, at.1);
        if rgb
            .into_iter()
            .zip(expected)
            .all(|(v, e)| v.abs_diff(e) <= 1)
        {
            return;
        }
        assert!(app.0.try_wait().unwrap().is_none(), "GUI exited: {what}");
        assert!(
            start.elapsed() < Duration::from_secs(3),
            "{what}: {rgb:?}, expected {expected:?}"
        );
    }
}

#[test]
#[ignore = "requires the private headless Wayland window runner"]
fn settings_normal_window() {
    let pointer = pointer::Pointer::headless();
    let mut probe = pixel::Probe::new();
    let size = (1280, 720);
    let click = |x, y| {
        pointer.position(x, y, size);
        pointer.click();
    };
    {
        let mut cmd = Command::new(env!("CARGO_BIN_EXE_wfgui"));
        cmd.args(["--fixture", "--page", "settings", "--ui-scale", "120"]);
        let mut app = App(cmd.spawn().unwrap());
        observe(
            &mut probe,
            &mut app,
            (1000, 240),
            [32, 40, 62],
            "Settings group",
        );
        for _ in 0..3 {
            click(1178, 515);
            observe(
                &mut probe,
                &mut app,
                (1000, 240),
                [11, 13, 21],
                "dialog dims group",
            );
            click(790, 456);
            observe(
                &mut probe,
                &mut app,
                (1000, 240),
                [32, 40, 62],
                "cancel restores group",
            );
        }
        click(82, 210);
        observe(
            &mut probe,
            &mut app,
            (175, 211),
            [216, 219, 234],
            "Foundry selected",
        );
        click(82, 681);
        observe(
            &mut probe,
            &mut app,
            (175, 680),
            [216, 219, 234],
            "Settings selected again",
        );
        click(1178, 515);
        observe(
            &mut probe,
            &mut app,
            (1000, 240),
            [11, 13, 21],
            "new visit accepts input",
        );
    }
}

// Measure output observed by another Wayland client, not native issue time.
// Alternate fresh processes in each block; the compositor cadence is part of this test.
#[test]
#[ignore = "measurement, not a correctness gate"]
fn settings_window_benchmark() {
    let pointer = pointer::Pointer::headless();
    let mut probe = pixel::Probe::new();
    let output = std::env::var_os("FRAME_RESULTS").expect("give a path for raw measurements");
    let stock = std::env::var_os("FRAME_CONTROL").expect("give a frozen release executable");
    let binary = std::env::var_os("FRAME_BINARY").expect("give the candidate release executable");
    let digest = |file: &std::ffi::OsStr| {
        let result = Command::new("sha256sum").arg(file).output().unwrap();
        assert!(result.status.success());
        String::from_utf8(result.stdout)
            .unwrap()
            .split_whitespace()
            .next()
            .unwrap()
            .to_owned()
    };
    let hashes = [digest(&stock), digest(&binary)];
    assert_ne!(
        hashes[0], hashes[1],
        "the control must be a different build"
    );
    let hz: u64 = String::from_utf8(
        Command::new("getconf")
            .arg("CLK_TCK")
            .output()
            .unwrap()
            .stdout,
    )
    .unwrap()
    .trim()
    .parse()
    .unwrap();
    let usage = |app: &App| {
        let stat = std::fs::read_to_string(format!("/proc/{}/stat", app.0.id())).unwrap();
        let mut fields = stat
            .rsplit_once(") ")
            .unwrap()
            .1
            .split_whitespace()
            .skip(11);
        let user: u64 = fields.next().unwrap().parse().unwrap();
        let sys: u64 = fields.next().unwrap().parse().unwrap();
        1000. * (user + sys) as f64 / hz as f64
    };
    let pss = |app: &App| -> u64 {
        std::fs::read_to_string(format!("/proc/{}/smaps_rollup", app.0.id()))
            .unwrap()
            .lines()
            .find_map(|l| l.strip_prefix("Pss:"))
            .unwrap()
            .split_whitespace()
            .next()
            .unwrap()
            .parse()
            .unwrap()
    };
    let mut runs = Vec::new();
    for block in 0..12 {
        for scale in if block % 2 == 0 {
            [100, 120]
        } else {
            [120, 100]
        } {
            for index in 0..2 {
                let (mode, executable) =
                    [("stock", &stock), ("candidate", &binary)][(block + index) % 2];
                let (clear, cancel, sample) = if scale == 100 {
                    ((787, 430), (562, 441), (600, 180))
                } else {
                    ((1178, 515), (790, 456), (1000, 240))
                };
                let mut cmd = Command::new(executable);
                cmd.args([
                    "--fixture",
                    "--page",
                    "settings",
                    "--ui-scale",
                    &scale.to_string(),
                ]);
                // Do not mistake the previous process's final buffer for the new first frame.
                observe_clear(&mut probe, sample);
                let start = Instant::now();
                let mut app = App(cmd.spawn().unwrap());
                observe(&mut probe, &mut app, sample, [32, 40, 62], "initial frame");
                let open_us = start.elapsed().as_micros() as u64;
                let start_cpu = usage(&app);
                let mut actions = Vec::new();
                for _ in 0..8 {
                    for (pos, color) in [(clear, [11, 13, 21]), (cancel, [32, 40, 62])] {
                        let started = Instant::now();
                        pointer.position(pos.0, pos.1, (1280, 720));
                        pointer.click();
                        observe(&mut probe, &mut app, sample, color, "modal transition");
                        actions.push(started.elapsed().as_micros() as u64);
                    }
                }
                runs.push(serde_json::json!({"block":block,"scale":scale,"mode":mode,"first_visible_us":open_us,"action_visible_us":actions,"cpu_ms_for_16_actions":usage(&app)-start_cpu,"pss_kib":pss(&app)}));
            }
        }
    }
    std::fs::write(
        output,
        serde_json::to_vec(&serde_json::json!({"schema":2,"binary_sha256":{"stock":hashes[0],"candidate":hashes[1]},"clk_tck":hz,"output_size":[1280,720],"runs":runs})).unwrap(),
    )
    .unwrap();
}
fn observe_clear(probe: &mut pixel::Probe, sample: (i32, i32)) {
    let start = Instant::now();
    while probe.pixel(sample.0, sample.1) == [32, 40, 62] {
        assert!(
            start.elapsed() < Duration::from_secs(3),
            "old window still visible"
        );
    }
}
