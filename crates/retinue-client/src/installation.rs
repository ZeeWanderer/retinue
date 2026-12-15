//! Last observed game image, independent of adapter success and of the service.
use crate::paths::{Base, Game, Paths, create_private_dir_all};
use std::ffi::OsString;
use std::fs::File;
use std::io::{self, Read, Write};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};

const PATH_LIMIT: usize = 4096;

fn record(paths: &Paths, game: Game) -> PathBuf {
    paths
        .game_directory(Base::State, game)
        .join("last-executable")
}

pub fn remembered(paths: &Paths, game: Game) -> Option<PathBuf> {
    let file = File::options()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(record(paths, game))
        .ok()?;
    if !file.metadata().ok()?.is_file() {
        return None;
    }
    let mut bytes = Vec::new();
    file.take(PATH_LIMIT as u64 + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    if bytes.len() > PATH_LIMIT || bytes.contains(&0) {
        return None;
    }
    let path = PathBuf::from(OsString::from_vec(bytes));
    path.is_absolute().then_some(path)
}

/// Called once at session identification, not on every sample.
pub fn remember(paths: &Paths, game: Game, path: &Path) -> io::Result<()> {
    let bytes = path.as_os_str().as_bytes();
    if !path.is_absolute() || bytes.len() > PATH_LIMIT || bytes.contains(&0) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid game path",
        ));
    }
    if remembered(paths, game).as_deref() == Some(path) {
        return Ok(());
    }
    let dir = paths.game_directory(Base::State, game);
    create_private_dir_all(&dir)?;
    let mut tmp = tempfile::NamedTempFile::new_in(&dir)?;
    tmp.write_all(bytes)?;
    tmp.persist(record(paths, game))?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::MetadataExt;

    #[test]
    fn state_is_private_per_game_and_written_only_when_changed() {
        let dir = tempfile::tempdir().unwrap();
        let paths = Paths::from_lookup(|k| (k == "XDG_STATE_HOME").then(|| dir.path().into()));
        let game = Game::Warframe;
        let file = record(&paths, game);
        let path = Path::new("/some library/Warframe.x64.exe");
        assert_eq!(remembered(&paths, game), None);
        assert!(!file.parent().unwrap().exists());
        assert!(remember(&paths, game, Path::new("relative")).is_err());
        remember(&paths, game, path).unwrap();
        let meta = file.metadata().unwrap();
        assert_eq!(meta.mode() & 0o077, 0);
        remember(&paths, game, path).unwrap();
        assert_eq!(file.metadata().unwrap().ino(), meta.ino());
        assert_eq!(remembered(&paths, game).as_deref(), Some(path));
        assert_eq!(remembered(&paths, Game::Poe2), None);
        let moved = Path::new("/new/Warframe.x64.exe");
        remember(&paths, game, moved).unwrap();
        assert_eq!(remembered(&paths, game).as_deref(), Some(moved));
        std::fs::write(file, vec![b'/'; PATH_LIMIT + 1]).unwrap();
        assert_eq!(remembered(&paths, game), None);
    }
}
