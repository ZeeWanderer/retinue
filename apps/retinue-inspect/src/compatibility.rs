//! One-shot, file-only evidence for the CLI. No daemon or process attachment.
use crate::args::DaemonGame;
use retinue_client::{
    installation,
    paths::{Base, Game, Paths, create_private_dir_all},
};
use retinue_native::compatibility::{Checks, State};
use retinue_poe2::process;
use retinue_warframe::{game_observer::adapter, inspect::resources};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{
    collections::BTreeSet,
    fs::{self, File, Metadata},
    io::{self, Read, Write},
    os::unix::fs::MetadataExt,
    path::{Path, PathBuf},
};

#[derive(clap::Args)]
pub struct Options {
    #[arg(value_enum)]
    game: DaemonGame,
    /// Inspect a specific executable instead of the installed game.
    #[arg(long, conflicts_with = "hint")]
    exe: Option<PathBuf>,
    #[arg(long, hide = true)]
    hint: Option<PathBuf>,
}

impl Options {
    pub fn run(self) -> Result<Value, String> {
        let (game, app, names) = match self.game {
            DaemonGame::Warframe => (Game::Warframe, 230410, &["Warframe.x64.exe"][..]),
            DaemonGame::Poe2 => (Game::Poe2, process::APP_ID, process::EXECUTABLES),
        };
        let paths = Paths::from_env();
        let (source, path) = if let Some(exe) = self.exe {
            ("explicit", exe)
        } else {
            match locate(
                installation::remembered(&paths, game),
                self.hint,
                names,
                || steam(app, names),
            ) {
                Ok(found) => found,
                Err(reason) => {
                    return Ok(
                        json!({"schema":1,"game":game.id(),"status":"not_found","reason":reason}),
                    );
                }
            }
        };
        let (bytes, before) =
            read_image(&path).map_err(|e| format!("reading {}: {e}", path.display()))?;
        let sha = format!("{:x}", Sha256::digest(&bytes));
        let cache = if source == "explicit" {
            None
        } else {
            Cache::new(&paths, game, &sha)
        };
        let cached = cache.as_ref().and_then(Cache::load);
        let hit = cached.is_some();
        let mut checks = cached.unwrap_or_else(|| match self.game {
            DaemonGame::Warframe => adapter::compatibility(&bytes),
            DaemonGame::Poe2 => retinue_poe2::reader::compatibility(&bytes),
        });
        drop(bytes);
        if !hit && let Some(cache) = cache {
            let _ = cache.save(&checks);
        }
        // A resource patch need not update the executable.
        if game == Game::Warframe {
            resources::check_resources(&path.with_file_name("Cache.Windows"), &mut checks);
        }
        if !fs::metadata(&path).is_ok_and(|after| same_image(&before, &after)) {
            return Err("game installation changed during inspection".into());
        }
        Ok(
            json!({"schema":1,"game":game.id(),"status":"inspected","source":source,
            "executable":path.to_string_lossy(),"sha256":sha,"cached":hit,"checks":checks}),
        )
    }
}

fn locate(
    remembered: Option<PathBuf>,
    hint: Option<PathBuf>,
    names: &[&str],
    fallback: impl FnOnce() -> BTreeSet<PathBuf>,
) -> Result<(&'static str, PathBuf), &'static str> {
    for (source, path) in [("remembered", remembered), ("metadata", hint)] {
        if let Some(path) = path
            && path.is_absolute()
            && path.is_file()
            && path
                .file_name()
                .and_then(|n| n.to_str())
                .is_some_and(|n| names.iter().any(|s| s.eq_ignore_ascii_case(n)))
        {
            return Ok((source, path));
        }
    }
    let mut found = fallback().into_iter();
    match (found.next(), found.next()) {
        (None, _) => Err("game executable not found"),
        (Some(path), None) => Ok(("steam", path)),
        _ => Err("multiple Steam installations; launch the game with its companion to select one"),
    }
}

fn steam(app_id: u32, names: &[&str]) -> BTreeSet<PathBuf> {
    let mut found = BTreeSet::new();
    for steam in steamlocate::locate_all().unwrap_or_default() {
        let Ok(libraries) = steam.libraries() else {
            continue;
        };
        for library in libraries.flatten() {
            let Some(Ok(app)) = library.app(app_id) else {
                continue;
            };
            let root = library.resolve_app_dir(&app);
            for name in names {
                if let Ok(path) = root.join(name).canonicalize()
                    && path.is_file()
                {
                    found.insert(path);
                }
            }
        }
    }
    found
}

fn same_image(a: &Metadata, b: &Metadata) -> bool {
    let key = |m: &Metadata| {
        (
            m.dev(),
            m.ino(),
            m.len(),
            m.mtime(),
            m.mtime_nsec(),
            m.ctime(),
            m.ctime_nsec(),
        )
    };
    key(a) == key(b)
}

fn read_image(path: &Path) -> io::Result<(Vec<u8>, Metadata)> {
    const LIMIT: u64 = 256 * 1024 * 1024;
    if !path.is_file() {
        return Err(io::Error::other("expected a regular file"));
    }
    let file = File::open(path)?;
    let meta = file.metadata()?;
    if !meta.is_file() || meta.len() == 0 || meta.len() > LIMIT {
        return Err(io::Error::other("invalid executable size"));
    }
    let mut bytes = Vec::with_capacity(meta.len() as usize);
    file.take(LIMIT + 1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 != meta.len() {
        return Err(io::Error::other("executable changed while reading"));
    }
    Ok((bytes, meta))
}

// A single replaceable record per game. Include the actual inspector build,
// not just the release version: two local builds may use different readers.
struct Cache {
    file: PathBuf,
    key: Sha256,
}
impl Cache {
    fn new(paths: &Paths, game: Game, sha: &str) -> Option<Self> {
        let mut key = Sha256::new();
        io::copy(&mut File::open("/proc/self/exe").ok()?, &mut key).ok()?;
        key.update(game.id());
        key.update(sha);
        Some(Self {
            file: paths
                .game_directory(Base::Cache, game)
                .join("compatibility.bin"),
            key,
        })
    }

    fn digest(&self, body: &[u8]) -> [u8; 32] {
        self.key.clone().chain_update(body).finalize().into()
    }

    fn load(&self) -> Option<Checks> {
        const LIMIT: u64 = 65536;
        let meta = fs::symlink_metadata(&self.file).ok()?;
        if !meta.is_file() || meta.len() > LIMIT {
            return None;
        }
        let mut data = Vec::new();
        File::open(&self.file)
            .ok()?
            .take(LIMIT)
            .read_to_end(&mut data)
            .ok()?;
        let (digest, body) = data.split_at_checked(32)?;
        if digest != self.digest(body) {
            return None;
        }
        serde_json::from_slice(body).ok()
    }

    fn save(&self, checks: &Checks) -> io::Result<()> {
        if checks.0.is_empty() || checks.0.iter().any(|c| c.state != State::Verified) {
            return Ok(());
        }
        let dir = self.file.parent().unwrap();
        create_private_dir_all(dir)?;
        let body = serde_json::to_vec(checks)?;
        let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
        tmp.write_all(&self.digest(&body))?;
        tmp.write_all(&body)?;
        tmp.persist(&self.file)?;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn prefers_last_observation_then_metadata_then_unique_install() {
        let dir = tempfile::tempdir().unwrap();
        let game = dir.path().join("Game.exe");
        fs::write(&game, b"test").unwrap();
        let names = &["game.exe"];
        assert_eq!(
            locate(Some(game.clone()), None, names, || panic!())
                .unwrap()
                .0,
            "remembered"
        );
        assert_eq!(
            locate(
                Some(dir.path().join("deleted")),
                Some(game.clone()),
                names,
                || panic!()
            )
            .unwrap()
            .0,
            "metadata"
        );
        assert_eq!(
            locate(None, None, names, || BTreeSet::from([
                game.clone(),
                game.clone()
            ]))
            .unwrap()
            .0,
            "steam"
        );
        assert!(
            locate(None, None, names, || BTreeSet::from([
                game,
                dir.path().join("other")
            ]))
            .is_err()
        );
        assert!(locate(None, None, names, BTreeSet::new).is_err());
    }
    #[test]
    fn cache_does_not_cross_images_or_builds_or_trust_corrupt_results() {
        let dir = tempfile::tempdir().unwrap();
        let cache = |key: &[u8]| Cache {
            file: dir.path().join("compatibility.bin"),
            key: Sha256::new().chain_update(key),
        };
        let c = cache(b"inspector1-image1");
        let mut checks = Checks::default();
        checks.check("binding", "Example", &[], Ok("found"));
        c.save(&checks).unwrap();
        assert_eq!(c.load().unwrap().0.len(), 1);
        assert!(cache(b"inspector2-image1").load().is_none());
        assert!(cache(b"inspector1-image2").load().is_none());
        let mut bytes = fs::read(&c.file).unwrap();
        bytes.truncate(32);
        bytes.extend_from_slice(b"[]");
        fs::write(&c.file, bytes).unwrap();
        assert!(c.load().is_none());
        checks.check("bad", "Example", &[], Err("ambiguous".into()));
        c.save(&checks).unwrap();
        assert!(c.load().is_none());
    }
}
