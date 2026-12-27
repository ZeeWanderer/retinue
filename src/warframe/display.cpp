module;

#include <Zydis/Zydis.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

module retinue.warframe.layout;
import retinue.x64;
import retinue.pattern;

namespace retinue::warframe::layout::detail
{
	namespace
	{
		constexpr Pattern flash_table("e8 ???? 48 8d 05 rel 33 ff 48 89 03");
		constexpr Pattern lookup(
			"e8 rel 4c 8d 05 rel 48 8b c8 4c 89 44 24 28 4c 8d 0d ???? 48 8d 55 ? c6 44 24 20 01 e8 ????");
		constexpr Pattern manager("33 d2 48 8d 0d rel 0f 57 c0 ~256 48 8d 05 rel 48 83 c4 28 c3");
		constexpr Pattern cleanup("48 8d 0d rel e9 rel");
		constexpr Pattern vector("48 8b bb u4 48 85 ff 74 ? 8b b3 u4 48 03 f7 48 3b fe 74 ? 48 8b 0f 83 41 08 ff "
								 "75 ? e8 ???? 48 83 c7 10 48 3b fe 75 ? 48 8b 8b u4 e8 ????");
		constexpr Pattern root(
			"45 33 ff 48 8d 05 rel 48 89 01 48 8d 05 rel 48 89 41 10 49 8b f0 44 89 79 08 48 8b da "
			"4c 89 79 18 48 8b f9 44 89 79 20 4c 89 79 28 4c 89 79 30 4c 89 79 38 ~192 4c 89 bf a0 00 00 00");
		constexpr Pattern container(
			"e8 rel 48 8d 05 rel 45 33 f6 48 89 03 48 8d 05 rel 48 89 43 10 4c 89 b3 28 01 00 00 "
			"~96 4c 89 b3 30 01 00 00 ~8 4c 89 b3 38 01 00 00");

		Result<Rva> registry(Image const& pe, Rva type)
		{
			auto use = match(pe.text(), lookup, "missing Flash resource manager", [&](Site s) { return s[1] == type; });
			if (!use) return std::unexpected(use.error());
			auto address = match(pe.routine((*use)[0]), manager, "missing resource manager accessor");
			if (!address) return std::unexpected(address.error());
			auto destroy = cleanup.at(pe.text(), (*address)[0]);
			if (!destroy || (*destroy)[0] != (*address)[1])
				return fail(Errc::decode, "resource manager references disagree");
			auto fields = match(pe.routine((*destroy)[1]), vector, "missing resource manager vector");
			if (!fields) return std::unexpected(fields.error());
			auto offset = (*fields)[0];
			auto object = (*destroy)[0];
			if (offset < 8 || offset >= 4096 || offset % 8 || (*fields)[1] != offset + 8 || (*fields)[2] != offset ||
				!pe.data(object, offset + 16, true))
				return fail(Errc::decode, "invalid resource manager vector");
			return object + offset;
		}

	} // namespace

	bool class_table(Image const& pe, Rva address, unsigned entries)
	{
		auto region = pe.section(address, entries * 8);
		if (address % 8 || !region || !region->readable() || region->code() || region->writable()) return false;
		for (unsigned i = 0; i < entries; ++i)
		{
			auto method = pe.value<std::uint64_t>(address + i * 8);
			auto target = method ? pe.relative(*method) : std::nullopt;
			if (!target || !pe.text().contains(*target)) return false;
		}
		return true;
	}

	namespace
	{
		// Follow register values only through the straight-line initializer. Stop
		// at unknown effects rather than carrying a fact across a clobber.
		std::optional<Tables> initialized(Rva address, Bytes bytes)
		{
			Register object = none;
			std::map<Register, Rva> values;
			Tables tables{};
			bool flag = false, definition = false;
			std::optional<Tables> result;
			decode(address, bytes,
				[&](Instruction const& i, std::size_t)
				{
					if (auto value = i.reference())
					{
						auto reg = i.reg(0);
						if (reg == none || reg == object) return false;
						values[reg] = *value;
					}
					else if (i.is(ZYDIS_MNEMONIC_XOR) && i.reg(0) != none && i.reg(0) == i.reg(1) &&
							 i.args[0].size == 32)
					{
						auto reg = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, i.reg(0));
						if (reg == object) return false;
						values[reg] = 0;
					}
					else if (i.is(ZYDIS_MNEMONIC_MOV) && i.base(0) != none)
					{
						if (object == none) object = i.base(0);
						if (object != i.base(0) || values.contains(object)) return false;
						auto at = i.displacement(0);
						if (at == 0x128 && i.args[0].size == 8 && i.immediate(1, 1)) flag = true;
						else
						{
							auto v = values.find(i.reg(1));
							if (v == values.end() || i.args[0].size != 64) return false;
							if (at == 0) tables.primary = v->second;
							else if (at == 16) tables.secondary = v->second;
							else if (at == 0x130 && v->second == 0) definition = true;
							else return false;
						}
					}
					else return false;
					if (flag && definition && tables.primary && tables.secondary) result = tables;
					return !result;
				});
			return result;
		}

		Result<Tables> text_tables(Image const& pe, Rva base)
		{
			constexpr Pattern call("e8 rel");
			Agreement<Tables> tables;
			auto& code = pe.text();
			call.each(code,
				[&](Site s)
				{
					if (s[0] != base) return true;
					auto body = pe.routine(s.start);
					if (body.size == 0 || body.start + body.size <= s.end) return true;
					auto pair = initialized(s.end, body.window(s.end, 96).bytes);
					if (!pair) return true;
					// An E8 in the middle of an immediate is not a call.
					bool valid = false;
					decode(body.start, body.bytes.substr(0, s.end - body.start),
						[&](Instruction const& i, std::size_t)
						{
							if (i.address == s.start && i.call() == base) valid = true;
						});
					return !valid || tables.add(*pair);
				});
			return tables.require("missing display text constructor");
		}

		struct Stores
		{
			std::set<Offset> unit, capacity, byte, flags;
			// A later reassignment does not erase the initializer we must prove.
			std::set<std::pair<Offset, Register>> assignments;
		};

		std::map<Register, Stores> stores(Section body)
		{
			std::map<Register, Stores> result;
			decode(body.start, body.bytes.substr(0, 4096),
				[&](Instruction const& i, std::size_t)
				{
					if (i.is(ZYDIS_MNEMONIC_MOV))
					{
						auto offset = i.displacement(0);
						if (!offset || *offset > 0x2000) return;
						auto& s = result[i.base(0)];
						if (i.args[1].size == 32 && i.immediate(1, 0x3f800000)) s.unit.insert(*offset);
						if (i.args[1].size == 8 && i.immediate(1, 15)) s.capacity.insert(*offset);
						if (i.reg(1) != none)
						{
							s.assignments.emplace(*offset, i.reg(1));
							if (i.args[1].size == 8) s.byte.insert(*offset);
						}
					}
					else if (i.is(ZYDIS_MNEMONIC_MOVZX) && i.reg(0) == ZYDIS_REGISTER_EAX)
					{
						if (auto offset = i.displacement(1)) result[i.base(1)].flags.insert(*offset);
					}
				});
			return result;
		}

		std::optional<Offset> inline_name(Section body)
		{
			Agreement<Offset> names;
			for (auto& [reg, s] : stores(body))
			{
				for (auto cap : s.capacity)
				{
					if (cap < 95 || cap > 0x100f || (cap - 15) % 8 || !s.byte.contains(cap - 15)) continue;
					Offset matrix = cap - 95;
					if (s.unit.contains(matrix) && s.unit.contains(matrix + 20) && s.unit.contains(matrix + 40) &&
						s.unit.contains(matrix + 60))
						names.add(cap - 15);
				}
			}
			auto name = names.require("missing display name");
			return name ? std::optional(*name) : std::nullopt;
		}
	} // namespace

	Result<Rva> flash_class(Image const& pe, Descriptors const& descriptors)
	{
		auto ctor = descriptors.constructors[flash].require("missing Flash constructor");
		if (!descriptors.get(flash) || !ctor) return fail(Errc::decode, "missing Flash registration");
		auto instance = match(pe.routine(*ctor), flash_table, "missing Flash instance table");
		if (!instance) return std::unexpected(instance.error());
		return (*instance)[0];
	}

	Result<Movie> display(Index const& index)
	{
		auto& pe = index.pe;
		auto type = index.descriptors.get(flash);
		if (!type) return std::unexpected(type.error());
		auto instance = flash_class(pe, index.descriptors);
		if (!instance) return std::unexpected(instance.error());
		auto address = registry(pe, type->address);
		if (!address) return std::unexpected(address.error());
		auto r = match(pe.text(), root, "missing root constructor");
		auto c = match(pe.text(), container, "missing container constructor");
		if (!r) return std::unexpected(r.error());
		if (!c) return std::unexpected(c.error());
		auto text = text_tables(pe, (*c)[0]);
		if (!text) return std::unexpected(text.error());
		std::set<Rva> seen;
		for (auto table : {*instance, (*r)[0], (*c)[1], text->primary, (*r)[1], (*c)[2], text->secondary})
			if (!seen.insert(table).second || !class_table(pe, table, seen.size() <= 4 ? 4 : 1))
				return fail(Errc::decode, "invalid or overlapping display class tables");
		auto base = (*c)[0];
		return Movie{{*address, type->address, *instance, {(*r)[0], (*r)[1]}, {(*c)[1], (*c)[2]}, *text,
						 inline_name(pe.routine(base))},
			base};
	}

	Result<Geometry> geometry(Image const& pe, Movie const& movie)
	{
		auto name = movie.tables.name;
		if (!name) return fail(Errc::decode, "missing control name");
		auto matrix = *name - 80;
		auto s = stores(pe.routine(movie.constructor))[ZYDIS_REGISTER_RBX];
		if (s.unit != std::set<Offset>{matrix, matrix + 20, matrix + 40, matrix + 60, matrix + 96, matrix + 104,
						  matrix + 112, matrix + 120} ||
			!s.assignments.contains({matrix + 64, ZYDIS_REGISTER_RBP}) ||
			!s.assignments.contains({matrix + 72, ZYDIS_REGISTER_RDI}) ||
			!s.assignments.contains({*name, ZYDIS_REGISTER_BPL}) || !s.capacity.contains(*name + 15) ||
			s.flags.size() != 1)
			return fail(Errc::decode, "inconsistent display matrix and parent fields");
		auto flags = *s.flags.begin();
		if (flags <= matrix + 128 || flags > 0x2000 || !s.assignments.contains({flags, ZYDIS_REGISTER_AL}))
			return fail(Errc::decode, "invalid display flags");
		Geometry result{matrix, matrix + 72, matrix + 64, *name, matrix + 120, flags, {}, {}};
		auto text = movie.tables.text.primary;
		auto bounds = pe.value<std::uint64_t>(text + 0x240);
		auto address = bounds ? pe.relative(*bounds) : std::nullopt;
		if (!address || !pe.text().contains(*address)) return fail(Errc::decode, "missing display bounds method");
		bool transform = false;
		std::vector<Offset> calls;
		decode(*address, pe.tail(*address).substr(0, 64),
			[&](Instruction const& i, std::size_t)
			{
				if (i.is(ZYDIS_MNEMONIC_CALL) && i.base(0) != none)
					calls.push_back(i.displacement(0).value_or(UINT32_MAX));
				if (i.is(ZYDIS_MNEMONIC_LEA) && i.base(1) == ZYDIS_REGISTER_RBX && i.displacement(1) == matrix)
					transform = true;
				return !i.is(ZYDIS_MNEMONIC_RET) && !i.is(ZYDIS_MNEMONIC_INT3);
			});
		if (!transform || calls != std::vector<Offset>{0x258, 0x28})
			return fail(Errc::decode, "unsupported display bounds delegation");

		constexpr Pattern pointer("48 8b 81 u4 c3");
		constexpr Pattern small("0f 10 41 u1 0f 11 02 c3");
		constexpr Pattern large("0f 10 81 u4 0f 11 02 c3");
		for (auto const& section : pe.sections)
		{
			if (section.code() || !section.readable() || section.writable()) continue;
			for (std::size_t at = 0; at + 8 <= section.bytes.size(); at += 8)
			{
				auto target = *read<std::uint64_t>(section.bytes, at);
				auto slot = section.start + Rva(at);
				if (target == *bounds && at >= 0x240)
				{
					auto fn = read<std::uint64_t>(section.bytes, at + 24);
					auto rva = fn ? pe.relative(*fn) : std::nullopt;
					auto accessor = rva ? pointer.at(pe.text(), *rva) : std::nullopt;
					if (accessor && (*accessor)[0] > flags && (*accessor)[0] <= 4096 && !((*accessor)[0] % 8))
						result.leaves.emplace(slot - 0x240, (*accessor)[0]);
				}
				auto rva = pe.relative(target);
				if (at < 0x28 || !rva || !pe.text().contains(*rva)) continue;
				auto rect = small.at(pe.text(), *rva);
				if (!rect) rect = large.at(pe.text(), *rva);
				if (rect && (*rect)[0] >= 16 && (*rect)[0] <= 4096 && !((*rect)[0] % 4))
					result.rectangles.emplace(slot - 0x28, (*rect)[0]);
				if (result.leaves.size() > 128 || result.rectangles.size() > 128)
					return fail(Errc::decode, "excessive display definition candidates");
			}
		}
		if (!result.leaves.contains(text) || result.rectangles.empty())
			return fail(Errc::decode, "missing display bounds");
		return result;
	}
} // namespace retinue::warframe::layout::detail
