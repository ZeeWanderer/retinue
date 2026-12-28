module;

#include <Zydis/Zydis.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <initializer_list>
#include <optional>
#include <span>
#include <vector>

export module retinue.image.evidence;
export import retinue.pattern;
export import retinue.x64;

export namespace retinue::image
{
	using Instructions = std::span<Instruction const>;

	// Use after a selective seed, including for leaf functions without unwind
	// entries. Accept instruction padding, never a wildcard gap of arbitrary code.
	inline bool sequence(Section const& scope, Rva start, std::span<Instruction> out)
	{
		if (out.empty()) return false;
		auto bytes = scope.window(start, 15 * out.size() + 32).bytes;
		auto valid = decode(start, bytes,
			[&](Instruction const& ins, std::size_t)
			{
				if (ins.is(ZYDIS_MNEMONIC_NOP)) return true;
				out.front() = ins;
				out = out.subspan(1);
				return !out.empty();
			});
		return valid && out.empty();
	}

	// Local Win64 facts, not a whole-function interpreter. Only full-width
	// copies propagate a pointer. A partial or implicit write kills its alias.
	enum class Origin
	{
		unknown,
		zero,
		first,
		second,
		third,
		fourth
	};

	class RegisterOrigins
	{
		std::array<Origin, ZYDIS_REGISTER_R15 + 1> values_{};

	public:
		RegisterOrigins()
		{
			values_[ZYDIS_REGISTER_RCX] = Origin::first;
			values_[ZYDIS_REGISTER_RDX] = Origin::second;
			values_[ZYDIS_REGISTER_R8] = Origin::third;
			values_[ZYDIS_REGISTER_R9] = Origin::fourth;
		}

		Origin get(Register reg) const
		{
			if (reg == none) return Origin::unknown;
			auto full = enclosing(reg);
			return full >= ZYDIS_REGISTER_RAX && full <= ZYDIS_REGISTER_R15 ? values_[full] : Origin::unknown;
		}

		void observe(Instruction const& ins)
		{
			auto reg = ins.reg(0);
			auto value = Origin::unknown;
			if (reg != none && ins.is(ZYDIS_MNEMONIC_MOV) && ins.args[0].size == 64) value = get(ins.reg(1));
			if (reg != none && ins.args[0].size >= 32 &&
				((ins.is(ZYDIS_MNEMONIC_XOR) && ins.reg(1) == reg) ||
					(ins.is(ZYDIS_MNEMONIC_MOV) && ins.immediate(1, 0))))
				value = Origin::zero;
			for (unsigned i = 0; i < ins.op.operand_count; ++i)
			{
				auto dst = ins.written_register(i);
				if (dst >= ZYDIS_REGISTER_RAX && dst <= ZYDIS_REGISTER_R15)
					values_[dst] = i == 0 ? value : Origin::unknown;
			}
			if (ins.is(ZYDIS_MNEMONIC_CALL))
				for (auto dest : {ZYDIS_REGISTER_RAX, ZYDIS_REGISTER_RCX, ZYDIS_REGISTER_RDX, ZYDIS_REGISTER_R8,
						 ZYDIS_REGISTER_R9, ZYDIS_REGISTER_R10, ZYDIS_REGISTER_R11})
					values_[dest] = Origin::unknown;
			if (ins.is(ZYDIS_MNEMONIC_RET)) values_ = {};
		}
	};

	struct RegisterValue
	{
		Register reg;
		Rva definition;
		bool operator==(RegisterValue const&) const = default;
	};

	struct MemberAddress
	{
		RegisterValue object;
		Rva field;
	};

	// Track simple Win64 member arguments within a straight-line sequence.
	// A reused saved register starts a new object even when its name is unchanged.
	class MemberArguments
	{
		static constexpr std::array parameters{
			ZYDIS_REGISTER_RCX, ZYDIS_REGISTER_RDX, ZYDIS_REGISTER_R8, ZYDIS_REGISTER_R9};
		std::array<std::optional<MemberAddress>, parameters.size()> args_{};
		std::array<Rva, ZYDIS_REGISTER_R15 + 1> definitions_{};

	public:
		std::optional<MemberAddress> get(Register reg) const
		{
			for (unsigned i = 0; i < parameters.size(); ++i)
				if (reg == parameters[i]) return args_[i];
			return {};
		}

		void observe(Instruction const& ins)
		{
			auto category = ins.op.meta.category;
			if (category == ZYDIS_CATEGORY_CALL || category == ZYDIS_CATEGORY_RET ||
				category == ZYDIS_CATEGORY_COND_BR || category == ZYDIS_CATEGORY_UNCOND_BR)
				args_ = {};
			for (unsigned i = 0; i < ins.op.operand_count; ++i)
			{
				auto dest = ins.written_register(i);
				if (dest == none) continue;
				if (preserved(dest)) definitions_[dest] = ins.address;
				for (unsigned j = 0; j < parameters.size(); ++j)
					if (dest == parameters[j] || (args_[j] && args_[j]->object.reg == dest)) args_[j].reset();
			}
			if (!ins.is(ZYDIS_MNEMONIC_LEA)) return;
			auto base = ins.base(1);
			auto field = ins.displacement(1);
			if (!preserved(base) || !field || !ins.field(1, base, *field, 64)) return;
			for (unsigned i = 0; i < parameters.size(); ++i)
				if (ins.reg(0) == parameters[i]) args_[i] = MemberAddress{{base, definitions_[base]}, *field};
		}
	};

	inline Section function_body(Image const& pe, Rva at)
	{
		auto f = pe.containing(at);
		auto owner = f ? pe.owner(*f) : std::nullopt;
		auto code = owner ? pe.fragments(*owner) : Section{};
		return code.contains(at) ? code : Section{};
	}

	inline std::optional<std::size_t> instruction_at(Instructions code, Rva target)
	{
		auto it = std::ranges::lower_bound(code, target, {}, &Instruction::address);
		if (it == code.end() || it->address != target) return {};
		return it - code.begin();
	}

	enum class DecodeStatus
	{
		complete,
		malformed,
		exhausted
	};

	inline DecodeStatus decode_body(Section body, std::vector<Instruction>& decoded)
	{
		decoded.clear();
		bool exhausted{};
		auto valid = decode(body.start, body.bytes,
			[&](Instruction const& ins, std::size_t)
			{
				if (decoded.size() == 4096)
				{
					exhausted = true;
					return false;
				}
				decoded.push_back(ins);
				return true;
			});
		if (exhausted) return DecodeStatus::exhausted;
		return valid ? DecodeStatus::complete : DecodeStatus::malformed;
	}

	// Follow both arms of direct branches inside a bounded region. Calls fall
	// through; the reader is responsible for the calling convention.
	bool visit_region(Instructions code, std::size_t first, std::size_t end, auto visit)
	{
		if (first >= end || end >= code.size()) return false;
		std::vector<bool> seen(end - first);
		std::vector<std::size_t> pending{first};
		while (!pending.empty())
		{
			auto i = pending.back();
			pending.pop_back();
			for (; i < end && !seen[i - first]; ++i)
			{
				seen[i - first] = true;
				auto const& ins = code[i];
				if (!visit(i)) return false;
				auto kind = ins.op.meta.category;
				if (kind == ZYDIS_CATEGORY_RET) break;
				if (kind != ZYDIS_CATEGORY_COND_BR && kind != ZYDIS_CATEGORY_UNCOND_BR) continue;
				auto address = ins.branch(ins.op.mnemonic);
				auto to = address ? instruction_at(code, *address) : std::nullopt;
				if (!to || *to < first || *to > end) return false;
				if (*to != end) pending.push_back(*to);
				if (kind == ZYDIS_CATEGORY_UNCOND_BR) break;
			}
		}
		return true;
	}

	// A seed nominates a function, not an instruction boundary. Keep a single
	// scratch array and publish only the reader's value, never decoder state.
	template <class T>
	Result<T> unique_proof(Image const& pe, Pattern const& seed, Bytes absent, auto nominate, auto prove)
	{
		std::vector<Instruction> decoded;
		std::optional<T> match;
		Section last{};
		unsigned sites = 4096, owners = 128;
		bool exhausted{}, ambiguous{};
		seed.each(pe.text(),
			[&](Site site)
			{
				if (!nominate(site)) return true;
				if (sites == 0)
				{
					exhausted = true;
					return false;
				}
				--sites;
				// Pattern visits in address order and contiguous owners do not overlap.
				if (last.contains(site.start)) return true;
				last = function_body(pe, site.start);
				if (!last.contains(site.start, site.end - site.start)) return true;
				if (owners == 0)
				{
					exhausted = true;
					return false;
				}
				--owners;
				auto status = decode_body(last, decoded);
				if (status == DecodeStatus::exhausted)
				{
					exhausted = true;
					return false;
				}
				if (status != DecodeStatus::complete) return true;
				for (std::size_t i = 0; i < decoded.size(); ++i)
				{
					auto proof = prove(Instructions(decoded), i);
					if (!proof) continue;
					if (match)
					{
						ambiguous = true;
						return false;
					}
					match = *proof;
				}
				return true;
			});
		if (exhausted) return fail(Errc::decode, "instruction evidence limit exceeded");
		if (ambiguous) return fail(Errc::decode, "ambiguous instruction evidence");
		if (!match) return std::unexpected(Error{Errc::decode, absent});
		return *match;
	}
} // namespace retinue::image
