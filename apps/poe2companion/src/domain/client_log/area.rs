//! Pair the game's generated area with its tile hash, not its instance seed.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Kind {
    WellOfSouls,
    Expedition,
    Other,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct Area {
    pub tile: u32,
    pub level: u8,
    pub kind: Kind,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Change {
    Clear,
    Ready(Area),
}

#[derive(Default)]
pub(super) struct Parser {
    pending: Option<Generated>,
}

struct Generated {
    client: u32,
    tick: u64,
    kind: Kind,
    level: u8,
}

fn digits<T: std::str::FromStr>(s: &str) -> Option<T> {
    if !s.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    s.parse().ok()
}

fn header(line: &str, marker: &str) -> Option<(u32, u64)> {
    let (prefix, client) = line.split_once(marker)?;
    let (time, origin) = prefix.rsplit_once(' ')?;
    let (_, tick) = time.rsplit_once(' ')?;
    if !prefix
        .bytes()
        .all(|b| b.is_ascii_hexdigit() || b" /:.-".contains(&b))
        || origin.is_empty()
        || !origin.bytes().all(|b| b.is_ascii_hexdigit())
    {
        return None;
    }
    Some((digits(client)?, digits(tick)?))
}

fn generated(text: &str, client: u32, tick: u64) -> Option<Generated> {
    let (level, rest) = text.split_once(" area \"")?;
    let (id, seed) = rest.split_once("\" with seed ")?;
    let level = digits::<u8>(level)?;
    if !(1..=100).contains(&level)
        || digits::<u32>(seed).is_none()
        || id.is_empty()
        || id.len() > 128
        || !id.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_')
    {
        return None;
    }
    let kind = match id {
        "Abyss_Hub" | "Abyss_Pinnacle" => Kind::WellOfSouls,
        _ if id
            .strip_prefix("ExpeditionLogBook_")
            .is_some_and(|name| !name.is_empty()) =>
        {
            Kind::Expedition
        }
        _ => Kind::Other,
    };
    Some(Generated {
        client,
        tick,
        kind,
        level,
    })
}

impl Parser {
    pub fn observe(&mut self, line: &str) -> Option<Change> {
        let (prefix, text) = line.split_once("] ")?;
        if let Some(text) = text.strip_prefix("Generating level ") {
            let (client, tick) = header(prefix, " [DEBUG Client ")?;
            self.pending = generated(text, client, tick);
            return Some(Change::Clear);
        }
        let hash = text.strip_prefix("Tile hash: ")?;
        let (client, tick) = header(prefix, " [INFO Client ")?;
        // The two lines can straddle polls. Never join across a process
        // boundary, a clock reset or a later unmatched hash.
        let Some(area) = self.pending.take() else {
            return Some(Change::Clear);
        };
        let Some(tile) = digits::<u32>(hash).filter(|k| *k != 0) else {
            return Some(Change::Clear);
        };
        if area.client != client || !tick.checked_sub(area.tick).is_some_and(|ms| ms <= 30_000) {
            return Some(Change::Clear);
        }
        Some(Change::Ready(Area {
            tile,
            level: area.level,
            kind: area.kind,
        }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const START: &str = "2026/12/19 14:00:00 12000 abc [DEBUG Client 352] Generating level 79 area \"Abyss_Pinnacle\" with seed 17";
    const END: &str = "2026/12/19 14:00:01 12889 def [INFO Client 352] Tile hash: 4008100117";

    #[test]
    fn tags_require_both_markers_and_unknown_is_not_a_map() {
        let mut parser = Parser::default();
        for (id, kind) in [
            ("Abyss_Hub", Kind::WellOfSouls),
            ("Abyss_Pinnacle", Kind::WellOfSouls),
            ("ExpeditionLogBook_Atoll", Kind::Expedition),
            ("ExpeditionSubArea_MedvedBoss", Kind::Other),
            ("G2_1", Kind::Other),
            ("Abyss_Depths2", Kind::Other),
            ("MapHideoutCanal_Claimable", Kind::Other),
        ] {
            assert_eq!(
                parser.observe(&START.replace("Abyss_Pinnacle", id)),
                Some(Change::Clear)
            );
            assert_eq!(
                parser.observe(END),
                Some(Change::Ready(Area {
                    level: 79,
                    kind,
                    tile: 4008100117
                }))
            );
            assert_eq!(parser.observe(END), Some(Change::Clear));
        }
    }

    #[test]
    fn never_join_stale_invalid_or_embedded_messages() {
        let mut p = Parser::default();
        for invalid in [
            END.replace("352", "123"),
            END.replace("12889", "11999"),
            END.replace("12889", "44000"),
            END.replace("4008100117", "0"),
            END.replace("4008100117", "4294967296"),
        ] {
            p.observe(START);
            assert_eq!(p.observe(&invalid), Some(Change::Clear));
            assert_eq!(p.observe(END), Some(Change::Clear));
        }
        assert_eq!(p.observe(&format!("{END} {START}")), Some(Change::Clear));
        assert_eq!(p.observe(&format!(": @From A: {START}")), None);
        assert_eq!(p.observe(&END.replace("Tile hash:", ": Tile hash:")), None);
        for invalid in [
            START.replace(" 79 ", " 101 "),
            START.replace("seed 17", "seed ?"),
            START.replace("_Pinnacle", "[]"),
        ] {
            p.observe(START);
            p.observe(&invalid);
            assert_eq!(p.observe(END), Some(Change::Clear));
        }
    }
}
