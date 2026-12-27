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
			if (!ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&op, &args[i], address, &value)) || value > UINT32_MAX)
				return {};
			return Rva(value);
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
		Instruction ins;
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
