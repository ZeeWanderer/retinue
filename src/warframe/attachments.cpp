module;

#include <Zydis/Zydis.h>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

module retinue.warframe.layout;
import retinue.x64;
import retinue.pattern;

namespace retinue::warframe::layout
{
	using namespace image;

	Result<Weapon> detail::attachments(Index const& index)
	{
		auto type = index.descriptors.get(Type::weapon);
		if (!type) return std::unexpected(type.error());
		auto resource = index.resources(*type);
		if (!resource) return std::unexpected(resource.error());

		constexpr Pattern anchor("48 8d 15 rel");
		constexpr Pattern loop("49 8b 07 49 8b cf ff 90 u4 48 85 c0 74 ? ~16 "
							   "49 8b 07 48 8b d3 49 8b cf ff 90 u4 ~128 "
							   "49 8b 07 49 8b cf 48 ff c3 ff 90 u4 48 3b d8 72 ?");
		Agreement<Rva> caller;
		anchor.each(index.pe.text(),
			[&](Site site)
			{
				if (!named(index.pe, site[0], "AddAttachedUpgradesToWeapon: ")) return true;
				auto f = index.pe.containing(site.start);
				return !f || caller.add(f->start);
			});
		auto routine = caller.require("missing attached upgrade caller");
		if (!routine) return std::unexpected(routine.error());
		auto slots = match(index.pe.routine(*routine), loop, "missing attached upgrade accessors");
		if (!slots) return std::unexpected(slots.error());
		auto count = (*slots)[0], at = (*slots)[1];
		if (count != (*slots)[2] || count == at || !count || !at || count >= 0x4000 || at >= 0x4000 || count % 8 ||
			at % 8)
			return fail(Errc::decode, "attached upgrade slots disagree");
		return Weapon{*resource, type->address, *routine, count, at};
	}

	namespace
	{
		template <std::size_t N>
		bool instructions(Image const& pe, Rva entry, std::array<Instruction, N>& code, unsigned& length)
		{
			auto section = pe.section(entry);
			if (!section || !section->code() || !section->readable() || section->writable()) return false;
			unsigned used{};
			auto bytes = section->window(entry, 96).bytes;
			bool valid = decode(entry, bytes,
				[&](Instruction const& op, std::size_t left)
				{
					if (op.op.attributes & (ZYDIS_ATTRIB_HAS_LOCK | ZYDIS_ATTRIB_HAS_REP | ZYDIS_ATTRIB_HAS_REPE |
											   ZYDIS_ATTRIB_HAS_REPNE | ZYDIS_ATTRIB_HAS_SEGMENT))
						return false;
					code[used++] = op;
					length = bytes.size() - left;
					return used != N;
				});
			return valid && used == N && code.back().op.opcode == 0xc3 && code.back().is(ZYDIS_MNEMONIC_RET);
		}

		bool pair(Instruction const& op, ZydisMnemonic kind, Register a, Register b)
		{
			return op.is(kind) && op.reg(0) == a && op.reg(1) == b;
		}

		bool count_prefix(Instruction const& load, Instruction const& shift)
		{
			return load.is(ZYDIS_MNEMONIC_MOV) && load.reg(0) == ZYDIS_REGISTER_EAX &&
			       load.base(1) == ZYDIS_REGISTER_RCX && shift.is(ZYDIS_MNEMONIC_SHR) &&
			       (shift.reg(0) == ZYDIS_REGISTER_RAX || shift.reg(0) == ZYDIS_REGISTER_EAX) &&
			       shift.args[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && shift.args[1].imm.value.u >= 3 &&
			       shift.args[1].imm.value.u <= 6;
		}

		std::optional<Offset> load_offset(Instruction const& op, Register base, Register index = none)
		{
			if (!op.is(ZYDIS_MNEMONIC_MOV) || op.reg(0) != ZYDIS_REGISTER_RAX ||
				op.args[1].type != ZYDIS_OPERAND_TYPE_MEMORY)
				return {};
			auto& mem = op.args[1].mem;
			if (mem.base != base || mem.index != index || mem.disp.value < 0 || mem.disp.value > 0xffff ||
				mem.disp.value % 8)
				return {};
			return Offset(mem.disp.value);
		}
	} // namespace

	Result<Accessors> accessors(Image const& pe, Rva count, Rva index)
	{
		std::array<Instruction, 3> size;
		std::array<Instruction, 11> get;
		Accessors out{count, index, 0, 0, 0, 0, 0, 0};
		constexpr Register a = ZYDIS_REGISTER_RAX, c = ZYDIS_REGISTER_RCX, d = ZYDIS_REGISTER_RDX;
		constexpr Register zero = ZYDIS_REGISTER_EAX;
		// Both methods must read the same byte length. The index method must
		// guard its element read and return null on the out-of-bounds branch.
		if (!instructions(pe, count, size, out.count_bytes) || !instructions(pe, index, get, out.index_bytes) ||
			!count_prefix(size[0], size[1]) || !count_prefix(get[0], get[1]) ||
			size[0].displacement(1) != get[0].displacement(1) || !get[1].immediate(1, size[1].args[1].imm.value.u) ||
			!pair(get[2], ZYDIS_MNEMONIC_CMP, d, a) || !get[3].is(ZYDIS_MNEMONIC_JB) ||
			get[3].target(0) != get[6].address || !pair(get[4], ZYDIS_MNEMONIC_XOR, zero, zero) ||
			!get[5].is(ZYDIS_MNEMONIC_RET) || get[5].op.opcode != 0xc3)
			return fail(Errc::decode, "unrecognized upgrade count or bounds check");

		auto start = load_offset(get[6], c);
		auto holder = load_offset(get[8], a, d);
		auto target = load_offset(get[9], a);
		unsigned factor = 0;
		if (pair(get[7], ZYDIS_MNEMONIC_ADD, d, d)) factor = 2;
		else if (get[7].is(ZYDIS_MNEMONIC_SHL) && get[7].reg(0) == d &&
				 get[7].args[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && get[7].args[1].imm.value.u <= 3)
			factor = 1u << get[7].args[1].imm.value.u;
		out.stride = 1u << size[1].args[1].imm.value.u;
		if (!start || *start < 0x20 || size[0].displacement(1) != *start + 8 || !holder || !target ||
			*holder + 8 > out.stride || *target > 0x40 || factor * get[8].args[1].mem.scale != out.stride)
			return fail(Errc::decode, "inconsistent attached upgrade vector layout");
		out.vector = *start;
		out.holder = *holder;
		out.target = *target;
		return out;
	}
} // namespace retinue::warframe::layout
