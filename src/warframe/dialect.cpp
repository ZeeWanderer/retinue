module;

#include <algorithm>
#include <array>
#include <bitset>
#include <charconv>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <yyjson.h>

module retinue.warframe.scripts;

namespace retinue::warframe::scripts
{
	namespace
	{
#include "warframe_data.inc"

		constexpr std::array<std::string_view, 86> names{"NOP", "BREAK", "LOADNIL", "LOADB", "LOADN", "LOADK", "MOVE",
			"GETGLOBAL", "SETGLOBAL", "GETUPVAL", "SETUPVAL", "CLOSEUPVALS", "GETIMPORT", "GETTABLE", "SETTABLE",
			"GETTABLEKS", "SETTABLEKS", "GETTABLEN", "SETTABLEN", "NEWCLOSURE", "NAMECALL", "CALL", "RETURN", "JUMP",
			"JUMPBACK", "JUMPIF", "JUMPIFNOT", "JUMPIFEQ", "JUMPIFLE", "JUMPIFLT", "JUMPIFNOTEQ", "JUMPIFNOTLE",
			"JUMPIFNOTLT", "ADD", "SUB", "MUL", "DIV", "MOD", "POW", "ADDK", "SUBK", "MULK", "DIVK", "MODK", "POWK",
			"AND", "OR", "ANDK", "ORK", "CONCAT", "NOT", "MINUS", "LENGTH", "NEWTABLE", "DUPTABLE", "SETLIST",
			"FORNPREP", "FORNLOOP", "FORGLOOP", "FORGPREP_INEXT", "FASTCALL3", "FORGPREP_NEXT", "NATIVECALL",
			"GETVARARGS", "DUPCLOSURE", "PREPVARARGS", "LOADKX", "JUMPX", "FASTCALL", "COVERAGE", "CAPTURE", "SUBRK",
			"DIVRK", "FASTCALL1", "FASTCALL2", "FASTCALL2K", "FORGPREP", "JUMPXEQKNIL", "JUMPXEQKB", "JUMPXEQKN",
			"JUMPXEQKS", "IDIV", "IDIVK", "GETUDATAKS", "SETUDATAKS", "NAMECALLUDATA"};
		constexpr bool has_aux(unsigned op)
		{
			constexpr unsigned codes[]{
				7, 8, 12, 15, 16, 20, 27, 28, 29, 30, 31, 32, 53, 55, 58, 60, 66, 74, 75, 77, 78, 79, 80, 83, 84, 85};
			return std::ranges::contains(codes, op);
		}

		std::string_view text(yyjson_val* v)
		{
			return yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v)) : std::string_view{};
		}

		bool identifier(std::string_view name)
		{
			constexpr std::string_view valid = "_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
			return !name.empty() && !(name.front() >= '0' && name.front() <= '9') &&
			       name.find_first_not_of(valid) == name.npos;
		}
	} // namespace

	std::array<std::string_view, 2> profiles()
	{
		return {first_profile, second_profile};
	}
	std::string_view features()
	{
		return feature_dependencies;
	}

	Result<Profile> profile(std::string_view json)
	{
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
			yyjson_read(json.data(), json.size(), 0), yyjson_doc_free);
		auto* root = yyjson_doc_get_root(doc.get());
		auto field = [&](char const* key)
		{
			return yyjson_obj_get(root, key);
		};
		if (yyjson_get_uint(field("schema")) != 1 || yyjson_get_uint(field("bytecode_version")) != 9 ||
			yyjson_get_uint(field("type_version")) != 3 || yyjson_get_uint(field("boolean_bytes")) != 4 ||
			!yyjson_is_arr(field("mapping")))
			return fail(Errc::decode, "unsupported script profile");
		Profile p;
		p.id = text(field("id"));
		p.executable = text(field("executable_sha256"));
		p.status = text(field("status"));
		if (p.id.empty() || p.id.find_first_of("\r\n\0", 0, 3) != std::string::npos || p.executable.size() != 64 ||
			p.executable.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos ||
			(p.status != "reviewed" && p.status != "candidate" && p.status != "unmapped"))
			return fail(Errc::decode, "invalid script profile identity");
		std::bitset<names.size()> seen;
		std::size_t i, count;
		yyjson_val* entry;
		yyjson_arr_foreach(field("mapping"), i, count, entry)
		{
			auto* raw = yyjson_obj_get(entry, "raw");
			auto* canonical = yyjson_obj_get(entry, "canonical");
			auto* aux = yyjson_obj_get(entry, "has_aux");
			auto index = yyjson_get_uint(canonical);
			auto byte = yyjson_get_uint(raw);
			if (!yyjson_is_uint(raw) || !yyjson_is_uint(canonical) || index >= names.size() ||
				byte >= p.instructions.size() || seen[index] || p.instructions[byte] ||
				text(yyjson_obj_get(entry, "name")) != names[index] || !yyjson_is_bool(aux) ||
				yyjson_get_bool(aux) != has_aux(index))
				return fail(Errc::decode, "invalid or ambiguous opcode mapping");
			seen[index] = true;
			p.mapping_order.push_back(byte);
			p.instructions[byte] = Opcode{std::uint8_t(index), names[index], has_aux(index)};
		}
		if (auto* symbols = field("symbols"))
		{
			if (!yyjson_is_obj(symbols)) return fail(Errc::decode, "invalid atom symbols");
			yyjson_val* key;
			yyjson_obj_foreach(symbols, i, count, key, entry)
			{
				auto digits = text(key);
				std::uint32_t hash{};
				auto end = digits.data() + digits.size();
				auto [at, ec] = std::from_chars(digits.data(), end, hash);
				if (ec != std::errc{} || at != end || hash <= 1 || !identifier(text(entry)) ||
					!p.symbols.emplace(hash, text(entry)).second)
					return fail(Errc::decode, "invalid atom identifier");
			}
		}
		return p;
	}

	Result<Profile> builtin(std::string_view identity)
	{
		for (auto json : profiles())
		{
			auto p = profile(json);
			if (!p || p->id == identity || p->executable == identity) return p;
		}
		return fail(Errc::invalid, "unknown script profile; see warframe script profiles");
	}
} // namespace retinue::warframe::scripts
