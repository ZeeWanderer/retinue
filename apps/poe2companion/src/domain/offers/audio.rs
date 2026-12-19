//! Only desktop event IDs and volume cross the audio boundary.
use crate::domain::client_log::Source;
use std::{process::Stdio, time::Duration};
use tokio::{
    process::Command,
    sync::{mpsc, watch},
};

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(crate) enum Sound {
    Request,
    Arrival,
    Listing,
}

#[derive(Clone, Copy, Debug)]
pub(crate) struct Cue {
    pub epoch: u64,
    pub sound: Sound,
    pub volume: u8,
}

impl Cue {
    fn player(self) -> Command {
        let name = match self.sound {
            Sound::Request => "message-new-instant",
            Sound::Arrival => "complete",
            Sound::Listing => "message-new-email",
        };
        let level = f64::from(self.volume.clamp(1, 100)) / 100.;
        let mut cmd = Command::new("canberra-gtk-play");
        cmd.arg("--id")
            .arg(name)
            .arg(format!("--volume={:.2}", 20. * level.log10()));
        cmd.kill_on_drop(true)
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null());
        cmd
    }
}

pub(crate) async fn run(
    mut channel: mpsc::Receiver<Cue>,
    mut source: watch::Receiver<Option<Source>>,
) {
    let mut warned = false;
    while let Some(cue) = channel.recv().await {
        if cue.volume == 0
            || (cue.sound != Sound::Listing
                && !source
                    .borrow_and_update()
                    .as_ref()
                    .is_some_and(|s| s.epoch == cue.epoch && s.interest.offers))
        {
            continue;
        }
        let mut cmd = cue.player();
        let result = tokio::select! {
            _=source.changed(), if cue.sound != Sound::Listing =>continue,
            result=tokio::time::timeout(Duration::from_secs(2),cmd.status())=>result,
        };
        if !matches!(result,Ok(Ok(status)) if status.success()) && !warned {
            eprintln!("poe2companion: desktop trade sounds unavailable (canberra-gtk-play)");
            warned = true;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn cues_use_fixed_event_ids_and_bounded_gain() {
        for (sound, name, level, gain) in [
            (Sound::Request, "message-new-instant", 75, "--volume=-2.50"),
            (Sound::Arrival, "complete", 255, "--volume=0.00"),
            (Sound::Listing, "message-new-email", 100, "--volume=0.00"),
        ] {
            let cmd = Cue {
                epoch: 1,
                sound,
                volume: level,
            }
            .player();
            let args: Vec<_> = cmd.as_std().get_args().collect();
            assert_eq!(args, ["--id", name, gain]);
        }
    }
}
