use iced_x86::{Code, Decoder, DecoderOptions, OpKind, Register};
use pelite::pe64::{Pe, PeFile};

use crate::game_observer::executable;

/// Only inspect callers of the independently resolved display base. The child
/// is identified by its two table stores, text flag and null definition slot,
/// not by the registers the compiler used to initialize them.
pub(super) fn tables(image: PeFile<'_>, base: u32) -> Result<[u32; 2], String> {
    let range = image.headers().code_range();
    let code = image
        .derva_slice::<u8>(range.start, range.len())
        .map_err(|e| e.to_string())?;
    let mut result = None;
    for at in memchr::memchr_iter(0xe8, code) {
        let Some(rel) = code.get(at + 1..at + 5) else {
            continue;
        };
        let ip = range.start + at as u32 + 5;
        if i64::from(ip) + i64::from(i32::from_le_bytes(rel.try_into().unwrap())) != i64::from(base)
        {
            continue;
        }
        let Ok(function) = executable::function_range(image, ip - 5) else {
            continue;
        };
        if ip >= function.end {
            continue;
        }
        let len = (function.end - ip).min(96) as usize;
        let tail = &code[at + 5..];
        let Some(pair) = initialized_tables(ip, &tail[..len.min(tail.len())]) else {
            continue;
        };
        let Some(start) = function.start.checked_sub(range.start) else {
            continue;
        };
        // An E8 byte can also be part of an immediate in a different instruction.
        let mut decoder = Decoder::with_ip(
            64,
            &code[start as usize..at + 5],
            function.start.into(),
            DecoderOptions::NONE,
        );
        if !decoder.iter().any(|i| {
            i.ip() == u64::from(ip - 5)
                && i.code() == Code::Call_rel32_64
                && i.near_branch_target() == u64::from(base)
        }) {
            continue;
        }
        if result.replace(pair).is_some_and(|other| other != pair) {
            return Err("ambiguous display text constructor".into());
        }
    }
    result.ok_or_else(|| {
        "display text constructor not found among callers of the display base class".into()
    })
}

fn initialized_tables(ip: u32, bytes: &[u8]) -> Option<[u32; 2]> {
    let mut values = [None; 16];
    let mut tables = [None; 2];
    let mut object = None;
    let mut flag = false;
    let mut definition = false;
    for i in Decoder::with_ip(64, bytes, ip.into(), DecoderOptions::NONE)
        .into_iter()
        .take(16)
    {
        match i.code() {
            Code::Lea_r64_m if i.is_ip_rel_memory_operand() => {
                let reg = i.op0_register() as usize - Register::RAX as usize;
                values[reg] = Some(u32::try_from(i.ip_rel_memory_address()).ok()?);
                if object == Some(i.op0_register()) {
                    return None;
                }
            }
            Code::Xor_r32_rm32 | Code::Xor_rm32_r32
                if i.op0_kind() == OpKind::Register
                    && i.op1_kind() == OpKind::Register
                    && i.op0_register() == i.op1_register() =>
            {
                let reg = i.op0_register() as usize - Register::EAX as usize;
                if object.is_some_and(|r| r as usize == reg + Register::RAX as usize) {
                    return None;
                }
                values[reg] = Some(0);
            }
            Code::Mov_rm64_r64 | Code::Mov_rm8_imm8
                if i.op0_kind() == OpKind::Memory
                    && (Register::RAX..=Register::R15).contains(&i.memory_base())
                    && i.memory_index() == Register::None =>
            {
                let base = i.memory_base();
                if *object.get_or_insert(base) != base
                    || values[base as usize - Register::RAX as usize].is_some()
                {
                    return None;
                }
                match (i.code(), i.memory_displacement64()) {
                    (Code::Mov_rm8_imm8, 0x128) if i.immediate8() == 1 => flag = true,
                    (Code::Mov_rm64_r64, offset @ (0 | 16 | 0x130)) => {
                        let value = values[i.op1_register() as usize - Register::RAX as usize]?;
                        if offset == 0x130 {
                            if value != 0 {
                                return None;
                            }
                            definition = true;
                        } else {
                            if value == 0 {
                                return None;
                            }
                            tables[offset as usize / 16] = Some(value);
                        }
                    }
                    _ => return None,
                }
            }
            _ => return None,
        }
        if flag
            && definition
            && let [Some(a), Some(b)] = tables
        {
            return Some([a, b]);
        }
    }
    None
}
