use std::collections::{BTreeMap, BTreeSet};

use iced_x86::{Code, Decoder, DecoderOptions, Mnemonic, OpKind, Register};
use pelite::pe64::{Pe, PeFile};
use serde::{Deserialize, Serialize};

#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct PlayerLayout {
    pub name: u32,
    pub level: u32,
    pub experience: Result<u32, String>,
}

pub(super) fn missing() -> Result<PlayerLayout, String> {
    Err("capture has no player field bindings".into())
}

impl PlayerLayout {
    pub(super) fn validate(&self) -> Result<(), String> {
        super::field(self.name, 8)?;
        super::field(self.level, 1)?;
        let name = self.name..self.name + 32;
        if name.contains(&self.level) {
            return Err("player level overlaps name".into());
        }
        if let Ok(xp) = self.experience {
            super::field(xp, 4)?;
            if name.contains(&xp) || (xp..xp + 4).contains(&self.level) {
                return Err("player experience overlaps another field".into());
            }
        }
        Ok(())
    }
}

// The component's diagnostic printer and type-name getter are neighboring
// virtual methods. Bound decoding to their PE functions, not a fixed slot or a
// byte pattern for one compiler's instruction scheduling.
pub(super) fn discover(
    image: PeFile<'_>,
    getters: &BTreeMap<u32, String>,
) -> Result<PlayerLayout, String> {
    let base = image.optional_header().ImageBase;
    let names: Vec<_> = getters
        .iter()
        .filter(|(_, s)| *s == "Player")
        .filter_map(|(&rva, _)| base.checked_add(u64::from(rva)))
        .collect();
    if names.is_empty() {
        return Err("Player component getter is unavailable".into());
    }
    let table = image
        .exception()
        .map_err(|e| format!("player function table: {e}"))?;
    if !table.check_sorted() {
        return Err("invalid player function table order".into());
    }
    let functions = table.image();
    let mut methods = BTreeSet::new();
    for section in image.section_headers() {
        if section.Characteristics & 0xe000_0000 != 0x4000_0000 {
            continue;
        }
        let size = section.SizeOfRawData.min(section.VirtualSize) as usize;
        let Ok(words) = image.derva_slice::<u64>(section.VirtualAddress, size / 8) else {
            continue;
        };
        for (index, word) in words.iter().enumerate() {
            if !names.contains(word) {
                continue;
            }
            for &value in &words[index.saturating_sub(8)..(index + 9).min(words.len())] {
                if let Some(rva) = value.checked_sub(base).and_then(|v| u32::try_from(v).ok())
                    && image.headers().code_range().contains(&rva)
                {
                    methods.insert(rva);
                }
            }
            if methods.len() > 512 {
                return Err("too many Player method candidates".into());
            }
        }
    }
    let mut identities = BTreeSet::new();
    let mut experience = BTreeSet::new();
    for rva in methods {
        let Ok(i) = functions.binary_search_by_key(&rva, |f| f.BeginAddress) else {
            continue;
        };
        let size = functions[i].EndAddress.saturating_sub(rva) as usize;
        if !(32..=8192).contains(&size) {
            continue;
        }
        let Ok(bytes) = image.derva_slice::<u8>(rva, size) else {
            continue;
        };
        let fields = printer(image, rva, bytes);
        if !fields.name.is_empty() && !fields.level.is_empty() {
            for name in fields.name {
                for &level in &fields.level {
                    identities.insert((name, level));
                }
            }
            experience.extend(fields.xp);
        }
    }
    let (name, level) = unique(identities, "name and level")?;
    let layout = PlayerLayout {
        name,
        level,
        experience: unique(experience, "experience"),
    };
    layout.validate()?;
    Ok(layout)
}

fn unique<T>(values: BTreeSet<T>, field: &str) -> Result<T, String> {
    match values.len() {
        0 => Err(format!("Player {field} not found")),
        1 => Ok(values.into_iter().next().unwrap()),
        _ => Err(format!("ambiguous Player {field}")),
    }
}

#[derive(Default)]
struct Fields {
    name: BTreeSet<u32>,
    level: BTreeSet<u32>,
    xp: BTreeSet<u32>,
}

fn printer(image: PeFile<'_>, rva: u32, bytes: &[u8]) -> Fields {
    use Register::*;
    let mut fields = Fields::default();
    let mut owner = Register::None;
    let mut prologue = true;
    let mut label = String::new();
    let mut remaining = 0;
    for ins in Decoder::with_ip(64, bytes, rva.into(), DecoderOptions::NONE) {
        if ins.is_invalid() {
            break;
        }
        if prologue
            && ins.mnemonic() == Mnemonic::Mov
            && ins.op1_register() == RCX
            && matches!(
                ins.op0_register(),
                RBX | RSI | RDI | RBP | R12 | R13 | R14 | R15
            )
        {
            owner = ins.op0_register();
        }
        if ins.mnemonic() == Mnemonic::Call {
            prologue = false;
        }
        if ins.mnemonic() == Mnemonic::Lea && ins.is_ip_rel_memory_operand() {
            label.clear();
            if let Ok(address) = u32::try_from(ins.ip_rel_memory_address())
                && let Ok(units) = image.derva_slice::<u16>(address, 24)
                && let Some(end) = units.iter().position(|v| *v == 0)
            {
                label = String::from_utf16_lossy(&units[..end]);
            }
            remaining = 10;
        }
        if remaining == 0 {
            continue;
        }
        remaining -= 1;
        if owner == Register::None
            || ins.op1_kind() != OpKind::Memory
            || ins.memory_base() != owner
            || ins.memory_index() != Register::None
        {
            continue;
        }
        let Ok(offset) = u32::try_from(ins.memory_displacement64()) else {
            continue;
        };
        match (label.trim_end_matches([' ', ':']), ins.code()) {
            ("Character Name", Code::Lea_r64_m) => fields.name.insert(offset),
            ("Level", Code::Movzx_r32_rm8 | Code::Movsx_r32_rm8) => fields.level.insert(offset),
            ("Experience", Code::Mov_r32_rm32) => fields.xp.insert(offset),
            _ => continue,
        };
    }
    fields
}
