#[allow(dead_code)]
#[path = "../../../../tools/benchmarks/support.rs"]
mod bench;
mod model;
#[path = "../support/offscreen.rs"]
mod offscreen;

use clap::Parser;
use model::{BACKGROUND, Demo};
use retinue_render::{
    damage::Damage,
    painter::{render_thread_budget, straight_rgba},
};
use retinue_ui::{
    desktop,
    desktop::{
        Application, SceneRequest,
        accesskit::{Action, ActionRequest, Node, NodeId, Role, TreeInfo, TreeUpdate},
        winit::{
            dpi::LogicalSize,
            event::{ElementState, MouseButton, MouseScrollDelta, WindowEvent},
            keyboard::{Key, NamedKey},
            window::{Window, WindowAttributes},
        },
    },
    scene::RecordingMode,
};
use serde_json::{Value, json};
use std::{
    fs,
    path::PathBuf,
    time::{Duration, Instant},
};

#[derive(Parser)]
struct Args {
    #[arg(long)]
    capture: bool,
    #[arg(long)]
    benchmark: bool,
    #[arg(long, default_value = "research/retinue/ui-views")]
    output: PathBuf,
    #[arg(long, default_value_t = 1.0)]
    scale: f32,
}

fn geometry(demo: &Demo) -> Value {
    json!({
        "scale": demo.scale, "size": demo.size,
        "stats": { "nodes": demo.view.scene().stats.nodes, "layout_computations": demo.view.scene().stats.layout_computations, "recordings": demo.view.scene().stats.recordings, "visible_chunks": demo.view.scene().stats.visible_chunks },
        "declaration": {
            "items_created":demo.work.instances_mounted,
            "owners_evaluated":demo.work.owners_evaluated,
            "bindings_emitted":demo.work.bindings_emitted,
            "item_count":model::ITEM_COUNT,
        },
        "nodes": demo.view.scene().geometry().iter().map(|node| json!({
            "key":node.key.value, "scope":node.key.namespace, "layout":[node.layout.x,node.layout.y,node.layout.width,node.layout.height],
            "paint":[node.paint.x,node.paint.y,node.paint.width,node.paint.height],
            "hit":[node.hit.x,node.hit.y,node.hit.width,node.hit.height], "interactive":node.interactive,
        })).collect::<Vec<_>>()
    })
}

fn capture(args: &Args) -> Result<(), Box<dyn std::error::Error>> {
    fs::create_dir_all(&args.output)?;
    for scale in [1.0, 1.25, 2.0] {
        let mut demo = Demo::new(scale);
        let mut renderer =
            offscreen::Offscreen::new((render_thread_budget(4).get() as usize).try_into()?);
        let now = Instant::now();
        demo.update(now, RecordingMode::Retained);
        demo.selected.set(11);
        for (name, elapsed) in [("initial", 0), ("transition", 85), ("selected", 170)] {
            demo.update(
                now + Duration::from_millis(elapsed),
                RecordingMode::Retained,
            );
            for tab in 10..=13 {
                let rect = demo.view.named_bounds(tab.into())?.unwrap().hit;
                let center = (
                    (rect.x + rect.width / 2) as f64,
                    (rect.y + rect.height / 2) as f64,
                );
                let hit = demo
                    .view
                    .scene()
                    .hit_test(center)
                    .and_then(|key| demo.view.enclosing_name(key));
                assert_eq!(hit, Some(tab.into()), "tab hit at {scale}/{name}");
            }
            let scene = renderer.resolve(demo.view.scene().frame())?;
            let pixels = renderer.draw(
                &scene,
                vec![0; demo.size.0 as usize * demo.size.1 as usize * 4],
                demo.size,
                Damage::Full,
                BACKGROUND,
            )?;
            let stem = format!("views-{}-{name}", (scale * 100.0) as u32);
            let image = straight_rgba(&pixels, demo.size.0, demo.size.1)?;
            image.save(args.output.join(format!("{stem}.png")))?;
            if name == "selected" {
                for (key, group) in [
                    (retinue_ui::Key::new("card", 0), "card"),
                    (2.into(), "tabs"),
                ] {
                    let rect = demo.view.named_bounds(key).unwrap().unwrap().hit;
                    retinue_render::image::imageops::crop_imm(
                        &image,
                        rect.x,
                        rect.y,
                        rect.width,
                        rect.height,
                    )
                    .to_image()
                    .save(
                        args.output
                            .join(format!("views-{}-{group}.png", (scale * 100.0) as u32)),
                    )?;
                }
            }
            fs::write(
                args.output.join(format!("{stem}.json")),
                serde_json::to_vec_pretty(&geometry(&demo))?,
            )?;
        }
    }
    Ok(())
}

fn benchmark() {
    let mut cases = Vec::new();
    for scale in [1.0, 1.25, 2.0] {
        for workload in ["scroll", "counter"] {
            for mode in ["rebuild-full", "retained-full", "retained-damage"] {
                let name = format!("{workload}-{mode}-{}", (scale * 100.0) as u32);
                let size = ((960.0 * scale) as u32, (680.0 * scale) as u32);
                let now = Instant::now();
                cases.push(bench::measure(
                    &name,
                    size,
                    scale,
                    || {
                        (
                            Demo::new(scale),
                            offscreen::Offscreen::new(
                                (bench::render_threads().get() as usize).try_into().unwrap(),
                            ),
                            vec![0; size.0 as usize * size.1 as usize * 4],
                            Vec::new(),
                        )
                    },
                    |(demo, renderer, pixels, stages), index| {
                        if workload == "scroll" {
                            demo.scroll = (index % 100) as f32 * 3.0;
                        }
                        demo.counter = 2 + index as u32 % 4;
                        demo.replacement = index % 40 >= 20;

                        let start = Instant::now();
                        let damage = demo.update(
                            now,
                            if mode == "rebuild-full" {
                                RecordingMode::Always
                            } else {
                                RecordingMode::Retained
                            },
                        );
                        let update = start.elapsed().as_nanos() as u64;
                        let start = Instant::now();
                        let scene = renderer.resolve(demo.view.scene().frame()).unwrap();
                        let prepare = start.elapsed().as_nanos() as u64;
                        let start = Instant::now();
                        let damage = if mode == "retained-damage" {
                            damage
                        } else {
                            Damage::Full
                        };
                        *pixels = renderer
                            .draw(&scene, std::mem::take(pixels), size, damage, BACKGROUND)
                            .unwrap();
                        stages.push([update, prepare, start.elapsed().as_nanos() as u64]);
                    },
                    |(demo, _, _, stages)| json!({"geometry":geometry(&demo),"stages_ns":stages}),
                ));
            }
        }
    }
    bench::report_with_scope(
        "views",
        cases,
        "Shared view demo only. Headless update, preparation and queued painting including completion. No presentation, game impact or whole-GUI before/after claim. Rebuild recreates each frame. Retained-full changes only declaration retention; retained-damage also repairs only changed pixels. Stages are update, lowering and physical issue through completion. Stage timings include warmup; frame distribution excludes it.",
    );
}

struct App {
    products: retinue_frame::sections::SurfaceProducts,
    demo: Demo,
    host: retinue_render::RenderHost,
    cursor: (f64, f64),
    focus: u64,
    started: Instant,
    arrived: bool,
}

impl App {
    fn refresh(&mut self, now: Instant) -> Damage {
        self.demo.update(now, RecordingMode::Retained)
    }
}

impl Application for App {
    type Message = ();

    fn attributes(&self) -> WindowAttributes {
        Window::default_attributes()
            .with_title("Retinue view demo")
            .with_inner_size(LogicalSize::new(self.demo.size.0, self.demo.size.1))
            .with_min_inner_size(LogicalSize::new(640, 480))
    }
    fn resize(&mut self, size: (u32, u32), _: f64) {
        self.demo.size = size;
        self.refresh(Instant::now());
    }
    fn event(&mut self, event: &WindowEvent, _: &Window) -> SceneRequest {
        let now = Instant::now();
        match event {
            WindowEvent::CursorMoved { position, .. } => {
                self.cursor = (position.x, position.y);
                return SceneRequest::Idle;
            }
            WindowEvent::MouseInput {
                state: ElementState::Pressed,
                button: MouseButton::Left,
                ..
            } => {
                if let Some(key @ 10..=13) = self
                    .demo
                    .view
                    .scene()
                    .hit_test(self.cursor)
                    .and_then(|key| self.demo.view.enclosing_name(key))
                    .map(|key| key.value)
                {
                    self.focus = key;
                    self.demo.selected.set(key);
                }
            }
            WindowEvent::MouseWheel { delta, .. } => self.demo.scroll_by(match delta {
                MouseScrollDelta::LineDelta(_, y) => -y * 48.0,
                MouseScrollDelta::PixelDelta(p) => -p.y as f32 / self.demo.scale,
            }),
            WindowEvent::KeyboardInput { event, .. } if event.state == ElementState::Pressed => {
                match &event.logical_key {
                    Key::Named(NamedKey::Tab) | Key::Named(NamedKey::ArrowRight) => {
                        self.focus = 10 + (self.focus - 9) % 4;
                        self.demo.selected.set(self.focus);
                    }
                    Key::Named(NamedKey::ArrowLeft) => {
                        self.focus = 10 + (self.focus - 10 + 3) % 4;
                        self.demo.selected.set(self.focus);
                    }
                    Key::Named(NamedKey::Space) => self.demo.counter += 1,
                    Key::Character(key) if key == "r" => {
                        self.demo.replacement = !self.demo.replacement
                    }
                    _ => return SceneRequest::Idle,
                }
            }
            _ => return SceneRequest::Idle,
        }
        SceneRequest::when(self.refresh(now) != Damage::None)
    }
    fn message(&mut self, _: ()) -> SceneRequest {
        SceneRequest::Idle
    }
    fn frame_program(
        &self,
        db: &mut retinue_ui::lowering::programs::Programs,
    ) -> retinue_ui::lowering::programs::Output {
        db.leaf(self.demo.view.scene().frame())
    }
    fn surface_products(&self) -> &retinue_frame::sections::SurfaceProducts {
        &self.products
    }
    fn render_host(&self) -> retinue_render::RenderHost {
        self.host.clone()
    }
    fn background(&self) -> [u8; 4] {
        BACKGROUND.bgra()
    }
    fn accessibility(&self) -> TreeUpdate {
        let mut nodes = Vec::new();
        for geometry in self
            .demo
            .view
            .named_geometry()
            .into_iter()
            .filter(|g| g.interactive && (10..=13).contains(&g.key.value))
        {
            let key = geometry.key;
            let mut node = Node::new(Role::Button);
            node.set_label(
                ["Warframes", "Primary", "Secondary", "Melee"][(key.value - 10) as usize],
            );
            node.add_action(Action::Click);
            node.set_bounds(desktop::accesskit::Rect {
                x0: geometry.hit.x as f64,
                y0: geometry.hit.y as f64,
                x1: (geometry.hit.x + geometry.hit.width) as f64,
                y1: (geometry.hit.y + geometry.hit.height) as f64,
            });
            nodes.push((NodeId(key.value), node));
        }
        let mut root = Node::new(Role::Window);
        root.set_children(nodes.iter().map(|(id, _)| *id).collect::<Vec<_>>());
        nodes.push((NodeId(1), root));
        TreeUpdate {
            nodes,
            tree: Some(TreeInfo::new(NodeId(1))),
            focus: NodeId(self.focus),
            tree_id: desktop::accesskit::TreeId::ROOT,
        }
    }
    fn access(&mut self, request: ActionRequest, _: &Window) -> SceneRequest {
        if request.action == Action::Click && (10..=13).contains(&request.target_node.0) {
            self.focus = request.target_node.0;
            self.demo.selected.set(self.focus);
            SceneRequest::when(self.refresh(Instant::now()) != Damage::None)
        } else {
            SceneRequest::Idle
        }
    }
    fn tick(&mut self, now: Instant) -> SceneRequest {
        if !self.arrived && now >= self.started + Duration::from_secs(2) {
            self.arrived = true;
            self.demo.replacement = true;
        }
        SceneRequest::when(self.refresh(now) != Damage::None)
    }
    fn deadline(&self) -> Option<Instant> {
        let motion = self.demo.view.next_deadline();
        if self.arrived {
            motion
        } else {
            Some(motion.map_or(self.started + Duration::from_secs(2), |at| {
                at.min(self.started + Duration::from_secs(2))
            }))
        }
    }
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args = Args::parse();
    if !args.scale.is_finite() || !(0.5..=3.0).contains(&args.scale) {
        return Err("scale must be 0.5..3".into());
    }
    if args.capture || args.benchmark {
        capture(&args)?;
        if args.benchmark {
            benchmark();
        }
        println!("{}", args.output.display());
    } else {
        desktop::run(
            move |_| {
                let mut app = App {
                    products: Default::default(),
                    demo: Demo::new(args.scale),
                    host: retinue_render::RenderHost::new(retinue_render::HostPolicy::desktop()),
                    cursor: (0.0, 0.0),
                    focus: 10,
                    started: Instant::now(),
                    arrived: false,
                };
                app.refresh(Instant::now());
                Ok(app)
            },
            desktop::Options {
                capture: None,
                exit_after_capture: false,
            },
        )?;
    }
    Ok(())
}
