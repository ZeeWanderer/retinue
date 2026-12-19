use super::{Changes, Interest, area::Parser};
use rustix::fs::{Mode, OFlags, open, openat};
use std::{
    fs::File,
    io,
    os::unix::fs::{FileExt, MetadataExt},
    path::{Path, PathBuf},
};

const WINDOW: usize = 32 * 1024;
const MAX_LINE: usize = 4096;

#[derive(Default)]
struct Cursor {
    file: (u64, u64),
    offset: u64,
    pending: Vec<u8>,
    skip: bool,
    area: Option<Parser>,
    area_only: bool,
}

impl Cursor {
    // Recover only the most recent area on attach. Never pass old lines to
    // the chat or AFK decoders, or advance their shared live cursor.
    fn start_area(&mut self, input: &File, changes: &mut Changes) -> io::Result<()> {
        let count = self.offset.min(256 * 1024) as usize;
        let start = self.offset - count as u64;
        let mut buf = vec![0; count];
        input.read_exact_at(&mut buf, start)?;
        let mut area = Parser::default();
        let mut lines = buf.split(|&b| b == b'\n');
        let partial = lines.next_back().unwrap_or_default();
        for raw in lines.skip(usize::from(start > 0)) {
            if raw.len() <= MAX_LINE
                && let Ok(line) = std::str::from_utf8(raw)
                && let Some(event) = area.observe(line.trim_end_matches('\r'))
            {
                changes.area = Some(event);
            }
        }
        if !self.skip && self.pending.is_empty() && !partial.is_empty() {
            // An incomplete record predates activation. Complete it only for
            // this parser; chat subscriptions start at EOF.
            self.skip = partial.len() > MAX_LINE || (start > 0 && partial.len() == buf.len());
            if !self.skip {
                self.pending.extend_from_slice(partial);
                self.area_only = true;
            }
        }
        self.area = Some(area);
        Ok(())
    }
}

pub(super) struct Tail {
    logs: PathBuf,
    cursor: Option<Cursor>,
}

impl Tail {
    pub fn new(executable: &Path) -> Self {
        Self {
            logs: executable.with_file_name("logs"),
            cursor: None,
        }
    }

    fn file(&self) -> io::Result<File> {
        let flags = OFlags::RDONLY | OFlags::NOFOLLOW | OFlags::CLOEXEC | OFlags::NONBLOCK;
        let dir = open(&self.logs, flags | OFlags::DIRECTORY, Mode::empty())?;
        let file = File::from(match openat(&dir, "Client.txt", flags, Mode::empty()) {
            Err(rustix::io::Errno::NOENT) => openat(&dir, "KakaoClient.txt", flags, Mode::empty())?,
            other => other?,
        });
        if !file.metadata()?.is_file() {
            return Err(io::ErrorKind::InvalidInput.into());
        }
        Ok(file)
    }

    pub fn poll(&mut self, interest: Interest) -> io::Result<Changes> {
        let mut changes = Changes::default();
        let input = self.file()?;
        let meta = input.metadata()?;
        let file = (meta.dev(), meta.ino());
        let end = meta.len();
        // Never import chat history on attach. On rotation or a burst, drop the
        // unobserved prefix rather than replaying old offers into a new session.
        if self
            .cursor
            .as_ref()
            .is_none_or(|c| c.file != file || c.offset > end)
        {
            changes.discontinuity = self.cursor.is_some();
            self.cursor = Some(Cursor {
                file,
                offset: end,
                ..Default::default()
            });
        }
        let cursor = self.cursor.as_mut().unwrap();
        if end - cursor.offset > WINDOW as u64 {
            changes.discontinuity = true;
            cursor.offset = end - WINDOW as u64;
            cursor.pending.clear();
            cursor.skip = true;
            cursor.area = None;
            cursor.area_only = false;
        }
        if !interest.area {
            cursor.area = None;
        } else if cursor.area.is_none() {
            cursor.start_area(&input, &mut changes)?;
        }
        if end == cursor.offset {
            return Ok(changes);
        }
        let mut buf = [0u8; WINDOW];
        let n = input.read_at(&mut buf[..(end - cursor.offset) as usize], cursor.offset)?;
        cursor.offset += n as u64;
        for &byte in &buf[..n] {
            if byte == b'\n' {
                if !cursor.skip
                    && let Ok(line) = std::str::from_utf8(&cursor.pending)
                {
                    let line = line.trim_end_matches('\r');
                    if let Some(event) = cursor.area.as_mut().and_then(|area| area.observe(line)) {
                        changes.area = Some(event);
                    }
                    if !cursor.area_only {
                        changes.observe(line, interest);
                    }
                }
                cursor.pending.clear();
                cursor.skip = false;
                cursor.area_only = false;
            } else if cursor.pending.len() >= MAX_LINE {
                cursor.skip = true;
            } else if !cursor.skip {
                cursor.pending.push(byte);
            }
        }
        Ok(changes)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::io::Write;

    const LINE: &str = "2026/12/19 00:01:02 123 abc [INFO Client 785] @From A: Hi, I would like to buy your Ring in Standard\r\n";

    const GENERATED: &str = "2026/12/15 19:41:36 19448630 2caa05ff [DEBUG Client 352] Generating level 22 area \"Abyss_Hub\" with seed 4199262646\r\n";
    const HASH: &str =
        "2026/12/15 19:41:37 19449140 f0c29e1e [INFO Client 352] Tile hash: 3548728819\r\n";

    #[test]
    fn attach_recovers_only_area_even_across_a_split_hash() {
        use super::super::area::{Area, Change, Kind};
        let temp = tempfile::tempdir().unwrap();
        let dir = temp.path().join("logs");
        fs::create_dir(&dir).unwrap();
        let mut log = File::create(dir.join("Client.txt")).unwrap();
        let interest = Interest {
            area: true,
            afk: true,
            offers: true,
        };
        let mut tail = Tail::new(&temp.path().join("PathOfExile.exe"));
        let (start, end) = HASH.split_at(HASH.len() - 6);
        write!(log, "{LINE}{GENERATED}{start}").unwrap();
        let first = tail.poll(interest).unwrap();
        assert_eq!(first.area, Some(Change::Clear));
        assert!(first.offers.is_empty());
        write!(log, "{end}{LINE}").unwrap();
        let ready = tail.poll(interest).unwrap();
        let area = Some(Change::Ready(Area {
            level: 22,
            tile: 3548728819,
            kind: Kind::WellOfSouls,
        }));
        assert_eq!(ready.area, area);
        assert_eq!(ready.offers.len(), 1);
        assert!(tail.poll(interest).unwrap().area.is_none());
        let mut next = Tail::new(&temp.path().join("PathOfExile.exe"));
        let ready = next.poll(interest).unwrap();
        assert_eq!(ready.area, area);
        assert!(ready.offers.is_empty());
        write!(log, "{GENERATED}").unwrap();
        assert_eq!(next.poll(interest).unwrap().area, Some(Change::Clear));
        fs::write(dir.join("Client.txt"), HASH).unwrap();
        let truncated = next.poll(interest).unwrap();
        assert!(truncated.discontinuity);
        assert_eq!(truncated.area, Some(Change::Clear));
    }

    #[test]
    fn enabling_area_does_not_advance_the_trade_cursor_or_replay_old_messages() {
        use super::super::area::Change;
        let temp = tempfile::tempdir().unwrap();
        let dir = temp.path().join("logs");
        fs::create_dir(&dir).unwrap();
        let mut log = File::create(dir.join("Client.txt")).unwrap();
        let mut tail = Tail::new(&temp.path().join("PathOfExile.exe"));
        let offers = Interest {
            offers: true,
            ..Default::default()
        };
        write!(log, "{LINE}{GENERATED}{HASH}").unwrap();
        assert!(tail.poll(offers).unwrap().area.is_none());
        write!(log, "{LINE}").unwrap();
        let changes = tail
            .poll(Interest {
                area: true,
                ..offers
            })
            .unwrap();
        assert!(matches!(changes.area, Some(Change::Ready(_))));
        assert_eq!(changes.offers.len(), 1);
        write!(log, "{GENERATED}{HASH}").unwrap();
        assert!(tail.poll(offers).unwrap().area.is_none());
    }

    #[test]
    fn only_new_complete_lines_within_one_file_generation() {
        let temp = tempfile::tempdir().unwrap();
        let dir = temp.path().join("logs");
        let interest = Interest {
            offers: true,
            afk: true,
            area: false,
        };
        let mut tail = Tail::new(&temp.path().join("PathOfExile.exe"));
        assert_eq!(
            tail.poll(interest).err().unwrap().kind(),
            io::ErrorKind::NotFound
        );
        fs::create_dir(&dir).unwrap();
        let path = dir.join("KakaoClient.txt");
        fs::write(&path, LINE).unwrap();
        assert!(tail.poll(interest).unwrap().offers.is_empty());
        let mut out = File::options().append(true).open(&path).unwrap();
        let (start, end) = LINE.split_at(62);
        out.write_all(start.as_bytes()).unwrap();
        assert!(tail.poll(interest).unwrap().offers.is_empty());
        out.write_all(end.as_bytes()).unwrap();
        assert_eq!(tail.poll(interest).unwrap().offers.len(), 1);
        assert!(tail.poll(interest).unwrap().offers.is_empty());
        out.write_all(start.as_bytes()).unwrap();
        assert!(tail.poll(interest).unwrap().offers.is_empty());
        fs::write(&path, b"").unwrap();
        assert!(tail.poll(interest).unwrap().discontinuity);
        write!(out, "{end}{}{LINE}{LINE}", "a".repeat(MAX_LINE)).unwrap();
        assert_eq!(tail.poll(interest).unwrap().offers.len(), 1);
        fs::write(dir.join("Client.txt"), LINE).unwrap();
        assert!(tail.poll(interest).unwrap().offers.is_empty());
        writeln!(out, "{LINE}").unwrap();
        assert!(tail.poll(interest).unwrap().offers.is_empty());
        std::os::unix::fs::symlink(&path, dir.join("other")).unwrap();
        fs::rename(dir.join("other"), dir.join("Client.txt")).unwrap();
        assert!(tail.poll(interest).is_err());
    }
}
