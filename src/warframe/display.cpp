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
import retinue.image.evidence;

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
		constexpr Pattern container("e8 rel 48 8d 05 rel 45 33 f6 48 89 03 48 8d 05 rel 48 89 43 10 4c 89 b3 u4 "
									"~96 4c 89 b3 u4 ~8 4c 89 b3 u4");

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
		struct TextClass
		{
			Tables tables;
			Offset label;
			bool operator==(TextClass const&) const = default;
		};

		// Follow register values only through the straight-line initializer. Stop
		// at unknown effects rather than carrying a fact across a clobber.
		std::optional<TextClass> initialized(Section body, Offset definition)
		{
			Register object = none;
			Register zero = none;
			std::map<Register, Rva> values;
			Tables tables{};
			bool flag = false;
			Rva tail = 0;
			decode(body.start, body.bytes.substr(0, 96),
				[&](Instruction const& i, std::size_t)
				{
					if (i.is(ZYDIS_MNEMONIC_NOP)) return true;
					if (auto value = i.reference())
					{
						auto reg = i.reg(0);
						if (reg == none || reg == object) return false;
						values[reg] = *value;
					}
					else if (i.is(ZYDIS_MNEMONIC_XOR) && i.reg(0) != none && i.reg(0) == i.reg(1) &&
							 i.args[0].size == 32)
					{
						auto reg = enclosing(i.reg(0));
						if (reg == object) return false;
						values[reg] = 0;
					}
					else if (i.is(ZYDIS_MNEMONIC_MOV) && i.base(0) != none)
					{
						if (object == none) object = i.base(0);
						if (object != i.base(0) || values.contains(object)) return false;
						auto at = i.displacement(0);
						if (at == definition - 8 && i.args[0].size == 8 && i.immediate(1, 1)) flag = true;
						else
						{
							auto v = values.find(i.reg(1));
							if (v == values.end() || i.args[0].size != 64) return false;
							if (at == 0) tables.primary = v->second;
							else if (at == 16) tables.secondary = v->second;
							else if (at == definition && v->second == 0) zero = v->first;
							else return false;
						}
					}
					else return false;
					if (flag && zero != none && tables.primary && tables.secondary) tail = i.address + i.op.length;
					return !tail;
				});
			if (!tail || !preserved(object) || !preserved(zero)) return {};

			// Both registers survive the optional definition retain. The first
			// string initializes an empty byte and a combined capacity/flags word.
			std::optional<Offset> empty, label;
			decode(tail, body.window(tail, 384).bytes,
				[&](Instruction const& i, std::size_t)
				{
					if (i.writes(object) || i.writes(zero) || i.is(ZYDIS_MNEMONIC_RET)) return false;
					if (!i.is(ZYDIS_MNEMONIC_MOV) || i.base(0) != object) return true;
					auto at = i.displacement(0);
					if (!at || *at <= definition || *at > 0x1000) return true;
					if (i.args[0].size == 8 && *at % 8 == 0 &&
						(i.immediate(1, 0) || (i.reg(1) != none && enclosing(i.reg(1)) == zero)))
						empty = *at;
					if (empty && *at == *empty + 15 && i.args[0].size == 16 && i.immediate(1, 15)) label = empty;
					return !label;
				});
			if (!label) return {};
			return TextClass{tables, *label};
		}

		Result<TextClass> text_tables(Image const& pe, Rva base, Offset definition)
		{
			constexpr Pattern call("e8 rel");
			Agreement<TextClass> tables;
			auto& code = pe.text();
			call.each(code,
				[&](Site s)
				{
					if (s[0] != base) return true;
					auto body = pe.routine(s.start);
					if (body.size == 0 || body.start + body.size <= s.end) return true;
					auto pair = initialized(body.window(s.end, 480), definition);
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
			std::set<Offset> unit, capacity, zero_byte, zero_pointer, parent, flags;
		};

		Stores stores(Section body)
		{
			Stores s;
			RegisterOrigins origins;
			Register flag_reg = none;
			Offset flag_offset{};
			decode(body.start, body.bytes.substr(0, 4096),
				[&](Instruction const& i, std::size_t)
				{
					if (i.is(ZYDIS_MNEMONIC_RET)) return false;
					if (flag_reg != none &&
						(i.is(ZYDIS_MNEMONIC_CALL) ||
							(i.writes(flag_reg) && !((i.is(ZYDIS_MNEMONIC_AND) || i.is(ZYDIS_MNEMONIC_OR)) &&
													   i.reg(0) != none && enclosing(i.reg(0)) == flag_reg &&
													   i.args[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE))))
						flag_reg = none;
					if (i.is(ZYDIS_MNEMONIC_MOV) && origins.get(i.base(0)) == Origin::first)
					{
						auto offset = i.displacement(0);
						if (offset && *offset <= 0x2000)
						{
							if (i.args[1].size == 32 && i.immediate(1, 0x3f800000)) s.unit.insert(*offset);
							if (i.args[0].size == 8 && i.immediate(1, 15)) s.capacity.insert(*offset);
							auto from = origins.get(i.reg(1));
							if (from == Origin::zero || i.immediate(1, 0))
							{
								if (i.args[0].size == 8) s.zero_byte.insert(*offset);
								if (i.args[0].size == 64) s.zero_pointer.insert(*offset);
							}
							if (from == Origin::third && i.args[0].size == 64) s.parent.insert(*offset);
							if (flag_reg != none && *offset == flag_offset && i.args[0].size == 8 && i.reg(1) != none &&
								enclosing(i.reg(1)) == flag_reg)
								s.flags.insert(*offset);
						}
					}
					else if (i.is(ZYDIS_MNEMONIC_MOVZX) && i.args[1].size == 8 &&
							 origins.get(i.base(1)) == Origin::first)
					{
						if (auto offset = i.displacement(1))
						{
							flag_reg = enclosing(i.reg(0));
							flag_offset = *offset;
						}
					}
					origins.observe(i);
					return true;
				});
			return s;
		}

		std::optional<Offset> inline_name(Section body)
		{
			Agreement<Offset> names;
			auto s = stores(body);
			for (auto cap : s.capacity)
			{
				if (cap < 95 || cap > 0x100f || (cap - 15) % 8 || !s.zero_byte.contains(cap - 15)) continue;
				Offset matrix = cap - 95;
				if (s.unit.contains(matrix) && s.unit.contains(matrix + 20) && s.unit.contains(matrix + 40) &&
					s.unit.contains(matrix + 60))
					names.add(cap - 15);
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
		auto c = match(pe.text(), container, "missing container constructor",
			[](Site site)
			{
				return site[3] >= 24 && site[3] <= 0xff0 && !(site[3] % 8) && site[4] == site[3] + 8 &&
				       site[5] == site[4] + 8;
			});
		if (!r) return std::unexpected(r.error());
		if (!c) return std::unexpected(c.error());
		auto children = (*c)[4];
		auto text = text_tables(pe, (*c)[0], children);
		if (!text) return std::unexpected(text.error());
		std::set<Rva> seen;
		for (auto table : {*instance, (*r)[0], (*c)[1], text->tables.primary, (*r)[1], (*c)[2], text->tables.secondary})
			if (!seen.insert(table).second || !class_table(pe, table, seen.size() <= 4 ? 4 : 1))
				return fail(Errc::decode, "invalid or overlapping display class tables");
		auto base = (*c)[0];
		return Movie{{*address, type->address, *instance, {(*r)[0], (*r)[1]}, {(*c)[1], (*c)[2]}, text->tables,
						 inline_name(pe.routine(base)), children, text->label, true},
			base};
	}

	Result<Geometry> geometry(Image const& pe, Movie const& movie)
	{
		auto name = movie.tables.name;
		if (!name) return fail(Errc::decode, "missing control name");
		auto matrix = *name - 80;
		auto s = stores(pe.routine(movie.constructor));
		if (s.unit != std::set<Offset>{matrix, matrix + 20, matrix + 40, matrix + 60, matrix + 96, matrix + 104,
						  matrix + 112, matrix + 120} ||
			!s.zero_pointer.contains(matrix + 64) || !s.parent.contains(matrix + 72) || !s.zero_byte.contains(*name) ||
			!s.capacity.contains(*name + 15) || s.flags.size() != 1)
			return fail(Errc::decode, "inconsistent display matrix and parent fields");
		auto flags = *s.flags.begin();
		if (flags <= matrix + 128 || flags > 0x2000) return fail(Errc::decode, "invalid display flags");
		Geometry result{matrix, matrix + 72, matrix + 64, *name, matrix + 120, flags, {}, {}};
		auto text = movie.tables.text.primary;
		auto bounds = pe.value<std::uint64_t>(text + 0x240);
		auto address = bounds ? pe.relative(*bounds) : std::nullopt;
		if (!address || !pe.text().contains(*address)) return fail(Errc::decode, "missing display bounds method");
		bool transform = false;
		RegisterOrigins origins;
		std::vector<Offset> calls;
		decode(*address, pe.tail(*address).substr(0, 64),
			[&](Instruction const& i, std::size_t)
			{
				if (i.is(ZYDIS_MNEMONIC_CALL) && i.base(0) != none)
					calls.push_back(i.displacement(0).value_or(UINT32_MAX));
				if (i.is(ZYDIS_MNEMONIC_LEA) && i.reg(0) == ZYDIS_REGISTER_RCX &&
					origins.get(i.base(1)) == Origin::first && i.displacement(1) == matrix)
					transform = true;
				origins.observe(i);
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
		if (!result.leaves.contains(text) || result.leaves.at(text) != movie.tables.children ||
			result.rectangles.empty())
			return fail(Errc::decode, "missing display bounds");
		return result;
	}
} // namespace retinue::warframe::layout::detail
