module;

#include <Zydis/Zydis.h>
#include <array>
#include <optional>
#include <span>

export module retinue.warframe.serializer_p;
import retinue.image.evidence;

export namespace retinue::warframe::serializer
{
	using namespace image;

	enum class Argument
	{
		member,
		member_and_zero
	};
	struct Field
	{
		Bytes name;
		Argument arguments = Argument::member;
	};

	inline constexpr Field items{"mStoreItems", Argument::member_and_zero};
	inline constexpr Field variants{"mWeaponVariantMap"};

	struct Property
	{
		Rva site, method, offset;
		Register object, serializer;
	};

	// First the writer receives a property descriptor, then the same writer
	// receives the address of the member and any property-specific argument.
	inline std::optional<Property> binding(Section scope, Rva at, Field field)
	{
		std::array<Instruction, 7> ops;
		auto extra = field.arguments == Argument::member_and_zero;
		auto code = std::span(ops).first(extra ? 7u : 6u);
		if (!sequence(scope, at, code)) return {};
		auto object = ops[3].base(1), writer = ops[1].reg(1);
		auto offset = ops[3].displacement(1);
		auto receiver = [&](Instruction const& ins)
		{
			return ins.is(ZYDIS_MNEMONIC_MOV) && ins.reg(0) == ZYDIS_REGISTER_RCX && ins.reg(1) == writer;
		};
		if (!ops[0].is(ZYDIS_MNEMONIC_LEA) || ops[0].reg(0) != ZYDIS_REGISTER_RDX ||
			ops[0].base(1) != ZYDIS_REGISTER_RIP || !preserved(writer) || !preserved(object) || object == writer ||
			!receiver(ops[1]) || !ops[2].is(ZYDIS_MNEMONIC_CALL) || !ops[2].field(0, ZYDIS_REGISTER_RAX, 0x138, 64) ||
			!ops[3].is(ZYDIS_MNEMONIC_LEA) || ops[3].reg(0) != ZYDIS_REGISTER_RDX || !offset ||
			!ops[3].field(1, object, *offset, 64) || !receiver(code[code.size() - 2]))
			return {};
		if (extra && (!ops[4].is(ZYDIS_MNEMONIC_XOR) || ops[4].reg(0) != ZYDIS_REGISTER_R8D ||
						 ops[4].reg(1) != ZYDIS_REGISTER_R8D))
			return {};
		auto method = code.back().call();
		if (!method) return {};
		return Property{at, *method, *offset, object, writer};
	}
} // namespace retinue::warframe::serializer
