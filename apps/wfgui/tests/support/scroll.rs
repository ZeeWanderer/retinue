use super::{App, Command, Duration, Instant, pixel::Probe, pointer::Pointer};

fn settled(probe: &mut Probe, app: &mut App) -> Vec<u8> {
    let start = Instant::now();
    let mut prev = probe.grid_sample();
    let mut since = Instant::now();
    loop {
        let next = probe.grid_sample();
        if next != prev {
            prev = next;
            since = Instant::now();
        } else if since.elapsed() >= Duration::from_millis(120) {
            return prev;
        }
        assert!(app.0.try_wait().unwrap().is_none());
        assert!(
            start.elapsed() < Duration::from_secs(3),
            "grid did not settle"
        );
    }
}

#[test]
#[ignore = "paired external observation; requires a private headless compositor"]
fn foundry_window_scroll() {
    paired(false)
}

#[test]
#[ignore = "sustained input and visible output under a private headless compositor"]
fn foundry_window_burst() {
    paired(true)
}

fn cpu_ticks(pid: u32) -> u64 {
    let stat = std::fs::read_to_string(format!("/proc/{pid}/stat")).unwrap();
    let fields = stat.rsplit_once(')').unwrap().1.split_whitespace();
    fields
        .skip(11)
        .take(2)
        .map(|v| v.parse::<u64>().unwrap())
        .sum()
}

fn resident_kib(pid: u32) -> serde_json::Value {
    let status = std::fs::read_to_string(format!("/proc/{pid}/status")).unwrap();
    let kib = |field| {
        status
            .lines()
            .find_map(|line| {
                let (name, size) = line.split_once(':')?;
                (name == field).then(|| size.trim().strip_suffix(" kB")?.parse::<u64>().ok())?
            })
            .expect("Linux process memory field in KiB")
    };
    serde_json::json!({"rss":kib("VmRSS"),"anonymous":kib("RssAnon"),"lifetime_peak_rss":kib("VmHWM")})
}

// perf record --clockid mono uses this clock, including across processes.
fn monotonic_ns() -> u64 {
    let t = rustix::time::clock_gettime(rustix::time::ClockId::Monotonic);
    t.tv_sec as u64 * 1_000_000_000 + t.tv_nsec as u64
}

fn burst(probe: &mut Probe, app: &mut App) -> serde_json::Value {
    let mut changed = Vec::new();
    let mut samples = 0;
    // Input and sampling are independent: a late compositor must not throttle
    // the stimulus. Report actual event times rather than assuming 60 Hz.
    let (begin, go) = std::sync::mpsc::sync_channel(0);
    let (connected, ready) = std::sync::mpsc::sync_channel(0);
    let sender = std::thread::spawn(move || {
        let ptr = Pointer::headless();
        ptr.position(730, 480, (1280, 720));
        connected.send(()).unwrap();
        let start: Instant = go.recv().unwrap();
        (0..96)
            .map(|i| {
                std::thread::sleep(
                    (start + Duration::from_micros(i * 1_000_000 / 60))
                        .saturating_duration_since(Instant::now()),
                );
                ptr.wheel(if i / 4 % 2 == 0 { 1 } else { -1 });
                start.elapsed().as_micros() as u64
            })
            .collect::<Vec<_>>()
    });
    ready.recv().unwrap();
    let mut last = settled(probe, app);
    let before = resident_kib(app.0.id());
    let initial = cpu_ticks(app.0.id());
    let start = Instant::now();
    let since = monotonic_ns();
    begin.send(start).unwrap();
    while !sender.is_finished() {
        let next = probe.grid_sample();
        if next != last {
            changed.push(start.elapsed().as_micros() as u64);
            last = next;
        }
        samples += 1;
    }
    let until = monotonic_ns();
    let elapsed = start.elapsed();
    let cpu = cpu_ticks(app.0.id()) - initial;
    let after = resident_kib(app.0.id());
    let sends = sender.join().unwrap();
    assert!(
        changed.len() > 1,
        "wheel burst produced no sustained visible motion"
    );
    serde_json::json!({"input_us":sends, "observed_grid_change_us":changed,
        "client_pid":app.0.id(), "monotonic_ns":[since,until],
        "completed_samples":samples, "elapsed_us":elapsed.as_micros(), "client_cpu_ticks":cpu,
        "client_resident_kib":{"before":before,"after":after}})
}

fn paired(sustained: bool) {
    let binaries = ["FRAME_CONTROL", "FRAME_BINARY"].map(|key| std::env::var_os(key).unwrap());
    let hashes = binaries.each_ref().map(|bin| {
        let out = Command::new("sha256sum").arg(bin).output().unwrap();
        assert!(out.status.success());
        String::from_utf8(out.stdout)
            .unwrap()
            .split_whitespace()
            .next()
            .unwrap()
            .to_owned()
    });
    assert_ne!(hashes[0], hashes[1]);
    let ptr = Pointer::headless();
    let mut probe = Probe::new();
    let mut runs = vec![];
    for block in 0..6 {
        for scale in if block % 2 == 0 {
            [100, 120]
        } else {
            [120, 100]
        } {
            for order in 0..2 {
                let side = (block + order) % 2;
                let background = probe.grid_sample();
                let mut app = App(Command::new(&binaries[side])
                    .args([
                        "--fixture",
                        "--page",
                        "foundry",
                        "--ui-scale",
                        &scale.to_string(),
                    ])
                    .spawn()
                    .unwrap());
                let start = Instant::now();
                while probe.grid_sample() == background {
                    assert!(
                        start.elapsed() < Duration::from_secs(3),
                        "no Foundry window"
                    );
                }
                ptr.position(730, 480, (1280, 720));
                let mut run = serde_json::json!({"block":block,"scale":scale,"side":side});
                if sustained {
                    run["burst"] = burst(&mut probe, &mut app);
                } else {
                    let mut actions = Vec::new();
                    for steps in [2, 2, -2, -2, 2, 2, -2, -2] {
                        let before = settled(&mut probe, &mut app);
                        let t = Instant::now();
                        ptr.wheel(steps);
                        while probe.grid_sample() == before {
                            assert!(
                                t.elapsed() < Duration::from_secs(2),
                                "no visible scroll at {scale}% after {steps} steps"
                            );
                        }
                        actions.push(t.elapsed().as_micros() as u64);
                    }
                    run["wheel_to_first_changed_sample_us"] = serde_json::json!(actions);
                }
                runs.push(run);
                drop(app);
                let start = Instant::now();
                while probe.grid_sample() != background {
                    assert!(
                        start.elapsed() < Duration::from_secs(3),
                        "old window still visible"
                    );
                }
            }
        }
    }
    let clock = Command::new("getconf").arg("CLK_TCK").output().unwrap();
    assert!(clock.status.success());
    let hz: u64 = std::str::from_utf8(&clock.stdout)
        .unwrap()
        .trim()
        .parse()
        .unwrap();
    std::fs::write(std::env::var_os("FRAME_RESULTS").unwrap(), serde_json::to_vec(&serde_json::json!({
        "schema":1,"binary_sha256":hashes,"sides":["control","candidate"],"output":[1280,720],"fixture":"foundry","runs":runs,"cpu_ticks_per_second":hz,
        "workload":if sustained {"sustained-wheel"} else {"isolated-wheel"}
    })).unwrap()).unwrap();
}
