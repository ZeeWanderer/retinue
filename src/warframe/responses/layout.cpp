module;

#include <Zydis/Zydis.h>
#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <vector>

module retinue.warframe.layout;
import retinue.image.evidence;

namespace retinue::warframe::layout::detail
{
	namespace
	{
		constexpr auto self = ZYDIS_REGISTER_RCX;

		bool small(std::optional<Rva> field)
		{
			return field && *field && *field < 128 && !(*field % 8);
		}

		bool pair(Instruction const& ins, ZydisMnemonic kind, Register dst, Register src)
		{
			return dst != none && src != none && ins.is(kind) && ins.reg(0) == dst && ins.reg(1) == src;
		}

		bool indexed(Instruction const& ins, Register base, Register index)
		{
			if (!ins.is(ZYDIS_MNEMONIC_MOV) || ins.reg(0) != base || ins.op.address_width != 64 ||
				ins.args[1].type != ZYDIS_OPERAND_TYPE_MEMORY || ins.op.attributes & ZYDIS_ATTRIB_HAS_SEGMENT)
				return false;
			auto const& mem = ins.args[1].mem;
			return mem.base == base && mem.index == index && mem.scale == 8 && !mem.disp.value;
		}

		// Keep the decoded addresses (including branch targets) intact. Only
		// instruction padding may occur between operations in a matched group.
		template <std::size_t N>
		struct Group
		{
			std::array<Instruction const*, N> ops;
			Instruction const& operator[](std::size_t i) const
			{
				return *ops[i];
			}
			bool take(Instructions& code)
			{
				for (auto& op : ops)
				{
					while (!code.empty() && code.front().is(ZYDIS_MNEMONIC_NOP)) code = code.subspan(1);
					if (code.empty()) return false;
					op = &code.front();
					code = code.subspan(1);
				}
				return true;
			}
		};

		struct Queue
		{
			Offset table, item;
			Register receiver;
			Instructions dispatch;
		};

		// The queue stores block pointers, with two entries in each block. Both
		// indexed loads must feed the same item used to construct the callback.
		std::optional<Queue> dequeue(Instructions code, std::size_t at)
		{
			auto owner = code[at].base(1);
			if (!preserved(owner) || !code[at].is(ZYDIS_MNEMONIC_MOV)) return {};
			auto cursor = code.subspan(at);
			Group<7> header, index;
			Group<9> update;
			Group<4> release;
			if (!header.take(cursor) || !index.take(cursor) || !update.take(cursor) || !release.take(cursor)) return {};
			auto table = header[6].displacement(1);
			if (!table || *table < 32 || *table >= 4096 || *table % 8 || !header[6].load(owner, *table, 64) ||
				!header[0].load(owner, *table + 24, 64) || !header[3].load(owner, *table + 16, 64) ||
				!header[4].load(owner, *table + 8, 64))
				return {};
			auto count = header[0].reg(0), head = header[3].reg(0), capacity = header[4].reg(0);
			auto block = header[5].reg(0), item = header[6].reg(0);
			auto empty =
				header[2].branch(ZYDIS_MNEMONIC_JZ).and_then([&](Rva target) { return instruction_at(code, target); });
			auto first = code.size() - cursor.size();
			if (!pair(header[1], ZYDIS_MNEMONIC_TEST, count, count) || !empty || *empty <= first || !preserved(item) ||
				!pair(header[5], ZYDIS_MNEMONIC_MOV, block, head))
				return {};
			std::array roles{owner, item, count, head, capacity, block};
			for (unsigned i = 0; i < roles.size(); ++i)
				for (unsigned j = 0; j < i; ++j)
					if (roles[i] == roles[j]) return {};

			if (!index[0].is(ZYDIS_MNEMONIC_DEC) || index[0].reg(0) != capacity || !index[1].is(ZYDIS_MNEMONIC_SHR) ||
				index[1].reg(0) != block || !index[1].immediate(1, 1) ||
				!pair(index[2], ZYDIS_MNEMONIC_AND, block, capacity) ||
				!pair(index[3], ZYDIS_MNEMONIC_MOV, capacity, head) || !index[4].is(ZYDIS_MNEMONIC_AND) ||
				enclosing(index[4].reg(0)) != capacity || index[4].args[0].size < 32 || !index[4].immediate(1, 1) ||
				!indexed(index[5], item, block) || !indexed(index[6], item, capacity))
				return {};

			// After removing the entry, write back count-1 and reset or advance head.
			auto next = update[0].reg(0);
			if (next == head || !update[0].is(ZYDIS_MNEMONIC_LEA) || update[0].base(1) != count ||
				update[0].args[1].mem.disp.value != -1 || !update[1].store(next) ||
				!update[1].field(0, owner, *table + 24, 64) || !pair(update[2], ZYDIS_MNEMONIC_TEST, next, next) ||
				update[3].branch(ZYDIS_MNEMONIC_JNZ) != update[6].address ||
				!pair(update[4], ZYDIS_MNEMONIC_XOR, update[4].reg(0), update[4].reg(0)) ||
				update[4].args[0].size < 32 || enclosing(update[4].reg(0)) != head ||
				update[5].branch(ZYDIS_MNEMONIC_JMP) != update[7].address || !update[6].is(ZYDIS_MNEMONIC_INC) ||
				update[6].reg(0) != head || !update[7].is(ZYDIS_MNEMONIC_MOV) || update[7].reg(0) != self ||
				!preserved(update[7].reg(1)) || !update[8].store(head) || !update[8].field(0, owner, *table + 16, 64))
				return {};
			auto lock = release[1].displacement(1), offset = release[3].displacement(1);
			if (!release[0].call() || !release[1].is(ZYDIS_MNEMONIC_LEA) || release[1].reg(0) != self || !lock ||
				*lock >= *table || *lock % 8 || !release[1].field(1, owner, *lock, 64) || !release[2].call() ||
				!release[3].is(ZYDIS_MNEMONIC_LEA) || !small(offset) || !release[3].field(1, item, *offset, 64) ||
				!preserved(release[3].reg(0)))
				return {};
			for (auto const* ins : update.ops)
				if (ins->writes(owner) || ins->writes(item)) return {};
			return Queue{*table, *offset, release[3].reg(0), cursor.first(*empty - first)};
		}

		std::optional<Offset> response_body(Instructions remaining, Register item)
		{
			Group<5> code;
			if (remaining.empty() || !remaining.front().is(ZYDIS_MNEMONIC_MOV) || !code.take(remaining)) return {};
			auto table = code[0].displacement(1), body = code[1].displacement(1);
			auto status = code[2].displacement(1), slot = code[4].displacement(0);
			if (!small(table) || !small(body) || !status || *status >= *body || *body + 16 > *table || !small(slot))
				return {};
			auto target = code[0].reg(0);
			if (!code[0].load(item, *table, 64) || target == item || !code[1].is(ZYDIS_MNEMONIC_LEA) ||
				code[1].reg(0) != ZYDIS_REGISTER_R8 || !code[1].field(1, item, *body, 64) ||
				!code[2].is(ZYDIS_MNEMONIC_MOVZX) || code[2].reg(0) != ZYDIS_REGISTER_EDX ||
				!code[2].field(1, item, *status, 8) || !code[3].is(ZYDIS_MNEMONIC_LEA) || code[3].reg(0) != self ||
				!code[3].field(1, item, *table, 64) || !code[4].is(ZYDIS_MNEMONIC_CALL) ||
				!code[4].field(0, target, *slot, 64))
				return {};
			for (auto i = 1; i <= 3; ++i)
				if (code[i].writes(target)) return {};
			return *body;
		}
	} // namespace

	Result<Http> http(Image const& pe)
	{
		constexpr Pattern manager("48 8b d9 48 8b 0d rel 48 85 c9 jz 48 8b d3 e8 rel");
		std::optional<Http> result;
		std::vector<Instruction> decoded;
		unsigned candidates{};
		bool ambiguous{}, exhausted{};
		manager.each(pe.text(),
			[&](Site site)
			{
				if (!pe.data(site[0], 8, true) || site[0] % 8) return true;
				auto handler = pe.routine(site[1]);
				if (!handler.size || handler.start != site[1]) return true;
				if (++candidates > 32)
				{
					exhausted = true;
					return false;
				}
				auto status = decode_body(handler, decoded);
				if (status == DecodeStatus::exhausted)
				{
					exhausted = true;
					return false;
				}
				if (status != DecodeStatus::complete) return true;
				Instructions code(decoded);
				RegisterOrigins origins;
				for (std::size_t i = 0; i < code.size(); ++i)
				{
					auto const& ins = code[i];
					auto owner = origins.get(ins.base(1));
					origins.observe(ins);
					if (owner != Origin::first) continue;
					auto queue = dequeue(code, i);
					if (!queue) continue;
					for (auto rest = queue->dispatch; !rest.empty(); rest = rest.subspan(1))
					{
						if (rest.front().writes(queue->receiver) || rest.front().is(ZYDIS_MNEMONIC_RET)) break;
						auto body = response_body(rest, queue->receiver);
						if (!body) continue;
						Http candidate{site[0], queue->table, queue->item, *body};
						if (result && (result->manager != candidate.manager || result->table != candidate.table ||
										  result->item != candidate.item || result->body != candidate.body))
						{
							ambiguous = true;
							return false;
						}
						result = candidate;
					}
				}
				return true;
			});
		if (exhausted) return fail(Errc::decode, "HTTP evidence limit exceeded");
		if (ambiguous) return fail(Errc::decode, "conflicting HTTP response layouts");
		if (!result) return fail(Errc::decode, "missing HTTP queue and callback evidence");
		return *result;
	}
} // namespace retinue::warframe::layout::detail
