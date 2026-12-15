use iced_x86::{Code, Decoder, DecoderOptions, Register};
use pelite::pe64::{Pe, PeFile};
use serde::Serialize;

use super::super::executable::{self, function_range, signature, signature_in};

#[derive(Clone, Copy, Debug, Eq, PartialEq, Serialize)]
pub(crate) struct InventoryLayout {
    pub(crate) global_registry_rva: u64,
    pub(crate) global_registry_offset: u64,
    pub(crate) resources: executable::ResourceLayout,
    pub(crate) profile_descriptor_rva: u64,
    pub(crate) sync_offset: u64,
    pub(crate) misc_offset: u64,
    pub(crate) recipes_offset: u64,
    pub(crate) pending_offset: u64,
    pub(crate) count_mask: u32,
    pub(crate) check_mask: u32,
    pub(crate) count_rotation: u32,
    pub(crate) address_shift: u32,
    #[serde(skip_serializing_if = "QuantityMode::is_xor")]
    pub(crate) quantity_mode: QuantityMode,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum QuantityMode {
    Xor,
    SubtractAddress,
}

impl QuantityMode {
    fn is_xor(&self) -> bool {
        *self == Self::Xor
    }
}

const PENDING: &str = r#"
    ' 4c 8b c6
    48 8d 15 ${ "PendingRecipes" 00 } e8 ${'}
"#;
const INVENTORY: &str = "
    ' 48 8b ce
    e8 ${ 48 8b c2 45 33 c9 48 8b d1 45 33 c0 48 8b c8 e9 ${'} }
";
const SYNC: &str = r#"
    ' 48 8b ce e8 ???? 48 8b 06 48 8b ce ff 50 60
    [0-64] 48 8d 15 ${ "Processing *FULL* Inventory JSON" 0a 00 }
"#;
const COUNT: &str = "
    4c 8d 53 0c [0-16]
    41 8b 0a 49 8b d2 48 c1 fa u1 8b c2 c1 c1 u1 35 u4 3b c1
";
const RELOCATE_COUNT: &str = "
    49 8b c8 41 8b 10 c1 c2 u1 48 c1 f9 u1 33 d1
    48 8b c8 48 c1 f9 u1 33 d1 49 8d 48 04 c1 ca u1
    89 10 81 f2 u4 89 50 fc
";
const SUB_COUNT: &str = "
    4c 8d 5b 0c [0-16] 41 8b 03 49 8b d3 48 c1 fa u1 c1 c0 u1 2b c2 3d u4
";
const SUB_RELOCATE: &str = "
    48 8b d0 45 8b 01 49 8b c9 48 c1 f9 u1 41 c1 c0 u1 48 c1 fa u1
    2b d1 44 03 c2 41 c1 c8 u1 44 89 00 41 8d 88 u4 89 48 fc
";

pub(crate) fn discover(bytes: &[u8]) -> Result<InventoryLayout, String> {
    let image = PeFile::from_bytes(bytes).map_err(|error| format!("invalid PE: {error}"))?;
    let (global_registry_rva, global_registry_offset, _) = executable::registry(image)?;
    let (profile_descriptor_rva, descriptor_constructor) =
        executable::descriptor(image, "LotusProfileData", "/Lotus/Types/Game/")?;
    let resources = executable::ResourceLayout::discover(image, descriptor_constructor)?;
    executable::writable(image, profile_descriptor_rva, resources.descriptor_size())?;
    let misc = stack(image, "MiscItems")?;
    let recipes = stack(image, "Recipes")?;
    let inventory_function = function_range(image, misc[0])?;
    let owner = if inventory_function.contains(&recipes[0]) {
        inventory_function.start
    } else {
        let recipe_function = function_range(image, recipes[0])
            .map_err(|_| "inventory stack serializers disagree")?;
        let owner = executable::primary_function(image, inventory_function)?;
        if owner != executable::primary_function(image, recipe_function)? {
            return Err("inventory stack serializers disagree".into());
        }
        owner
    };
    if misc[2] != recipes[2] {
        return Err("inventory stack serializers disagree".into());
    }
    let pending = signature::<3>(image, "PendingRecipes", PENDING)?;
    let profile_function = function_range(image, pending[0])?;
    let sync = signature_in::<2>(image, "full inventory sync", SYNC, profile_function.clone())?;
    let field = |site, dest| profile_field(image, profile_function.start, site, dest);
    let (profile, pending_offset) = field(pending[0], Register::RCX)?;
    let (sync_base, sync_offset) = field(sync[0], Register::RDX)?;
    if profile != sync_base {
        return Err("inventory fields use different profile objects".into());
    }
    // This function can serialize a stack temporary using the very same helper.
    // Only a field of the object that owns both named profile members is evidence.
    let pattern = pelite::pattern::parse(INVENTORY).map_err(|e| e.to_string())?;
    let scanner = image.scanner();
    let mut matches = scanner.matches(&pattern, profile_function.clone());
    let mut candidate = [0; 3];
    let mut inventory_offset = None;
    while matches.next(&mut candidate) {
        if candidate[2] == owner
            && let Ok((base, offset)) = field(candidate[0], Register::RDX)
            && base == profile
            && inventory_offset
                .replace(offset)
                .is_some_and(|old| old != offset)
        {
            return Err("ambiguous embedded inventory fields".into());
        }
    }
    let inventory_offset = inventory_offset
        .ok_or("profile does not call the named inventory serializer for its own field")?;

    // The helper has separate unwind fragments. Bound matching from its verified
    // entry, and require both the zero test and address-dependent relocation.
    let helper = misc[2];
    if function_range(image, helper)?.start != helper {
        return Err("inventory stack helper is not a function entry".into());
    }
    let range = helper
        ..helper
            .checked_add(0x300)
            .ok_or("invalid stack helper range")?;
    let find = |pattern| {
        executable::optional_signature_in::<4>(image, "stack quantity", pattern, range.clone())
    };
    let (count, quantity_mode, relocate) = match (find(COUNT)?, find(SUB_COUNT)?) {
        (Some(old), None) => (old, QuantityMode::Xor, RELOCATE_COUNT),
        (None, Some(new)) => (new, QuantityMode::SubtractAddress, SUB_RELOCATE),
        (None, None) => return Err("stack quantity signature not found".into()),
        _ => return Err("ambiguous stack quantity encoding".into()),
    };
    let relocated = signature_in::<6>(image, "stack quantity relocation", relocate, range)?;
    let expected = match quantity_mode {
        QuantityMode::Xor => [count[2], count[1], count[1], count[2]],
        QuantityMode::SubtractAddress => [count[1], count[2], count[1], count[2]],
    };
    if !(1..64).contains(&count[1]) || !(1..32).contains(&count[2]) || relocated[1..5] != expected {
        return Err("inconsistent native quantity encoding".into());
    }
    if quantity_mode == QuantityMode::SubtractAddress {
        // A zero test alone cannot tell how to decode nonzero counts.
        let getter = pelite::pattern::parse("8b 01 c1 c0 u1 48 c1 f9 u1 2b c1 35 u4 c3")
            .map_err(|e| e.to_string())?;
        let scanner = image.scanner();
        let mut getters = scanner.matches(&getter, image.headers().code_range());
        let mut ops = [0; 4];
        loop {
            if !getters.next(&mut ops) {
                return Err("no matching nonzero quantity accessor".into());
            }
            if ops[1..] == [count[2], count[1], count[3]] {
                break;
            }
        }
    }
    let layout = InventoryLayout {
        global_registry_rva,
        global_registry_offset,
        resources,
        profile_descriptor_rva,
        sync_offset,
        misc_offset: inventory_offset + u64::from(misc[1]),
        recipes_offset: inventory_offset + u64::from(recipes[1]),
        pending_offset,
        count_mask: count[3],
        check_mask: relocated[5],
        count_rotation: count[2],
        address_shift: count[1],
        quantity_mode,
    };
    let fields = [
        (layout.sync_offset, 12),
        (layout.misc_offset, 16),
        (layout.recipes_offset, 16),
        (layout.pending_offset, 16),
    ];
    for (i, &(offset, size)) in fields.iter().enumerate() {
        if !(0x18..0x10_0000).contains(&offset)
            || !offset.is_multiple_of(4)
            || fields[..i]
                .iter()
                .any(|&(other, width)| offset < other + width && other < offset + size)
        {
            return Err("invalid or overlapping native inventory fields".into());
        }
    }
    Ok(layout)
}

fn profile_field(
    image: PeFile<'_>,
    start: u32,
    site: u32,
    dest: Register,
) -> Result<(Register, u64), String> {
    for len in [8u32, 7] {
        let Some(at) = site.checked_sub(len).filter(|&v| v >= start) else {
            continue;
        };
        let Ok(bytes) = image.derva_slice::<u8>(at, len as usize) else {
            continue;
        };
        if !matches!(bytes[..2], [0x48 | 0x49, 0x8d]) {
            continue;
        }
        let i = Decoder::new(64, bytes, DecoderOptions::NONE).decode();
        if i.code() == Code::Lea_r64_m
            && i.len() == len as usize
            && i.op0_register() == dest
            && i.memory_index() == Register::None
            && matches!(
                i.memory_base(),
                Register::RBX
                    | Register::RBP
                    | Register::RSI
                    | Register::RDI
                    | Register::R12
                    | Register::R13
                    | Register::R14
                    | Register::R15
            )
            && (0x18..0x10_0000).contains(&i.memory_displacement64())
        {
            return Ok((i.memory_base(), i.memory_displacement64()));
        }
    }
    Err("missing profile field before inventory serializer argument".into())
}

fn stack(image: PeFile<'_>, name: &str) -> Result<[u32; 3], String> {
    signature(
        image,
        name,
        &format!(
            r#"
        48 8d 96 u4 40 88 7c 24 20 45 0f b6 ce
        4c 8d 05 ${{ "{name}" 00 }} 48 8b cb e8 ${{'}}
    "#
        ),
    )
}

#[cfg(test)]
mod tests;
