module;

#include <Zydis/Zydis.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

module retinue.warframe.layout;
import retinue.image.evidence;

namespace retinue::warframe::layout
{
	using namespace image;

	namespace
	{
		bool pair(Instruction const& op, ZydisMnemonic kind, Register a, Register b)
		{
			return op.is(kind) && op.reg(0) == a && op.reg(1) == b;
		}

		std::optional<Offset> dispatch(Instruction const& table, Instruction const& call, Register object)
		{
			auto slot = call.displacement(0);
			if (!table.load(object, 0, 64) || table.reg(0) == object || table.reg(0) == ZYDIS_REGISTER_RCX ||
				!call.is(ZYDIS_MNEMONIC_CALL) || !slot || !*slot || *slot >= 0x4000 || *slot % 8 ||
				!call.field(0, table.reg(0), *slot, 64))
				return {};
			return *slot;
		}

		struct Slots
		{
			Rva caller;
			Offset count, index;
		};

		std::optional<Slots> upgrade_loop(Instructions code, std::size_t at)
		{
			constexpr auto self = ZYDIS_REGISTER_RCX, arg = ZYDIS_REGISTER_RDX, result = ZYDIS_REGISTER_RAX;
			auto object = code[at].base(1);
			if (!preserved(object) || at + 4 >= code.size() || !pair(code[at + 1], ZYDIS_MNEMONIC_MOV, self, object) ||
				!pair(code[at + 3], ZYDIS_MNEMONIC_TEST, result, result))
				return {};
			auto count = dispatch(code[at], code[at + 2], object);
			auto exit = code[at + 4].branch(ZYDIS_MNEMONIC_JZ);
			auto end = exit ? instruction_at(code, *exit) : std::nullopt;
			if (!count || !end) return {};

			// A zero count skips the entire loop. The back edge returns to the
			// indexed call, using the same receiver and the incremented argument.
			auto begin = at + 5;
			while (begin < *end && code[begin].is(ZYDIS_MNEMONIC_NOP)) ++begin;
			if (*end < begin + 10) return {};
			auto tail = *end - 6;
			auto index = code[begin + 1].reg(1);
			auto get = dispatch(code[begin], code[begin + 3], object);
			if (!get || *get == *count || !preserved(index) || index == object || code[begin].reg(0) == arg ||
				code[begin].reg(0) == index || !pair(code[begin + 1], ZYDIS_MNEMONIC_MOV, arg, index) ||
				!pair(code[begin + 2], ZYDIS_MNEMONIC_MOV, self, object))
				return {};
			for (auto const& ins : code.subspan(begin + 4, tail - (begin + 4)))
				if (ins.writes(object) || ins.writes(index) || ins.is(ZYDIS_MNEMONIC_RET)) return {};
			if (code[tail].reg(0) == index || !pair(code[tail + 1], ZYDIS_MNEMONIC_MOV, self, object) ||
				!code[tail + 2].is(ZYDIS_MNEMONIC_INC) || code[tail + 2].reg(0) != index ||
				dispatch(code[tail], code[tail + 3], object) != count ||
				!pair(code[tail + 4], ZYDIS_MNEMONIC_CMP, index, result) ||
				code[tail + 5].branch(ZYDIS_MNEMONIC_JB) != code[begin].address)
				return {};
			return Slots{code.front().address, *count, *get};
		}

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

	Result<Weapon> detail::attachments(Index const& index)
	{
		auto type = index.descriptors.get(Type::weapon);
		if (!type) return std::unexpected(type.error());
		auto resource = index.resources(*type);
		if (!resource) return std::unexpected(resource.error());
		constexpr Pattern anchor("48 8d 15 rel");
		auto slots = unique_proof<Slots>(
			index.pe, anchor, "attached upgrade caller missing or slots disagree",
			[&](Site site) { return named(index.pe, site[0], "AddAttachedUpgradesToWeapon: "); }, upgrade_loop);
		if (!slots) return std::unexpected(slots.error());
		return Weapon{*resource, type->address, slots->caller, slots->count, slots->index};
	}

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
			!pair(get[2], ZYDIS_MNEMONIC_CMP, d, a) || get[3].branch(ZYDIS_MNEMONIC_JB) != get[6].address ||
			!pair(get[4], ZYDIS_MNEMONIC_XOR, zero, zero) || !get[5].is(ZYDIS_MNEMONIC_RET) || get[5].op.opcode != 0xc3)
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
