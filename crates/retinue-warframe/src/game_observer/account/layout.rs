use pelite::pe64::{Pe, PeFile};
use serde::Serialize;

use crate::game_observer::{
    executable,
    executable::{function_range, signature},
};

#[derive(Clone, Copy, Debug, Serialize)]
pub(crate) struct Layout {
    pub(crate) registry_rva: u64,
    pub(crate) registry_offset: u64,
    pub(crate) selector_rva: u64,
    pub(crate) profiles_offset: u64,
    pub(crate) identity_slot: u64,
    pub(crate) seed_getter_rva: u64,
    #[serde(flatten)]
    pub(crate) identifiers: Identifiers,
    pub(crate) code_start: u64,
    pub(crate) code_end: u64,
}

#[derive(Clone, Copy, Debug, Serialize)]
#[serde(untagged)]
pub(crate) enum Identifiers {
    Text {
        primary_id_offset: u64,
        platform_id_offset: u64,
    },
    Packed {
        preferred_offset: u64,
        alternate_offset: u64,
    },
}

impl Identifiers {
    pub(super) fn offsets(self) -> (u64, u64) {
        match self {
            Self::Text {
                primary_id_offset,
                platform_id_offset,
            } => (platform_id_offset, primary_id_offset),
            Self::Packed {
                preferred_offset,
                alternate_offset,
            } => (preferred_offset, alternate_offset),
        }
    }
}

const SELECTOR: &str = "
    ' 48 8b 99 u4 48 8b f2 8b 81 u4 48 8b f9 48 03 c3 48 3b d8 74 ?
    [0-16] 48 8b 03 48 8b 08 48 85 c9 74 ? 48 8b 01 ff 50 u1
    48 3b c6 74 ? 8b 87 u4 48 83 c3 08 48 03 87 u4 48 3b d8 75 ?
";
const SEED: &str = "
    ' 0f b6 91 u4 80 fa ff 75 ? 8b 81 u4 48 a9 ff ff ff 0f b8 00 00 00 00 eb ?
    33 c0 80 fa 0f 0f 95 c0 4c 8d 81 u4 48 c1 e0 u1
    ba 0f 00 00 00 4c 03 c0 4d 0f be 48 0f 49 2b d1 41 80 f9 ff 75 ?
    41 8b 40 08 25 ff ff ff 0f eb ? 48 8b c2 48 83 f8 08 0f 82 ????
    [0-16] b9 06 00 00 00 41 80 f9 ff 75 ?
    [0-32] 48 3b c1 49 8d 50 02 48 0f 47 c1
    [0-32] 41 b8 10 00 00 00 [0-16] 33 d2 e8 ????
";

const PACKED_SEED: &str = "
    ' 48 8b d9 48 81 c1 u4 e8 ${ ' 8b 41 08 0b 41 04 0b 01 0f 94 c0 c3 }
    84 c0 b9 u4 ba u4 0f 45 d1 b9 u4 44 0f b6 04 1a ba u4
    41 c1 e0 08 84 c0 0f 45 d1 0f b6 0c 1a ba u4 44 0b c1 b9 u4
    41 c1 e0 08 84 c0 0f 45 ca 0f b6 04 19 41 0b c0
";

pub(crate) fn discover(bytes: &[u8]) -> Result<Layout, String> {
    let image = PeFile::from_bytes(bytes).map_err(|error| format!("invalid PE: {error}"))?;
    let (registry_rva, registry_offset, _) = executable::registry(image)?;
    let selector = signature::<7>(image, "primary profile selector", SELECTOR)?;
    if !field(selector[2])
        || selector[3] != selector[2] + 8
        || selector[5] != selector[3]
        || selector[6] != selector[2]
        || selector[4] >= 512
        || !selector[4].is_multiple_of(8)
    {
        return Err("inconsistent player profile vector".into());
    }
    let code = image.headers().code_range();
    let text =
        executable::optional_signature_in::<6>(image, "account seed getter", SEED, code.clone())?;
    let packed = executable::optional_signature_in::<10>(
        image,
        "packed account seed getter",
        PACKED_SEED,
        code.clone(),
    )?;
    let (getter, identifiers) = match (text, packed) {
        (Some(seed), None) => {
            if !field(seed[4]) || !(4..=8).contains(&seed[5]) {
                return Err("invalid account identifier fields".into());
            }
            let platform = seed[4] + (1 << seed[5]);
            if seed[2] != platform + 15 || seed[3] != platform + 8 || !field(platform) {
                return Err("account identifier accessors disagree".into());
            }
            (
                seed[0],
                Identifiers::Text {
                    primary_id_offset: seed[4].into(),
                    platform_id_offset: platform.into(),
                },
            )
        }
        (None, Some([start, _, first, empty, b1, a1, b2, a2, b3, a3])) => {
            let second = b1
                .checked_sub(1)
                .filter(|&v| field(v))
                .ok_or("invalid alternate account identifier")?;
            if !code.contains(&empty)
                || !field(first)
                || first.abs_diff(second) < 12
                || [a1, a2, a3] != [first + 1, first + 2, first + 3]
                || [b2, b3] != [second + 2, second + 3]
            {
                return Err("packed account identifier accessors disagree".into());
            }
            (
                start,
                Identifiers::Packed {
                    preferred_offset: first.into(),
                    alternate_offset: second.into(),
                },
            )
        }
        (None, None) => return Err("account seed getter signature not found".into()),
        _ => return Err("ambiguous account seed getter representations".into()),
    };
    Ok(Layout {
        registry_rva,
        registry_offset,
        selector_rva: function_range(image, selector[0])?.start.into(),
        profiles_offset: selector[2].into(),
        identity_slot: selector[4].into(),
        seed_getter_rva: function_range(image, getter)?.start.into(),
        identifiers,
        code_start: code.start.into(),
        code_end: code.end.into(),
    })
}

fn field(offset: u32) -> bool {
    (24..0x10000).contains(&offset) && offset.is_multiple_of(8)
}

#[cfg(test)]
pub(super) mod tests;
