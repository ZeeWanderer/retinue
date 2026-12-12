use super::{Command, paint::Pixels};
use crate::resources::ResourceId;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum ResourceRead {
    Image(ResourceId),
    Font(ResourceId),
    OutlineFont(u64, u32),
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Effects {
    pub writes: Pixels,
    pub reads: Pixels,
    pub barrier: bool,
}

impl Effects {
    pub fn independent(self, other: Self) -> bool {
        !self.barrier
            && !other.barrier
            && self.writes.intersection(other.writes).is_empty()
            && self.reads.intersection(other.writes).is_empty()
            && other.reads.intersection(self.writes).is_empty()
    }

    fn union(self, other: Self) -> Self {
        Self {
            writes: self.writes.union(other.writes),
            reads: self.reads.union(other.reads),
            barrier: self.barrier || other.barrier,
        }
    }
}

#[derive(Clone, Debug)]
pub struct Analysis {
    pub effects: Effects,
    /// Can replay into one destination without reading a slot or isolated source.
    pub direct: bool,
    pub resources: Vec<ResourceRead>,
    pub operations: usize,
    pub retained_bytes: usize,
}

impl Analysis {
    pub(super) fn new(commands: &[Command], scale: f32) -> Self {
        let mut resources = Vec::new();
        let mut operations = 0;
        let mut direct = true;
        let effects = commands
            .iter()
            .map(|c| analyze(c, scale, &mut resources, &mut operations, &mut direct))
            .fold(Effects::default(), Effects::union);
        resources.sort_unstable();
        resources.dedup();
        Self {
            effects,
            direct,
            resources,
            operations,
            retained_bytes: commands.iter().map(Command::retained_bytes).sum(),
        }
    }
}

fn analyze(
    command: &Command,
    scale: f32,
    resources: &mut Vec<ResourceRead>,
    operations: &mut usize,
    direct: &mut bool,
) -> Effects {
    *operations += 1;
    match command {
        Command::Composite { group, .. } => {
            *direct = false;
            let analysis = group.program.analysis();
            resources.extend(&analysis.resources);
            let writes = group.program.logical_bounds().pixels(scale);
            Effects {
                writes,
                reads: writes,
                ..Default::default()
            }
        }
        Command::Fragment { program, .. } => {
            let analysis = program.analysis();
            *direct &= analysis.direct;
            resources.extend(&analysis.resources);
            *operations += analysis.operations;
            analysis.effects
        }
        Command::Translate { offset, commands } => {
            let effects = commands
                .iter()
                .map(|c| analyze(c, scale, resources, operations, direct))
                .fold(Effects::default(), Effects::union);
            let delta = (
                (offset.0 * scale).round() as i32,
                (offset.1 * scale).round() as i32,
            );
            Effects {
                writes: effects.writes.translated(delta),
                reads: effects.reads.translated(delta),
                ..effects
            }
        }
        Command::Clip { bounds, commands } => {
            let effects = commands
                .iter()
                .map(|c| analyze(c, scale, resources, operations, direct))
                .fold(Effects::default(), Effects::union);
            let clip = bounds.pixels(scale);
            Effects {
                writes: effects.writes.intersection(clip),
                reads: effects.reads.intersection(clip),
                ..effects
            }
        }
        _ => {
            *direct &= !matches!(
                command,
                Command::External { .. } | Command::InsetShadow { .. }
            );
            match command {
                Command::Image { image, .. } => resources.push(ResourceRead::Image(image.id())),
                Command::GlyphRun { run, .. } => {
                    let (bytes, index) = run.font().identity();
                    resources.push(ResourceRead::OutlineFont(bytes, index));
                }
                _ => {}
            }
            let writes = command.bounds().pixels(scale);
            let opaque = matches!(command, Command::Fill { radius, color, .. } if *radius == 0.0 && color.bgra()[3] == 255);
            Effects {
                writes,
                reads: if opaque { Pixels::default() } else { writes },
                barrier: matches!(command, Command::External { .. }),
            }
        }
    }
}
