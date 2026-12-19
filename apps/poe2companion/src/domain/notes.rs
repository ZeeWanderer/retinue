use super::preferences::save_json;
use retinue_client::paths::{Base, Game, Paths};
use retinue_render::{
    image::{ImageReader, Limits},
    painter::RasterImage,
};
use serde::{Deserialize, Serialize};
use std::{
    fs::File,
    io::{BufReader, Read},
    path::{Path, PathBuf},
    sync::Arc,
};
use tokio::sync::{mpsc, oneshot};

pub const MAX_LINES: usize = 512;
pub const MAX_LINE_BYTES: usize = 4096;
pub const MAX_TEXT_BYTES: usize = 65536;
const MAX_FILE: u64 = 4 * 1024 * 1024;

#[derive(Default, Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Book {
    pub notes: Vec<Note>,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Note {
    pub title: String,
    pub icon: String,
    pub lines: Vec<String>,
    pub image: bool,
}

impl Default for Note {
    fn default() -> Self {
        Self {
            title: String::new(),
            icon: String::new(),
            lines: vec![String::new()],
            image: false,
        }
    }
}

impl Note {
    pub fn validate(&self) -> Result<(), String> {
        if self.title.trim().is_empty() || self.title.chars().count() > 64 {
            return Err("Use a name of 1 to 64 characters".into());
        }
        if self.icon.chars().count() > 3
            || self
                .title
                .chars()
                .chain(self.icon.chars())
                .any(char::is_control)
        {
            return Err("Use up to three characters for the wheel icon".into());
        }
        if self.lines.len() > MAX_LINES
            || self
                .lines
                .iter()
                .any(|l| l.len() > MAX_LINE_BYTES || l.chars().any(char::is_control))
            || self.lines.iter().map(String::len).sum::<usize>() > MAX_TEXT_BYTES
        {
            return Err("Notes support 512 lines and 64 KiB of text".into());
        }
        if self.lines.iter().all(|l| l.trim().is_empty()) {
            return Err("Add text or an image first".into());
        }
        if self.image && (self.lines.len() != 1 || !Path::new(&self.lines[0]).is_absolute()) {
            return Err("Use an absolute path to a local image".into());
        }
        Ok(())
    }
}

fn path() -> PathBuf {
    Paths::from_env()
        .game_directory(Base::Config, Game::Poe2)
        .join("companion/notes.json")
}

impl Book {
    pub fn load() -> Result<Arc<Self>, String> {
        Self::read(&path()).map(Arc::new)
    }

    fn read(path: &Path) -> Result<Self, String> {
        let file = match File::open(path) {
            Ok(file) => file,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Self::default()),
            Err(e) => return Err(e.to_string()),
        };
        let mut bytes = Vec::new();
        file.take(MAX_FILE + 1)
            .read_to_end(&mut bytes)
            .map_err(|e| e.to_string())?;
        if bytes.len() as u64 > MAX_FILE {
            return Err("Notebook exceeds 4 MiB".into());
        }
        let book: Self = serde_json::from_slice(&bytes).map_err(|e| e.to_string())?;
        for note in &book.notes {
            note.validate()?;
        }
        Ok(book)
    }

    pub fn save(&self, previous: &Self) -> Result<(), String> {
        self.write(&path(), previous)
    }

    fn write(&self, path: &Path, previous: &Self) -> Result<(), String> {
        for note in &self.notes {
            note.validate()?;
        }
        if serde_json::to_vec(self).map_err(|e| e.to_string())?.len() as u64 > MAX_FILE {
            return Err("Notebook exceeds 4 MiB".into());
        }
        if Self::read(path)? != *previous {
            return Err("Notebook changed on disk. Reopen Notes to reload.".into());
        }
        save_json(path.to_owned(), self)
    }
}

pub type Picture = Result<Arc<RasterImage>, String>;
pub type Request = (PathBuf, oneshot::Sender<Picture>);

/// One decode at a time. Replacing the viewer drops its receiver, including stale replies.
pub async fn load_images(mut requests: mpsc::Receiver<Request>, wake: retinue_ui::schedule::Ping) {
    while let Some((path, response)) = requests.recv().await {
        if response.is_closed() {
            continue;
        }
        let result = tokio::task::spawn_blocking(move || decode(&path))
            .await
            .unwrap_or_else(|_| Err("Image loader stopped".into()));
        if response.send(result).is_ok() {
            wake.ping();
        }
    }
}

fn decode(path: &Path) -> Picture {
    use std::os::unix::fs::OpenOptionsExt;
    if !path.is_absolute() {
        return Err("Expected an absolute path".into());
    }
    let file = File::options()
        .read(true)
        .custom_flags(rustix::fs::OFlags::NONBLOCK.bits() as i32)
        .open(path)
        .map_err(|e| e.to_string())?;
    let meta = file.metadata().map_err(|e| e.to_string())?;
    if !meta.is_file() || meta.len() > 16 * 1024 * 1024 {
        return Err("Choose a local image up to 16 MiB".into());
    }
    let mut reader = ImageReader::new(BufReader::new(file))
        .with_guessed_format()
        .map_err(|e| e.to_string())?;
    let mut limits = Limits::default();
    limits.max_image_width = Some(8192);
    limits.max_image_height = Some(8192);
    limits.max_alloc = Some(64 * 1024 * 1024);
    reader.limits(limits);
    let image = reader
        .decode()
        .map_err(|_| "Expected a PNG, JPEG or WebP image within size limits")?;
    RasterImage::from_rgba(image.into_rgba8())
        .map(Arc::new)
        .map_err(|e| e.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preserve_notes_and_refuse_stale_updates_or_malformed_files() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("notes.json");
        let empty = Book::read(&path).unwrap();
        let first = Book {
            notes: vec![Note {
                title: "Map".into(),
                lines: vec!["# Drops".into(), "- Gold".into()],
                ..Default::default()
            }],
        };
        first.write(&path, &empty).unwrap();
        assert_eq!(Book::read(&path).unwrap(), first);
        assert!(empty.write(&path, &empty).is_err());
        std::fs::write(&path, b"bad").unwrap();
        assert!(empty.write(&path, &first).is_err());
        assert_eq!(std::fs::read(&path).unwrap(), b"bad");
    }

    #[test]
    fn images_stay_local_and_are_bounded() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("example.png");
        assert!(decode(Path::new("https://example.com/foo.png")).is_err());
        assert!(decode(dir.path()).is_err());
        retinue_render::image::RgbaImage::new(3, 4)
            .save(&path)
            .unwrap();
        assert_eq!(decode(&path).unwrap().dimensions(), (3, 4));
        std::fs::write(&path, b"invalid").unwrap();
        assert!(decode(&path).is_err());
    }
}
