use std::collections::{BTreeMap, BTreeSet};

use iced_x86::{Code, Decoder, DecoderOptions, Instruction, OpKind, Register};
use pelite::pe64::{Pe, PeFile, image::RUNTIME_FUNCTION};
use serde::{Deserialize, Serialize};

// These identify the constructed controls, not whichever panel currently
// occupies the left or right side of the screen.
const LABELS: [(&str, &str); 5] = [
    ("inventory", "Art/2DArt/UIImages/InGame/InventoryPanel/"),
    ("stash", "stash_control"),
    (
        "passive_tree",
        "Art/2DArt/UIImages/Common/FourIconPassivePointRefundAll",
    ),
    (
        "character_sheet",
        "Art/2DArt/UIImages/InGame/CharacterPanel/",
    ),
    ("market", "EshopMainPage"),
];

// Two stash controls have the same constructor. Only the primary one is
// tested alongside inventory. Both loads use the panel visibility flag.
const INVENTORY_STASH: &str = "48 8b 81 u4 [0-12] 48 85 c0 ( 74 ? | 0f 84 ???? )
    8b 80 u4 c1 e8 0b a8 01 ( 74 ? | 0f 84 ???? )
    48 8b 81 u4 48 85 c0 ( 74 ? | 0f 84 ???? ) 8b 80 u4 c1 e8 0b a8 01";

#[derive(Clone, Copy, Debug, Deserialize, Eq, Ord, PartialEq, PartialOrd, Serialize)]
pub struct PanelSlot {
    pub offset: u32,
    pub vtable_rva: u32,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct PanelLayout {
    pub root_rva: u64,
    pub flags_offset: u32,
    #[serde(default)]
    pub slots: BTreeMap<String, PanelSlot>,
}

impl PanelLayout {
    pub(crate) fn check(&self) -> Result<(), String> {
        if self.slots.len() == LABELS.len() {
            return Ok(());
        }
        for (name, _) in LABELS {
            if !self.slots.contains_key(name) {
                return Err(format!("missing or ambiguous PoE2 {name} panel binding"));
            }
        }
        Ok(())
    }

    pub(super) fn validate(&self, image_size: u32) -> Result<(), String> {
        let mut fields = BTreeSet::new();
        let mut types = BTreeSet::new();
        for (name, slot) in &self.slots {
            super::field(slot.offset, 8)?;
            if !LABELS.iter().any(|(key, _)| key == name)
                || !fields.insert(slot.offset)
                || !types.insert(slot.vtable_rva)
                || !slot.vtable_rva.is_multiple_of(8)
                || !(4096..=image_size.saturating_sub(8)).contains(&slot.vtable_rva)
            {
                return Err(format!("invalid PoE2 {name} panel binding"));
            }
        }
        Ok(())
    }
}

struct CodeIndex<'a> {
    image: PeFile<'a>,
    functions: &'a [RUNTIME_FUNCTION],
}

impl<'a> CodeIndex<'a> {
    fn function(&self, start: u32, limit: usize) -> Option<Decoder<'a>> {
        let index = self
            .functions
            .binary_search_by_key(&start, |f| f.BeginAddress)
            .ok()?;
        let size = self.functions[index].EndAddress.checked_sub(start)? as usize;
        if size > limit {
            return None;
        }
        let bytes = self.image.derva_slice(start, size).ok()?;
        Some(Decoder::with_ip(
            64,
            bytes,
            start.into(),
            DecoderOptions::NONE,
        ))
    }

    fn label(&self, rva: u32) -> Option<&'static str> {
        let units = self.image.derva_slice::<u16>(rva, 64).ok()?;
        LABELS.iter().find_map(|&(name, label)| {
            units
                .iter()
                .copied()
                .take(label.len())
                .eq(label.encode_utf16())
                .then_some(name)
        })
    }

    fn is_table(&self, rva: u32) -> bool {
        if !rva.is_multiple_of(8) || super::section(self.image, rva, 8, false).is_err() {
            return false;
        }
        self.image
            .derva::<u64>(rva)
            .ok()
            .and_then(|value| value.checked_sub(self.image.optional_header().ImageBase))
            .and_then(|value| u32::try_from(value).ok())
            .is_some_and(|rva| self.image.headers().code_range().contains(&rva))
    }

    fn constructor(&self, start: u32) -> Option<(&'static str, u32)> {
        let mut code = self.function(start, 32 * 1024)?;
        let mut table = None;
        let mut label = None;
        let mut init = None;
        let mut last = Instruction::default();
        while code.can_decode() {
            let ins = code.decode();
            if ins.is_invalid() {
                return None;
            }
            if let Some(rva) = reference(&ins)
                && let Some(name) = self.label(rva)
                && label.replace(name).is_some_and(|prev| prev != name)
            {
                return None;
            }
            if table.is_none()
                && ins.code() == Code::Mov_rm64_r64
                && ins.op0_kind() == OpKind::Memory
                && ins.memory_displacement64() == 0
                && ins.memory_index() == Register::None
                && !matches!(ins.memory_base(), Register::None | Register::RSP)
                && ins.op1_register() == last.op0_register()
                && let Some(rva) = reference(&last)
                && self.is_table(rva)
            {
                table = Some(rva);
            }
            if ins.code() == Code::Call_rel32_64 && code.max_position() - code.position() <= 128 {
                init = u32::try_from(ins.near_branch_target()).ok();
            }
            last = ins;
        }
        let table = table?;
        // Character panel artwork is loaded by the final initialization
        // helper. Never follow arbitrary nested calls to child controls.
        if label.is_none() {
            let child = self.function(init?, 32 * 1024)?;
            if child
                .into_iter()
                .filter_map(|ins| reference(&ins))
                .any(|rva| self.label(rva) == Some("character_sheet"))
            {
                label = Some("character_sheet");
            }
        }
        Some((label?, table))
    }

    fn factory(&self, start: u32) -> Option<(&'static str, u32)> {
        let code = self.function(start, 1024)?;
        let mut matches = code
            .into_iter()
            .filter(|ins| ins.code() == Code::Call_rel32_64)
            .filter_map(|ins| self.constructor(u32::try_from(ins.near_branch_target()).ok()?));
        let result = matches.next()?;
        matches.next().is_none().then_some(result)
    }

    // Re-decode from the function boundary: a byte match inside an operand
    // is not evidence of a factory call or of the register owning the slot.
    fn stores(&self, start: u32) -> BTreeMap<Register, Vec<(u32, u32)>> {
        let mut stores = BTreeMap::<_, Vec<_>>::new();
        let Some(code) = self.function(start, 128 * 1024) else {
            return stores;
        };
        let mut call = None;
        for ins in code {
            if let Some(factory) = call
                && ins.code() == Code::Mov_rm64_r64
                && ins.op0_kind() == OpKind::Memory
                && ins.op1_register() == Register::RAX
                && ins.memory_index() == Register::None
                && !matches!(ins.memory_base(), Register::None | Register::RSP)
                && let Ok(offset) = u32::try_from(ins.memory_displacement64())
                && super::field(offset, 8).is_ok()
            {
                stores
                    .entry(ins.memory_base())
                    .or_default()
                    .push((offset, factory));
            }
            call = if ins.code() == Code::Call_rel32_64 {
                u32::try_from(ins.near_branch_target()).ok()
            } else {
                None
            };
        }
        stores
    }

    fn bind_owner(
        &self,
        stores: &[(u32, u32)],
        pairs: &BTreeSet<(u32, u32)>,
    ) -> Option<BTreeMap<String, PanelSlot>> {
        let fields: BTreeSet<_> = stores.iter().map(|&(offset, _)| offset).collect();
        let witnesses: Vec<_> = pairs
            .iter()
            .copied()
            .filter(|(a, b)| fields.contains(a) && fields.contains(b))
            .collect();
        if witnesses.is_empty() {
            return None;
        }
        let mut bindings = BTreeMap::<_, BTreeSet<_>>::new();
        for &(offset, factory) in stores {
            let Some((name, vtable_rva)) = self.factory(factory) else {
                continue;
            };
            bindings
                .entry(name)
                .or_default()
                .insert(PanelSlot { offset, vtable_rva });
        }
        // Narrow the pairs by both identities when available. If one
        // constructor loses its label, the other can still identify the
        // owner, but we never infer the missing panel from position alone.
        let matches = |name, offset| {
            bindings
                .get(name)
                .is_none_or(|slots| slots.iter().any(|s| s.offset == offset))
        };
        if bindings.len() < 2
            || !(bindings.contains_key("inventory") || bindings.contains_key("stash"))
        {
            return None;
        }
        let valid: Vec<_> = witnesses
            .into_iter()
            .filter(|&(a, b)| matches("inventory", a) && matches("stash", b))
            .collect();
        if valid.is_empty() {
            return None;
        }
        let mut slots = BTreeMap::new();
        for (name, mut candidates) in bindings {
            match name {
                "inventory" => candidates.retain(|s| valid.iter().any(|&(a, _)| a == s.offset)),
                "stash" => candidates.retain(|s| valid.iter().any(|&(_, b)| b == s.offset)),
                _ => {}
            }
            if candidates.len() == 1 {
                slots.insert(name.into(), candidates.pop_first()?);
            }
        }
        Some(slots)
    }
}

fn reference(ins: &Instruction) -> Option<u32> {
    (ins.code() == Code::Lea_r64_m && ins.is_ip_rel_memory_operand())
        .then(|| u32::try_from(ins.ip_rel_memory_address()).ok())
        .flatten()
}

fn visibility_pairs(image: PeFile<'_>, flags: u32) -> Result<BTreeSet<(u32, u32)>, String> {
    let pattern = pelite::pattern::parse(INVENTORY_STASH).map_err(|e| e.to_string())?;
    let scanner = image.scanner();
    let mut sites = scanner.matches(&pattern, image.headers().code_range());
    let mut pairs = BTreeSet::new();
    let mut found = [0; 5];
    while sites.next(&mut found) {
        let [_, first, a, second, b] = found;
        if a == flags
            && b == flags
            && first != second
            && super::field(first, 8).is_ok()
            && super::field(second, 8).is_ok()
        {
            pairs.insert((first, second));
        }
    }
    if pairs.is_empty() || pairs.len() > 64 {
        return Err("missing or excessive PoE2 visibility pairs".into());
    }
    Ok(pairs)
}

pub(super) fn discover(image: PeFile<'_>, root: u32, flags: u32) -> Result<PanelLayout, String> {
    let pairs = visibility_pairs(image, flags)?;
    let table = image
        .exception()
        .map_err(|e| format!("panel function table: {e}"))?;
    if !table.check_sorted() {
        return Err("invalid panel function table order".into());
    }
    let index = CodeIndex {
        image,
        functions: table.image(),
    };

    // Shortlist functions before decoding the few possible initializers.
    let pattern =
        pelite::pattern::parse("e8 ???? ( 48 | 49 ) 89 u1 u4").map_err(|e| e.to_string())?;
    let scanner = image.scanner();
    let mut sites = scanner.matches(&pattern, image.headers().code_range());
    let mut found = [0; 3];
    let mut candidates = BTreeSet::new();
    while sites.next(&mut found) {
        let [site, mode, offset] = found;
        if mode & 0xf8 != 0x80 || mode & 7 == 4 || !pairs.iter().any(|&(a, _)| a == offset) {
            continue;
        }
        let end = index.functions.partition_point(|f| f.BeginAddress <= site);
        if let Some(f) = index.functions[..end]
            .last()
            .filter(|f| site < f.EndAddress)
        {
            candidates.insert(f.BeginAddress);
            if candidates.len() > 256 {
                return Err("too many PoE2 UI initializers".into());
            }
        }
    }
    let mut result = None;
    for start in candidates {
        for stores in index.stores(start).values() {
            let Some(slots) = index.bind_owner(stores, &pairs) else {
                continue;
            };
            let layout = PanelLayout {
                root_rva: root.into(),
                flags_offset: flags,
                slots,
            };
            layout.validate(image.optional_header().SizeOfImage)?;
            if result.replace(layout).is_some() {
                return Err("ambiguous PoE2 UI initializer".into());
            }
        }
    }
    result.ok_or_else(|| "PoE2 inventory panel initializer not found".into())
}
