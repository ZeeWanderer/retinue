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
#include <span>
#include <string>
#include <string_view>
#include <utility>

module retinue.poe2.layout;
import retinue.image.evidence;

namespace retinue::poe2
{
	namespace
	{
		using namespace image;
		using detail::field;

		constexpr Pattern root_slot("57 48 83 ec 40 48 8b f1 33 ed 48 39 2d rel "
									"0f 85 ? 01 00 00 b9 48 01 00 00 e8 ???? 48 8b f8");
		constexpr Pattern old_state("48 8b 8e u4 ba 27 05 00 00 48 81 c1 ? 01 00 00 e8 ???? 85 c0 0f 85 ?? 00 00");
		constexpr Pattern query("? 8b u1 u4 ba u4 48 81 c1 u4 e8 rel 85 c0 0f 85 ???? ? 8b u1 u4 48 8b 88 u4");
		constexpr Pattern town("48 8b 88 u4 48 8b 81 u4 48 85 c0 jz 80 78 14 00 75 ? 80 b8 ???? 00");
		constexpr Pattern tile("48 8d 15 rel 48 8d 8c 24 ???? e8 ???? 8b 93 u4 48 8b c8 e8 ????");
		constexpr Pattern tile_short("48 8d 15 rel 48 8d 4c 24 ? e8 ???? 8b 93 u4 48 8b c8 e8 ????");
		constexpr Pattern server_load("48 c1 e9 20 49 d3 e0 49 03 d0 48 f7 da f0 48 01 15 ???? "
									  "4d 2b c8 49 8b c9 e8 ???? 84 db 0f 84 ?? 00 00 49 8b 87 u4");
		constexpr Pattern collection("84 db jz 49 8b 87 u4 4c 8d 4d ? 4c 89 4d ? 48 8d 4d ? 48 89 4d ? "
									 "48 8d 55 ? 48 89 55 ? 48 8b 70 50 48 8b 58 48");
		constexpr Pattern gold_type("81 79 08 fb d6 a0 dd");
		constexpr Pattern social_load("48 8b 81 u4 48 8b a9 u4 48 89 84 24 88 00 00 00 "
									  "48 3b e8 0f 84 ? 00 00 00 48 83 7d 58 07");
		constexpr Pattern social_loop("48 8b b1 u4 48 8b 99 u4 48 3b de 74 ? "
									  "48 83 7b 50 00 74 ? 80 bb u4 00 74 rel8 48 8d 53 40");
		constexpr Pattern advance("48 81 c3 u4 48 3b de 75 rel8");
		constexpr Pattern activity("48 83 7b 50 00");
		constexpr Pattern party("49 8b 88 u4 49 8b 90 u4 48 3b d1 jz 48 8b c2");
		constexpr Pattern tree_walk("? 8b ? u4 48 8b 18 48 3b d8 jz");
		constexpr Pattern ui_root("83 3d ???? ff 75 ? 48 8d 05 ???? 48 89 05 ???? 48 8d 0d ???? "
								  "33 c0 48 89 05 ???? 48 89 05 ???? e8 ???? 48 8d 0d ???? e8 ???? "
								  "48 8d 05 rel 48 83 c4 28 c3");
		constexpr Pattern visibility("66 0f 6e c0 8b 82 u4 0f 5b c0 c1 e8 07 f3 0f 59 c1 a8 01 74 09");
		constexpr Pattern getter("48 8d 05 rel c3");

		bool component_lookup(Instructions loop, Register entity, Register key)
		{
			bool named = false, type = false;
			Register values = none;
			for (auto const& i : loop)
			{
				if (!named && i.writes(key)) return false;
				if (i.is(ZYDIS_MNEMONIC_MOV) && i.reg(1) == key &&
					(i.base(0) == ZYDIS_REGISTER_RSP || i.base(0) == ZYDIS_REGISTER_RBP))
					named = true;
				if (i.load(entity, 8, 64)) type = true;
				if (i.load(entity, 16, 64)) values = i.reg(0);
				else if (values != none)
				{
					if (i.is(ZYDIS_MNEMONIC_MOV) && i.reg(0) != none && i.args[1].type == ZYDIS_OPERAND_TYPE_MEMORY &&
						i.args[1].size == 64 && i.args[1].mem.base == values && i.args[1].mem.index != none &&
						i.args[1].mem.scale == 8 && !i.args[1].mem.disp.value)
						return named && type;
					if (i.writes(values) || i.is(ZYDIS_MNEMONIC_CALL)) values = none;
				}
				if (i.writes(entity)) return false;
			}
			return false;
		}

		// The Player name must feed a component lookup on an entity taken
		// from this vector. A nearby reference to the same string is common.
		Result<Offset> local_entities(Image const& image)
		{
			constexpr Pattern pair("? 8b ? u4 ? 8b ? u4 ? 3b ? jz");
			constexpr Pattern reference("? 8d ? rel");
			auto player = [&](Rva at)
			{
				return image.tail(at).starts_with(Bytes("Player\0", 7));
			};
			auto adjacent = [](Offset a, Offset b)
			{
				return field(a, 8) && field(b, 8) && std::max(a, b) - std::min(a, b) == 8;
			};
			auto nominate = [&](Site site)
			{
				if (!adjacent(site[0], site[1])) return false;
				bool found{};
				reference.each(image.text().window(site.end, 64),
					[&](Site s)
					{
						found = player(s[0]);
						return !found;
					});
				return found;
			};
			auto prove = [&](Instructions code, std::size_t pos) -> std::optional<Offset>
			{
				auto h = code.subspan(pos);
				if (h.size() < 10 || !h[0].is(ZYDIS_MNEMONIC_MOV) || !h[2].is(ZYDIS_MNEMONIC_CMP)) return {};
				auto owner = h[0].base(1);
				auto a = h[0].displacement(1), b = h[1].displacement(1);
				if (!a || !b || !preserved(owner) || !adjacent(*a, *b) || !h[0].load(owner, *a, 64) ||
					!h[1].load(owner, *b, 64))
					return {};
				auto begin = h[0].reg(0), end = h[1].reg(0);
				if (*a > *b) std::swap(begin, end);
				if (!preserved(begin) || !preserved(end) || begin == end || owner == begin || owner == end ||
					h[2].reg(0) != begin || h[2].reg(1) != end)
					return {};
				auto exit =
					h[3].branch(ZYDIS_MNEMONIC_JZ).and_then([&](Rva address) { return instruction_at(h, address); });
				if (!exit || *exit < 10 || *exit > 160) return {};
				Register key = none, entity = none;
				std::size_t entry{};
				for (std::size_t i = 4; i + 2 < *exit; ++i)
				{
					auto const& ins = h[i];
					if (ins.is(ZYDIS_MNEMONIC_ADD) && ins.reg(0) == begin && ins.immediate(1, 8))
					{
						if (!entry || !h[i + 1].is(ZYDIS_MNEMONIC_CMP) || h[i + 1].reg(0) != begin ||
							h[i + 1].reg(1) != end || h[i + 2].branch(ZYDIS_MNEMONIC_JNZ) != h[entry].address ||
							!component_lookup(h.subspan(entry + 1, i - entry - 1), entity, key))
							return {};
						return std::min(*a, *b);
					}
					if (ins.writes(begin) || ins.writes(end)) return {};
					if (entry) continue;
					if (auto ref = ins.reference(); ref && player(*ref)) key = ins.reg(0);
					else if (ins.writes(key)) return {};
					if (!ins.load(begin, 0, 64)) continue;
					entity = ins.reg(0);
					if (!preserved(key) || !preserved(entity) || entity == key) return {};
					entry = i;
				}
				return {};
			};
			return unique_proof<Offset>(image, pair, "missing local Player component loop", nominate, prove);
		}

		struct Agreement
		{
			std::optional<Offset> value;
			bool conflict{};
			bool observe(Offset candidate)
			{
				if (value && *value != candidate) conflict = true;
				value = candidate;
				return !conflict;
			}
			Result<Offset> finish(Bytes label) const
			{
				if (conflict) return fail(Errc::decode, "conflicting PoE2 field operands");
				if (!value) return std::unexpected(Error{Errc::decode, label});
				return *value;
			}
		};

		struct StateFields
		{
			Offset state;
			Result<Offset> zone;
		};

		Result<StateFields> state_fields(Section const& code)
		{
			auto legacy = optional(code, old_state);
			if (!legacy) return std::unexpected(legacy.error());
			std::optional<Site> first;
			bool corroborated = false, mismatch = false;
			// Resource IDs change. Distinct IDs must resolve the same state, collection,
			// method and zone, with an independent witness from the town check.
			query.each(code,
				[&](Site s)
				{
					std::array<Instruction, 8> ops;
					if (!sequence(code, s.start, ops)) return true;
					auto owner = ops[0].base(1);
					if (!preserved(owner) || !ops[0].load(owner, s[1], 64) || ops[0].reg(0) != ZYDIS_REGISTER_RCX ||
						ops[3].call() != s[4] || !ops[6].load(owner, s[6], 64) || ops[6].reg(0) != ZYDIS_REGISTER_RAX ||
						!ops[7].load(ZYDIS_REGISTER_RAX, s[7], 64))
						return true;
					if (!first) first = s;
					auto const& a = *first;
					mismatch = s[1] != s[6] || !code.contains(s[4]) || s[1] != a[1] || s[3] != a[3] || s[4] != a[4] ||
					           s[7] != a[7] || (*legacy && (**legacy)[0] != s[1]);
					corroborated |= s[2] != a[2];
					return !mismatch;
				});
			if (mismatch) return fail(Errc::decode, "inconsistent PoE2 in-game data queries");
			if (!corroborated && !*legacy) return fail(Errc::decode, "PoE2 in-game data signature not found");
			auto state = corroborated ? (*first)[1] : (**legacy)[0];
			if (!field(state, 8)) return fail(Errc::decode, "invalid PoE2 in-game field");
			Agreement zone;
			town.each(code, [&](Site s) { return s[0] != state || zone.observe(s[1]); });
			auto result = zone.finish("PoE2 zone town check not found");
			if (corroborated && (!result || *result != (*first)[7] || !field(*result, 8)))
				return fail(Errc::decode, "inconsistent PoE2 in-game data zone");
			return StateFields{state, result};
		}

		bool separated(Offset a, Offset b, unsigned distance)
		{
			return std::max(a, b) - std::min(a, b) >= distance;
		}

		Result<Area> find_area(Image const& image, Result<Offset> zone)
		{
			if (!zone) return std::unexpected(zone.error());
			Agreement key;
			for (auto* pattern : {&tile, &tile_short})
			{
				pattern->each(image.text(),
					[&](Site s) { return !image.wide_prefix(s[0], Bytes("Tile hash: \0", 12)) || key.observe(s[1]); });
			}
			auto change = key.finish("PoE2 area tile hash not found");
			if (!change) return std::unexpected(change.error());
			if (!field(*zone, 8) || !field(*change, 4) || !separated(*zone, *change, 8))
				return fail(Errc::decode, "invalid PoE2 area fields");
			return Area{*zone, *change};
		}

		Result<Offset> server(Section const& code)
		{
			auto a = optional(code, server_load);
			auto b = optional(code, collection);
			if (!a || !b) return fail(Errc::decode, "ambiguous PoE2 server data");
			if (*a && *b && (**a)[0] != (**b)[0]) return fail(Errc::decode, "conflicting PoE2 server data operands");
			auto& found = *a ? *a : *b;
			if (!found) return fail(Errc::decode, "PoE2 server data not found");
			if (!field((*found)[0], 8)) return fail(Errc::decode, "invalid PoE2 server offset");
			return (*found)[0];
		}

		Result<Social> find_social(Section const& code, Result<Offset> server)
		{
			if (!server) return std::unexpected(server.error());
			auto records = optional(code, social_load);
			if (!records) return std::unexpected(records.error());
			UniqueSite teams;
			party.each(code,
				[&](Site s)
				{
					std::array<Instruction, 5> ops;
					if (!sequence(code, s.end, ops)) return true;
					constexpr auto cursor = ZYDIS_REGISTER_RAX;
					if (!ops[0].is(ZYDIS_MNEMONIC_CMP) || !ops[0].field(0, cursor, 0, 32) || !ops[0].immediate(1, 0) ||
						!ops[1].branch(ZYDIS_MNEMONIC_JZ) || !ops[2].is(ZYDIS_MNEMONIC_ADD) ||
						ops[2].reg(0) != cursor || !ops[2].immediate(1, 0x50) || !ops[3].is(ZYDIS_MNEMONIC_CMP) ||
						ops[3].reg(0) != cursor || ops[3].reg(1) != ZYDIS_REGISTER_RCX ||
						ops[4].branch(ZYDIS_MNEMONIC_JNZ) != ops[0].address)
						return true;
					return teams.add(s);
				});
			auto team = teams.require("PoE2 party signature not found");
			if (!team) return std::unexpected(team.error());
			UniqueSite loop;
			social_loop.each(code,
				[&](Site s)
				{
					auto step = advance.at(code, s[3]);
					if (!step || !activity.at(code, (*step)[1])) return true;
					s.operands[3] = (*step)[0];
					return loop.add(s);
				});
			auto iter = loop.require("PoE2 social iteration signature not found");
			if (!iter) return std::unexpected(iter.error());
			auto const& s = *iter;
			auto base = (*team)[1];
			if ((*records && ((**records)[0] != s[0] || (**records)[1] != s[1])) || s[0] != s[1] + 8 ||
				(*team)[0] != base + 8 || !field(s[1], 8) || !field(base, 8) || !separated(s[1], base, 24) ||
				s[3] < 0x88 || s[3] > 0x1000 || s[3] % 8 || s[2] < 0x82 || s[2] >= s[3])
				return fail(Errc::decode, "inconsistent PoE2 social vectors");
			return Social{*server, s[1], base, s[3], s[2]};
		}

		Result<Entities> find_entities(Section const& code)
		{
			UniqueSite ids, lookups;
			tree_walk.each(code,
				[&](Site s)
				{
					std::array<Instruction, 10> ops;
					if (!sequence(code, s.start, ops)) return true;
					auto owner = ops[0].base(1), node = ops[4].reg(0);
					auto flag = ops[5].displacement(0);
					if (!preserved(owner) || !ops[0].load(owner, s[0], 64) || ops[0].reg(0) != ZYDIS_REGISTER_RAX ||
						!ops[4].load(ZYDIS_REGISTER_RBX, 0x28, 64) || !flag || !ops[5].is(ZYDIS_MNEMONIC_TEST) ||
						!ops[5].field(0, node, *flag, 8) || !ops[5].immediate(1, 1) ||
						!ops[6].branch(ZYDIS_MNEMONIC_JNZ))
						return true;
					s.operands[1] = *flag;
					if (ops[7].is(ZYDIS_MNEMONIC_MOV) && ops[7].reg(0) == ZYDIS_REGISTER_RCX && ops[7].reg(1) == node &&
						ops[8].call() && ops[9].is(ZYDIS_MNEMONIC_TEST) && ops[9].reg(0) == ZYDIS_REGISTER_AL &&
						ops[9].reg(1) == ZYDIS_REGISTER_AL)
						return lookups.add(s);
					auto id = ops[7].displacement(0);
					if (!id || !ops[7].is(ZYDIS_MNEMONIC_CMP) || !ops[7].field(0, node, *id, 32) ||
						!ops[7].immediate(1, 0x40000000) || !ops[8].branch(ZYDIS_MNEMONIC_JNB) ||
						!ops[9].is(ZYDIS_MNEMONIC_TEST) || ops[9].base(0) != node || ops[9].args[0].size != 8 ||
						!ops[9].immediate(1, 4))
						return true;
					s.operands[2] = *id;
					return ids.add(s);
				});
			auto tree = ids.require("PoE2 entity tree signature not found");
			if (!tree) return std::unexpected(tree.error());
			auto confirm = lookups.require("PoE2 entity tree confirmation not found");
			if (!confirm) return std::unexpected(confirm.error());
			auto const& s = *tree;
			if (s[0] != (*confirm)[0] || s[1] != (*confirm)[1] || s[1] != s[2] + 4 || !field(s[0], 8) ||
				!field(s[2], 4))
				return fail(Errc::decode, "inconsistent PoE2 entity tree operands");
			return Entities{s[0], s[2]};
		}

		Result<Gold> find_gold(Section const& code, Result<Offset> server)
		{
			if (!server) return std::unexpected(server.error());
			UniqueSite valid;
			gold_type.each(code,
				[&](Site site)
				{
					std::array<Instruction, 5> ops;
					if (!sequence(code, site.end, ops)) return true;
					auto data = ops[1].displacement(1), amount = ops[2].displacement(1);
					auto skip = ops[3].branch(ZYDIS_MNEMONIC_JMP);
					if (!data || !amount || !field(*data, 8) || !field(*amount, 4) ||
						ops[0].branch(ZYDIS_MNEMONIC_JNZ) != ops[4].address ||
						!ops[1].load(ZYDIS_REGISTER_RDX, *data, 64) || !ops[2].load(ops[1].reg(0), *amount, 32) ||
						!skip || *skip <= ops[4].address || !code.contains(*skip) || !ops[4].is(ZYDIS_MNEMONIC_MOV) ||
						(ops[4].base(0) != ZYDIS_REGISTER_RSP && ops[4].base(0) != ZYDIS_REGISTER_RDX) ||
						ops[4].args[0].size != 32 || !ops[4].immediate(1, 0))
						return true;
					site.operands[0] = *data;
					site.operands[1] = *amount;
					return valid.add(site);
				});
			auto site = valid.require("PoE2 gold fields not found");
			if (!site) return std::unexpected(site.error());
			return Gold{*server, (*site)[0], (*site)[1]};
		}

		bool component(Bytes name)
		{
			constexpr Bytes alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";
			return !name.empty() && name.size() < 64 && name.find_first_not_of(alphabet) == name.npos;
		}

		Result<Getters> collect_getters(Image const& image)
		{
			Getters getters;
			getter.each(image.text(),
				[&](Site s)
				{
					auto bytes = image.tail(s[0]).substr(0, 64);
					auto end = bytes.find('\0');
					if (end != bytes.npos && component(bytes.substr(0, end)))
						getters.emplace(s.start, bytes.substr(0, end));
					return getters.size() <= 2048;
				});
			if (getters.size() > 2048) return fail(Errc::decode, "too many PoE2 component getters");
			return getters;
		}

		Result<Panels> find_panels(Image const& image)
		{
			auto root = unique(image.text(), ui_root, "PoE2 UI root signature not found");
			if (!root) return std::unexpected(root.error());
			auto flags = unique(image.text(), visibility, "PoE2 UI visibility signature not found");
			if (!flags) return std::unexpected(flags.error());
			if (!image.data((*root)[0], 24, true) || (*root)[0] % 8 || !field((*flags)[0], 4))
				return fail(Errc::decode, "invalid PoE2 panel fields");
			return detail::panels(image, (*root)[0], (*flags)[0]);
		}
	} // namespace

	Result<Layout> discover(image::Image const& image, std::string hash)
	{
		auto const& code = image.text();
		auto root = unique(code, root_slot, "PoE2 game root signature not found");
		if (!root) return std::unexpected(root.error());
		if (!image.data((*root)[0], 8, true)) return fail(Errc::decode, "invalid PoE2 game root");
		auto state = state_fields(code);
		if (!state) return std::unexpected(state.error());
		auto getters = collect_getters(image);
		if (!getters) return std::unexpected(getters.error());
		auto data = server(code);
		auto local = local_entities(image);
		if (local && data && *data >= *local && *data < *local + 16)
			local = fail(Errc::decode, "local entity vector overlaps server data");
		Layout result{(*root)[0], state->state, find_area(image, state->zone), data, local,
			detail::player(image, *getters), find_gold(code, data), find_panels(image), find_social(code, data),
			find_entities(code), std::move(*getters), image.size, std::move(hash)};
		if (auto valid = result.validate(); !valid) return std::unexpected(valid.error());
		return result;
	}

	Status Panels::complete() const
	{
		for (auto name : detail::panel_names)
			if (!slots.contains(name)) return fail(Errc::decode, "missing or ambiguous PoE2 panel binding");
		return {};
	}

	Status Layout::validate() const
	{
		auto pointer = [this](Rva rva)
		{
			return rva >= 4096 && !(rva % 8) && size >= 24 && rva <= size - 24;
		};
		if (!pointer(root) || !field(ingame, 8) || sha256.size() != 64 ||
			sha256.find_first_not_of("0123456789abcdefABCDEF") != sha256.npos || getters.size() > 2048)
			return fail(Errc::decode, "invalid PoE2 image or root");
		for (auto const& [rva, name] : getters)
			if (rva < 4096 || rva >= size || !component(name)) return fail(Errc::decode, "invalid component getter");
		if (local && !field(*local, 8)) return fail(Errc::decode, "invalid local entity offset");
		if (area &&
			(!field(area->zone, 8) || !field(area->change_key, 4) || !separated(area->zone, area->change_key, 8)))
			return fail(Errc::decode, "invalid zone layout");
		if (gold && (!field(gold->server, 8) || !field(gold->data, 8) || !field(gold->value, 4)))
			return fail(Errc::decode, "invalid gold layout");
		if (entities && (!field(entities->tree, 8) || !field(entities->id, 4)))
			return fail(Errc::decode, "invalid entity layout");
		if (social &&
			(!field(social->server, 8) || !field(social->records, 8) || !field(social->party, 8) ||
				!separated(social->records, social->party, 24) || social->stride < 0x88 || social->stride > 0x1000 ||
				social->stride % 8 || social->online < 0x82 || social->online >= social->stride))
			return fail(Errc::decode, "invalid social layout");
		if (panels)
		{
			if (!pointer(panels->root) || !field(panels->flags, 4)) return fail(Errc::decode, "invalid panel root");
			std::set<Offset> offsets, types;
			for (auto const& [name, slot] : panels->slots)
				if (!std::ranges::contains(detail::panel_names, name) || !field(slot.offset, 8) ||
					!offsets.insert(slot.offset).second || !types.insert(slot.type).second || slot.type % 8 ||
					slot.type < 4096 || slot.type > size - 8)
					return fail(Errc::decode, "invalid or duplicate panel binding");
		}
		if (player)
		{
			auto [name, level, xp] = *player;
			if (!field(name, 8) || !field(level, 1) || (level >= name && level < name + 32))
				return fail(Errc::decode, "invalid PoE2 character fields");
			if (xp && (!field(*xp, 4) || (*xp >= name && *xp < name + 32) || (level >= *xp && level < *xp + 4)))
				return fail(Errc::decode, "invalid PoE2 experience field");
		}
		return {};
	}

	image::Checks compatibility(Result<Layout> const& layout)
	{
		image::Checks out;
		out.record("root", "Game state", {}, evidence(layout), "root and in-game data");
		if (!layout) return out;
		auto const& l = *layout;
		auto require = [&](Status status, std::initializer_list<std::string_view> names) -> Status
		{
			if (!status) return status;
			for (auto name : names)
				if (!std::ranges::contains(l.getters, name, &Getters::value_type::second))
					return fail(Errc::decode, "required component getter unavailable");
			return {};
		};
		out.record("area", "Zone", {}, evidence(l.area), "zone and area key");
		out.record("panels", "Panels", {}, l.panels ? l.panels->complete() : evidence(l.panels),
			"root, visibility and panel types");
		out.record("server", "Server data", {}, evidence(l.server), "in-game server pointer");
		out.record("local", "Local entities", {}, evidence(l.local), "Player component loop");
		out.record("player", "Character", {"local"}, require(evidence(l.player), {"Stats", "Player"}),
			"Stats and Player getters, name and level");
		out.record("experience", "Experience", {"player"},
			l.player ? evidence(l.player->experience) : evidence(l.player), "labeled Player experience field");
		out.record("gold", "Gold", {"player", "server"}, evidence(l.gold), "gold fields");
		out.record("social", "Social", {"server"}, evidence(l.social), "social and party vectors");
		out.record("entities", "Entities", {"area", "player"},
			require(evidence(l.entities), {"NPC", "Monster", "Life", "Render", "ObjectMagicProperties", "Positioned"}),
			"tree and component getters");
		return out;
	}
} // namespace retinue::poe2
