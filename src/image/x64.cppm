module;

#include <Zydis/Zydis.h>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

export module retinue.x64;
export import retinue.image;

export namespace retinue::image
{
	using Register = ZydisRegister;
	inline constexpr Register none = ZYDIS_REGISTER_NONE;

	// Win64 integer registers that can carry an object across a call (excluding the stack pointer).
	constexpr bool preserved(Register reg)
	{
		return reg == ZYDIS_REGISTER_RBX || reg == ZYDIS_REGISTER_RBP || reg == ZYDIS_REGISTER_RSI ||
		       reg == ZYDIS_REGISTER_RDI || (reg >= ZYDIS_REGISTER_R12 && reg <= ZYDIS_REGISTER_R15);
	}

	inline Register enclosing(Register reg)
	{
		return ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);
	}

	struct Instruction
	{
		Rva address;
		ZydisDecodedInstruction op;
		ZydisDecodedOperand args[ZYDIS_MAX_OPERAND_COUNT];

		bool is(ZydisMnemonic mnemonic) const
		{
			return op.mnemonic == mnemonic;
		}
		Register reg(unsigned i) const
		{
			return i < op.operand_count_visible && args[i].type == ZYDIS_OPERAND_TYPE_REGISTER ? args[i].reg.value :
			                                                                                     none;
		}
		Register base(unsigned i) const
		{
			if (i >= op.operand_count_visible || args[i].type != ZYDIS_OPERAND_TYPE_MEMORY || args[i].mem.index != none)
				return none;
			return args[i].mem.base;
		}
		std::optional<Rva> target(unsigned i) const
		{
			ZyanU64 value{};
			if (i >= op.operand_count_visible ||
				!ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&op, &args[i], address, &value)) || value > UINT32_MAX)
				return {};
			return Rva(value);
		}
		std::optional<Rva> branch(ZydisMnemonic mnemonic) const
		{
			if (!is(mnemonic) || op.operand_count_visible != 1 || args[0].type != ZYDIS_OPERAND_TYPE_IMMEDIATE ||
				!args[0].imm.is_relative)
				return {};
			return target(0);
		}
		Register written_register(unsigned i) const
		{
			if (i >= op.operand_count || args[i].type != ZYDIS_OPERAND_TYPE_REGISTER ||
				!(args[i].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE))
				return none;
			return enclosing(args[i].reg.value);
		}
		bool writes(Register reg) const
		{
			if (reg == none) return false;
			auto full = enclosing(reg);
			for (unsigned i = 0; i < op.operand_count; ++i)
				if (written_register(i) == full) return true;
			return false;
		}
		std::optional<Rva> call() const
		{
			if (is(ZYDIS_MNEMONIC_CALL) && op.opcode == 0xe8 && op.length == 5) return target(0);
			return {};
		}
		std::optional<Rva> reference() const
		{
			if (is(ZYDIS_MNEMONIC_LEA) && base(1) == ZYDIS_REGISTER_RIP && args[0].size == 64) return target(1);
			return {};
		}
		std::optional<Rva> displacement(unsigned i) const
		{
			if (base(i) == none) return {};
			auto d = args[i].mem.disp.value;
			if (d < 0 || d > UINT32_MAX) return {};
			return Rva(d);
		}
		bool field(unsigned i, Register object, Rva offset, unsigned bits) const
		{
			return object != none && op.address_width == 64 && !(op.attributes & ZYDIS_ATTRIB_HAS_SEGMENT) &&
			       base(i) == object && args[i].size == bits && displacement(i) == offset;
		}
		bool load(Register object, Rva offset, unsigned bits) const
		{
			return is(ZYDIS_MNEMONIC_MOV) && reg(0) != none && args[0].size == bits && field(1, object, offset, bits);
		}
		bool immediate(unsigned i, std::uint64_t value) const
		{
			return i < op.operand_count_visible && args[i].type == ZYDIS_OPERAND_TYPE_IMMEDIATE &&
			       args[i].imm.value.u == value;
		}
		bool store(Register source) const
		{
			auto owner = base(0);
			return source != none && is(ZYDIS_MNEMONIC_MOV) && reg(1) == source && args[0].size == 64 &&
			       owner != none && owner != ZYDIS_REGISTER_RSP && owner != ZYDIS_REGISTER_RIP;
		}
	};

	bool decode(Rva start, Bytes code, auto visit)
	{
		if (code.empty()) return false;
		ZydisDecoder decoder;
		if (!ZYAN_SUCCESS(ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64))) return false;
		Instruction ins{};
		while (!code.empty())
		{
			if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, code.data(), code.size(), &ins.op, ins.args)))
				return false;
			ins.address = start;
			start += ins.op.length;
			code.remove_prefix(ins.op.length);
			if constexpr (std::is_same_v<decltype(visit(ins, code.size())), bool>)
			{
				if (!visit(ins, code.size())) break;
			}
			else visit(ins, code.size());
		}
		return true;
	}
} // namespace retinue::image
