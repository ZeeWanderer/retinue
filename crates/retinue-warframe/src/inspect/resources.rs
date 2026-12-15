//! Corroborate static controls, not the script-created instances of a live movie.
use super::cache;
use crate::game_observer::ui::{
    INVENTORY, POPUP, REWARD_INSTANCE_NAME, REWARD_MOVIE, SELECTION_MOVIE, SQUAD,
};
use retinue_native::compatibility::Checks;
use std::collections::{HashMap, HashSet};
use std::path::Path;
use swf::{PlaceObjectAction, TagCode, error::Error, extensions::ReadSwfExt, read::Reader};

const SHARED: &str = "/Lotus/Interface/SharedLibraryAS3_l.swf";

pub fn check_resources(dir: &Path, checks: &mut Checks) {
    let files = match cache::movie_bodies(
        dir,
        &[
            SHARED,
            INVENTORY,
            SQUAD,
            POPUP,
            SELECTION_MOVIE,
            REWARD_MOVIE,
        ],
    ) {
        Ok(bodies) => bodies,
        Err(e) => return checks.corroborate("resources", "Packaged UI", &[], Err(e)),
    };
    let read = |path: &str| {
        let bytes = files
            .get(path)
            .ok_or_else(|| format!("{path} unavailable"))?
            .as_ref()
            .map_err(Clone::clone)?;
        Movie::parse(bytes).map_err(|e| format!("{path}: {e}"))
    };
    let shared = read(SHARED);
    let library = shared.as_ref().ok();
    checks.corroborate(
        "shared",
        "Shared UI",
        &[],
        shared
            .as_ref()
            .map(|_| "shared movie parsed")
            .map_err(Clone::clone),
    );
    checks.corroborate(
        "relic_selection",
        "Relic selection",
        &["display"],
        read(SELECTION_MOVIE).and_then(|movie| {
            movie.require(library, &[b"Upgrader", b"Main", b"EquipBtn"], false)?;
            Ok("selection movie and equip control")
        }),
    );
    checks.corroborate(
        "relic_rewards",
        "Relic rewards",
        &["names", "shared"],
        read(REWARD_MOVIE).and_then(|movie| {
            movie.require(
                library,
                &[b"RewardList", b"Item", REWARD_INSTANCE_NAME],
                true,
            )?;
            Ok("reward item name text")
        }),
    );
    checks.corroborate(
        "ducat_kiosk",
        "Ducat kiosk",
        &["geometry", "shared"],
        read(SQUAD).and_then(|movie| {
            read(INVENTORY)?;
            movie.require(library, &[b"TitleBar", b"Title", b"Label"], true)?;
            Ok("inventory movie and title label")
        }),
    );
    checks.corroborate(
        "ducat_tooltip",
        "Ducat tooltip",
        &["ducat_kiosk"],
        read(POPUP).and_then(|movie| {
            movie.require(library, &[b"Popup", b"Title"], true)?;
            movie.require(library, &[b"Popup", b"TitleBg"], false)?;
            movie.require(
                library,
                &[b"Popup", b"TagContainer", b"Tag1", b"Label"],
                true,
            )?;
            Ok("title, background and price label")
        }),
    );
}

#[derive(Clone, Copy, PartialEq)]
enum Symbol<'a> {
    Local(u16),
    Shared(&'a [u8]),
    Ambiguous,
}

#[derive(Default)]
struct Movie<'a> {
    children: HashMap<(u16, &'a [u8]), Symbol<'a>>,
    exports: HashMap<&'a [u8], u16>,
    text: HashSet<u16>,
}

impl<'a> Movie<'a> {
    fn parse(bytes: &'a [u8]) -> Result<Self, Error> {
        if bytes.len() < 8
            || &bytes[..3] != b"FWS"
            || u32::from_le_bytes(bytes[4..8].try_into().unwrap()) as usize != bytes.len()
        {
            return Err(Error::invalid_data("unsupported movie header"));
        }
        let version = bytes[3];
        let mut input = Reader::new(&bytes[8..], version);
        input.read_rectangle()?;
        input.read_slice(4)?;
        let mut movie = Self::default();
        movie.tags(input, version, 0, 0, &mut 65536)?;
        Ok(movie)
    }

    // Index definitions once. Never expand the (potentially cyclic) symbol graph.
    fn tags(
        &mut self,
        mut input: Reader<'a>,
        version: u8,
        parent: u16,
        depth: u8,
        budget: &mut usize,
    ) -> Result<(), Error> {
        loop {
            if depth > 16 || *budget == 0 {
                return Err(Error::invalid_data("movie inspection limit exceeded"));
            }
            *budget -= 1;
            let (code, len) = input.read_tag_code_and_length()?;
            let mut tag = Reader::new(input.read_slice(len)?, version);
            // Packaged Scaleform movies end the outer timeline at a complete
            // ShowFrame. Nested sprites still require their own End tag.
            if len == 0
                && (code == TagCode::End as u16
                    || (depth == 0
                        && code == TagCode::ShowFrame as u16
                        && input.as_slice().is_empty()))
            {
                return Ok(());
            }
            if code == TagCode::DefineSprite as u16 {
                let id = tag.read_u16()?;
                tag.read_u16()?;
                self.tags(tag, version, id, depth + 1, budget)?;
            } else if code == TagCode::DefineEditText as u16 {
                self.text.insert(tag.read_u16()?);
            } else if code == TagCode::ExportAssets as u16 || code == TagCode::SymbolClass as u16 {
                for export in tag.read_export_assets()? {
                    if self
                        .exports
                        .insert(export.name.as_bytes(), export.id)
                        .is_some_and(|old| old != export.id)
                    {
                        return Err(Error::invalid_data("ambiguous movie export"));
                    }
                }
            } else if code == TagCode::PlaceObject2 as u16 || code == TagCode::PlaceObject3 as u16 {
                let place =
                    tag.read_place_object_2_or_3(if code == TagCode::PlaceObject2 as u16 {
                        2
                    } else {
                        3
                    })?;
                let Some(name) = place.name else { continue };
                let child = match place.action {
                    PlaceObjectAction::Place(id) | PlaceObjectAction::Replace(id) => {
                        Symbol::Local(id)
                    }
                    _ => match place.class_name {
                        Some(class) => Symbol::Shared(class.as_bytes()),
                        None => continue,
                    },
                };
                self.children
                    .entry((parent, name.as_bytes()))
                    .and_modify(|prev| {
                        if *prev != child {
                            *prev = Symbol::Ambiguous
                        }
                    })
                    .or_insert(child);
            }
        }
    }

    fn require(&self, shared: Option<&Self>, path: &[&[u8]], text: bool) -> Result<(), String> {
        let (mut movie, mut id) = (self, 0);
        let missing = || {
            format!(
                "cannot confirm {}",
                String::from_utf8_lossy(&path.join(&b'.'))
            )
        };
        for name in path {
            id = match movie.children.get(&(id, *name)) {
                Some(Symbol::Local(id)) => *id,
                Some(Symbol::Shared(key)) => {
                    movie = shared.ok_or_else(missing)?;
                    *movie.exports.get(key).ok_or_else(missing)?
                }
                _ => return Err(missing()),
            }
        }
        if text && !movie.text.contains(&id) {
            return Err(missing());
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn follows_placement_and_class_not_unrelated_strings() {
        let mut movie = Movie::default();
        let mut shared = Movie::default();
        movie
            .children
            .insert((0, b"Row"), Symbol::Shared(b"RowClass"));
        shared.exports.insert(b"RowClass", 9);
        shared.children.insert((9, b"Name"), Symbol::Local(3));
        let path: &[&[u8]] = &[b"Row", b"Name"];
        assert!(movie.require(Some(&shared), path, true).is_err());
        shared.text.insert(3);
        assert!(movie.require(Some(&shared), path, true).is_ok());
        assert!(movie.require(None, path, true).is_err());
        assert!(movie.require(Some(&shared), &[b"Name"], true).is_err());
        shared.children.insert((9, b"Name"), Symbol::Ambiguous);
        assert!(movie.require(Some(&shared), path, true).is_err());
    }

    #[test]
    fn truncated_tag_is_not_a_movie() {
        let mut bytes = *b"FWS\x09\x0f\0\0\0\0\0\0\0\0\0\0";
        assert!(Movie::parse(&bytes).is_ok());
        bytes[13] = 0x40; // ShowFrame, exactly at the declared file boundary
        assert!(Movie::parse(&bytes).is_ok());
        let mut movie = Movie::default();
        assert!(
            movie
                .tags(Reader::new(&bytes[13..], 9), 9, 1, 1, &mut 20)
                .is_err()
        );
        bytes[13] = 0x41;
        assert!(Movie::parse(&bytes).is_err());
        bytes[13] = 1;
        assert!(Movie::parse(&bytes).is_err());
    }
}
