use std::collections::BTreeMap;
use std::path::Path;

use pelite::pe64::{Pe, PeFile};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

mod player;
pub use player::PlayerLayout;

// GEP 312's SmartFind anchors, with operands captured instead of build-specific addresses.
const ROOT: &str = "57 48 83 ec 40 48 8b f1 33 ed 48 39 2d ${'}
    0f 85 ? 01 00 00 b9 48 01 00 00 e8 ???? 48 8b f8";
const LEGACY_INGAME_DATA: &str = "48 8b 8e u4 ba 27 05 00 00 48 81 c1 ? 01 00 00
    e8 ???? 85 c0 0f 85 ?? 00 00";
const AREA_QUERY: &str = "48 8b u1 u4 ba u4 48 81 c1 u4 e8 ${'}
    85 c0 0f 85 ???? 48 8b u1 u4 48 8b 88 u4";
const SERVER_DATA: &str = "48 c1 e9 20 49 d3 e0 49 03 d0 48 f7 da f0 48 01 15 ????
    4d 2b c8 49 8b c9 e8 ???? 84 db 0f 84 ?? 00 00 49 8b 87 u4";
const SERVER_COLLECTION: &str = "84 db ( 0f 84 ???? | 74 ? ) 49 8b 87 u4
    4c 8d 4d ? 4c 89 4d ? 48 8d 4d ? 48 89 4d ? 48 8d 55 ? 48 89 55 ?
    48 8b 70 50 48 8b 58 48";
const GOLD: &str = "81 79 08 fb d6 a0 dd 75 ? 48 8b 82 u4 8b 88 u4 eb ?
    c7 ( 44 24 ? | 42 ? ) 00 00 00 00";
const UI_ROOT: &str = "83 3d ???? ff 75 ? 48 8d 05 ???? 48 89 05 ???? 48 8d 0d ????
    33 c0 48 89 05 ???? 48 89 05 ???? e8 ???? 48 8d 0d ???? e8 ????
    48 8d 05 ${'} 48 83 c4 28 c3";
const VISIBILITY: &str = "66 0f 6e c0 8b 82 u4 0f 5b c0 c1 e8 07 f3 0f 59 c1 a8 01 74 09";
const SOCIAL_RECORDS: &str = "48 8b 81 u4 48 8b a9 u4 48 89 84 24 88 00 00 00
    48 3b e8 0f 84 ? 00 00 00 48 83 7d 58 07";
const SOCIAL_ITERATION: &str = "48 8b b1 u4 48 8b 99 u4 48 3b de 74 ?
    48 83 7b 50 00 74 ? 80 bb u4 00 74 %{ 48 81 c3 u4 48 3b de 75 % 48 83 7b 50 00 }
    48 8d 53 40";
const ZONE_TOWN: &str = "48 8b 88 u4 48 8b 81 u4 48 85 c0 ( 74 ? | 0f 84 ???? )
    80 78 14 00 75 ? 80 b8 ???? 00";
const TILE_HASH: &str = "48 8d 15 ${'} ( 48 8d 8c 24 ???? | 48 8d 4c 24 ? )
    e8 ???? 8b 93 u4 48 8b c8 e8 ????";
const PARTY: &str = "49 8b 88 u4 49 8b 90 u4 48 3b d1 74 ? 48 8b c2
    ( 0f 1f 80 00 00 00 00 | ) 83 38 00 74 ? 48 83 c0 50 48 3b c1 75 ?";
const ENTITIES: &str = "48 8b 86 u4 48 8b 18 48 3b d8 0f 84 ???? 66 90
    ( 48 8b 7b 28 f6 87 u4 01 75 ? 81 bf u4 00 00 00 40 73 ? f6 87
    | 48 8b 53 28 f6 82 u4 01 75 ? 81 ba u4 00 00 00 40 73 ? f6 82 ) ???? 04";
const ENTITIES_CONFIRM: &str = "48 8b 87 u4 48 8b 18 48 3b d8 0f 84 ????
    0f 1f 80 00 00 00 00 48 8b 73 28 f6 86 u4 01 75 ? 48 8b ce e8 ???? 84 c0";

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct EntityLayout {
    pub tree_offset: u32,
    pub id_offset: u32,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct SocialLayout {
    pub server_offset: u32,
    pub records_offset: u32,
    pub party_offset: u32,
    #[serde(default = "archived_stride")]
    pub record_stride: u32,
    #[serde(default = "archived_online")]
    pub online_offset: u32,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct AreaLayout {
    pub zone: u32,
    pub change_key: u32,
}

// Defaults only deserialize sparse captures recorded before these fields were discovered.
fn archived_area() -> Result<AreaLayout, String> {
    Ok(AreaLayout {
        zone: 0x98,
        change_key: 0x114,
    })
}
fn archived_local() -> Result<u32, String> {
    Ok(0x5b8)
}
fn archived_stride() -> u32 {
    0x210
}
fn archived_online() -> u32 {
    0x202
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct GoldLayout {
    pub server_offset: u32,
    pub data_offset: u32,
    pub value_offset: u32,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct PanelLayout {
    pub root_rva: u64,
    pub flags_offset: u32,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Layout {
    pub root_rva: u64,
    pub ingame_data_offset: u32,
    #[serde(default = "archived_area")]
    pub area: Result<AreaLayout, String>,
    #[serde(default = "archived_local")]
    pub local_entities_offset: Result<u32, String>,
    #[serde(default = "player::missing")]
    pub player: Result<PlayerLayout, String>,
    pub gold: Result<GoldLayout, String>,
    pub panels: Result<PanelLayout, String>,
    #[serde(default = "missing_social")]
    pub social: Result<SocialLayout, String>,
    #[serde(default = "missing_entities")]
    pub entities: Result<EntityLayout, String>,
    pub component_getters: BTreeMap<u32, String>,
    pub image_size: u32,
    pub image_sha256: String,
}

impl Layout {
    pub fn read(path: &Path) -> Result<Self, String> {
        let metadata = path.metadata().map_err(|e| e.to_string())?;
        if metadata.len() > 256 * 1024 * 1024 {
            return Err("PoE2 executable exceeds 256 MiB".into());
        }
        Self::discover(&std::fs::read(path).map_err(|e| e.to_string())?)
    }

    pub fn discover(bytes: &[u8]) -> Result<Self, String> {
        Self::discover_with_server(bytes).map(|(layout, _)| layout)
    }

    // Preserve the common prerequisite for diagnostics without adding
    // discovery-only fields to the saved layout used for replay.
    pub(crate) fn discover_with_server(
        bytes: &[u8],
    ) -> Result<(Self, Result<u32, String>), String> {
        let image = PeFile::from_bytes(bytes).map_err(|e| format!("PoE2 PE: {e}"))?;
        let root = signature::<2>(image, "game root", ROOT)?[1];
        let (ingame, zone) = ingame_data(image)?;
        section(image, root, 8, true)?;
        let server = (|| {
            let a = optional_signature::<2>(image, "server data", SERVER_DATA)?;
            let b = optional_signature::<2>(image, "server collection", SERVER_COLLECTION)?;
            if a.zip(b).is_some_and(|(a, b)| a[1] != b[1]) {
                return Err("conflicting PoE2 server data operands".into());
            }
            let offset = a.or(b).ok_or("PoE2 server data not found")?[1];
            field(offset, 8)?;
            Ok(offset)
        })();
        // Both provider generations take the local-player vector immediately after the server pointer.
        let local_entities_offset = server.clone().and_then(|offset| {
            field(offset + 8, 8)?;
            Ok(offset + 8)
        });
        let area = (|| {
            let zone = zone?;
            let change_key = agreed_operand(image, "area tile hash", TILE_HASH, |s| {
                image
                    .derva_slice::<u16>(s[1], 12)
                    .ok()
                    .filter(|text| text.iter().copied().eq("Tile hash: \0".encode_utf16()))
                    .map(|_| s[2])
            })?;
            let area = AreaLayout { zone, change_key };
            area.validate()?;
            Ok(area)
        })();
        let gold = (|| {
            let server_offset = server.clone()?;
            let fields = signature::<3>(image, "gold", GOLD)?;
            let gold = GoldLayout {
                server_offset,
                data_offset: fields[1],
                value_offset: fields[2],
            };
            gold.validate()?;
            Ok(gold)
        })();
        let panels = (|| {
            let root = signature::<2>(image, "UI root", UI_ROOT)?[1];
            section(image, root, 24, true)?;
            let flags_offset = signature::<2>(image, "UI visibility", VISIBILITY)?[1];
            field(flags_offset, 4)?;
            Ok(PanelLayout {
                root_rva: root.into(),
                flags_offset,
            })
        })();
        let social = (|| {
            let server_offset = server.clone()?;
            let records = optional_signature::<3>(image, "social records", SOCIAL_RECORDS)?;
            let party = signature::<3>(image, "party", PARTY)?;
            let iteration = signature::<5>(image, "social iteration", SOCIAL_ITERATION)?;
            if records.is_some_and(|r| r[1..3] != iteration[1..3]) {
                return Err("social iteration is over a different vector".into());
            }
            if iteration[1] != iteration[2].saturating_add(8)
                || party[1] != party[2].saturating_add(8)
            {
                return Err("inconsistent PoE2 social vector operands".into());
            }
            let layout = SocialLayout {
                server_offset,
                records_offset: iteration[2],
                party_offset: party[2],
                record_stride: iteration[4],
                online_offset: iteration[3],
            };
            layout.validate()?;
            Ok(layout)
        })();
        let component_getters = component_getters(image)?;
        let layout = Self {
            root_rva: root.into(),
            player: player::discover(image, &component_getters),
            ingame_data_offset: ingame,
            area,
            local_entities_offset,
            gold,
            panels,
            social,
            entities: (|| {
                let fields = signature::<4>(image, "entity tree", ENTITIES)?;
                let confirm = signature::<3>(image, "entity tree confirmation", ENTITIES_CONFIRM)?;
                if fields[1] != confirm[1]
                    || fields[2] != confirm[2]
                    || fields[2] != fields[3].saturating_add(4)
                {
                    return Err("inconsistent PoE2 entity tree operands".into());
                }
                let layout = EntityLayout {
                    tree_offset: fields[1],
                    id_offset: fields[3],
                };
                layout.validate()?;
                Ok(layout)
            })(),
            component_getters,
            image_size: image.optional_header().SizeOfImage,
            image_sha256: format!("{:x}", Sha256::digest(bytes)),
        };
        layout.validate()?;
        Ok((layout, server))
    }

    pub fn validate(&self) -> Result<(), String> {
        let image_pointer = |rva: u64| {
            rva.is_multiple_of(8)
                && rva >= 4096
                && rva
                    .checked_add(24)
                    .is_some_and(|end| end <= u64::from(self.image_size))
        };
        if !image_pointer(self.root_rva)
            || self.image_sha256.len() != 64
            || !self.image_sha256.bytes().all(|c| c.is_ascii_hexdigit())
            || self.component_getters.len() > 2048
            || self
                .component_getters
                .iter()
                .any(|(rva, name)| *rva < 4096 || *rva >= self.image_size || !component_name(name))
        {
            return Err("invalid PoE2 native layout".into());
        }
        field(self.ingame_data_offset, 8)?;
        if let Ok(area) = &self.area {
            area.validate()?;
        }
        if let Ok(local) = self.local_entities_offset {
            field(local, 8)?;
        }
        if let Ok(player) = &self.player {
            player.validate()?;
        }
        if let Ok(gold) = &self.gold {
            gold.validate()?;
        }
        if let Ok(panels) = &self.panels {
            if !image_pointer(panels.root_rva) {
                return Err("invalid PoE2 UI root".into());
            }
            field(panels.flags_offset, 4)?;
        }
        if let Ok(social) = &self.social {
            social.validate()?;
        }
        if let Ok(entities) = &self.entities {
            entities.validate()?;
        }
        Ok(())
    }
}

fn missing_entities() -> Result<EntityLayout, String> {
    Err("entity bindings are absent from this capture".into())
}

impl EntityLayout {
    fn validate(&self) -> Result<(), String> {
        field(self.tree_offset, 8)?;
        field(self.id_offset, 4)
    }
}

fn missing_social() -> Result<SocialLayout, String> {
    Err("social bindings are absent from this capture".into())
}

impl SocialLayout {
    fn validate(&self) -> Result<(), String> {
        field(self.server_offset, 8)?;
        field(self.records_offset, 8)?;
        field(self.party_offset, 8)?;
        if !(0x88..=0x1000).contains(&self.record_stride)
            || !self.record_stride.is_multiple_of(8)
            || !(0x82..self.record_stride).contains(&self.online_offset)
        {
            return Err("invalid PoE2 social record shape".into());
        }
        if self.records_offset.abs_diff(self.party_offset) < 24 {
            return Err("overlapping PoE2 social vectors".into());
        }
        Ok(())
    }
}

impl AreaLayout {
    fn validate(&self) -> Result<(), String> {
        field(self.zone, 8)?;
        field(self.change_key, 4)?;
        if self.change_key.abs_diff(self.zone) < 8 {
            return Err("overlapping PoE2 area fields".into());
        }
        Ok(())
    }
}

fn zone_offset(image: PeFile<'_>, ingame: u32) -> Result<u32, String> {
    agreed_operand(image, "zone town check", ZONE_TOWN, |s| {
        (s[1] == ingame).then_some(s[2])
    })
}

fn ingame_data(image: PeFile<'_>) -> Result<(u32, Result<u32, String>), String> {
    let legacy =
        optional_signature::<2>(image, "in-game data", LEGACY_INGAME_DATA)?.map(|site| site[1]);
    // Resource IDs change. Two distinct queries must call the same routine on the
    // same collection, reload the same state and agree with the separate town check.
    let pattern = pelite::pattern::parse(AREA_QUERY).map_err(|e| e.to_string())?;
    let scanner = image.scanner();
    let mut matches = scanner.matches(&pattern, image.headers().code_range());
    let mut site = [0; 9];
    let mut first = None;
    let mut confirmed = false;
    while matches.next(&mut site) {
        let [
            _,
            load,
            state,
            id,
            collection,
            target,
            load_again,
            reload,
            zone,
        ] = site;
        // mov rcx,[base+disp32] followed by mov rax,[base+disp32], same base.
        if load & 0xf8 != 0x88
            || load & 7 == 4
            || load_again != load - 8
            || state != reload
            || !image.headers().code_range().contains(&target)
        {
            return Err("inconsistent PoE2 in-game data query".into());
        }
        let key = (state, collection, target, zone);
        let (previous, first_id) = *first.get_or_insert((key, id));
        if key != previous || legacy.is_some_and(|offset| offset != state) {
            return Err("conflicting PoE2 in-game data operands".into());
        }
        confirmed |= first_id != id;
    }
    if let Some(((state, _, _, zone), _)) = first.filter(|_| confirmed) {
        field(state, 8)?;
        field(zone, 8)?;
        if zone_offset(image, state)? != zone {
            return Err("inconsistent PoE2 in-game data zone".into());
        }
        return Ok((state, Ok(zone)));
    }
    let state = legacy.ok_or("PoE2 in-game data signature not found")?;
    Ok((state, zone_offset(image, state)))
}

fn agreed_operand(
    image: PeFile<'_>,
    label: &str,
    source: &str,
    select: impl Fn([u32; 3]) -> Option<u32>,
) -> Result<u32, String> {
    let pattern = pelite::pattern::parse(source).map_err(|e| format!("{label} pattern: {e}"))?;
    let scanner = image.scanner();
    let mut matches = scanner.matches(&pattern, image.headers().code_range());
    let mut found = [0; 3];
    let mut value = None;
    while matches.next(&mut found) {
        if let Some(next) = select(found) {
            if value.replace(next).is_some_and(|v| v != next) {
                return Err(format!("conflicting PoE2 {label} operands"));
            }
        }
    }
    value.ok_or_else(|| format!("PoE2 {label} not found"))
}

impl GoldLayout {
    fn validate(&self) -> Result<(), String> {
        field(self.server_offset, 8)?;
        field(self.data_offset, 8)?;
        field(self.value_offset, 4)
    }
}

fn field(offset: u32, alignment: u32) -> Result<(), String> {
    if !(8..0x10000).contains(&offset) || !offset.is_multiple_of(alignment) {
        Err("invalid PoE2 field offset".into())
    } else {
        Ok(())
    }
}

fn component_getters(image: PeFile<'_>) -> Result<BTreeMap<u32, String>, String> {
    let scanner = image.scanner();
    let mut result = BTreeMap::new();
    let pattern = pelite::pattern::parse("48 8d 05 ${'} c3").map_err(|e| e.to_string())?;
    let mut matches = scanner.matches(&pattern, image.headers().code_range());
    let mut found = [0; 2];
    while matches.next(&mut found) {
        let Ok(bytes) = image.derva_slice::<u8>(found[1], 64) else {
            continue;
        };
        let Some(end) = bytes.iter().position(|b| *b == 0) else {
            continue;
        };
        let Ok(name) = std::str::from_utf8(&bytes[..end]) else {
            continue;
        };
        if component_name(name) {
            result.insert(found[0], name.to_owned());
        }
        if result.len() > 2048 {
            return Err("too many PoE2 component name getters".into());
        }
    }
    Ok(result)
}

fn component_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() < 64
        && name.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')
}

fn signature<const N: usize>(
    image: PeFile<'_>,
    label: &str,
    source: &str,
) -> Result<[u32; N], String> {
    optional_signature(image, label, source)?
        .ok_or_else(|| format!("PoE2 {label} signature not found"))
}

fn optional_signature<const N: usize>(
    image: PeFile<'_>,
    label: &str,
    source: &str,
) -> Result<Option<[u32; N]>, String> {
    let pattern = pelite::pattern::parse(source).map_err(|e| format!("{label} pattern: {e}"))?;
    let scanner = image.scanner();
    let mut matches = scanner.matches(&pattern, image.headers().code_range());
    let mut found = [0; N];
    if !matches.next(&mut found) {
        return Ok(None);
    }
    if matches.next(&mut [0; N]) {
        return Err(format!("ambiguous PoE2 {label} signature"));
    }
    Ok(Some(found))
}

fn section(image: PeFile<'_>, rva: u32, size: u32, writable: bool) -> Result<(), String> {
    if image.section_headers().iter().any(|section| {
        section.Characteristics & 0x2000_0000 == 0
            && section.Characteristics & 0x4000_0000 != 0
            && (!writable || section.Characteristics & 0x8000_0000 != 0)
            && rva >= section.VirtualAddress
            && u64::from(rva) + u64::from(size)
                <= u64::from(section.VirtualAddress) + u64::from(section.VirtualSize)
    }) {
        Ok(())
    } else {
        Err(format!(
            "PoE2 binding 0x{rva:x} is outside expected image data"
        ))
    }
}

#[cfg(test)]
mod tests;
