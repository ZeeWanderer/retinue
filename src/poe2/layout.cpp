module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

module retinue.poe2.layout;
import retinue.pattern;

namespace retinue::poe2
{
	namespace
	{
		using namespace image;
		using detail::field;

		constexpr Pattern root_slot("57 48 83 ec 40 48 8b f1 33 ed 48 39 2d rel "
									"0f 85 ? 01 00 00 b9 48 01 00 00 e8 ???? 48 8b f8");
		constexpr Pattern old_state("48 8b 8e u4 ba 27 05 00 00 48 81 c1 ? 01 00 00 e8 ???? 85 c0 0f 85 ?? 00 00");
		constexpr Pattern query("48 8b u1 u4 ba u4 48 81 c1 u4 e8 rel 85 c0 0f 85 ???? 48 8b u1 u4 48 8b 88 u4");
		constexpr Pattern town("48 8b 88 u4 48 8b 81 u4 48 85 c0 jz 80 78 14 00 75 ? 80 b8 ???? 00");
		constexpr Pattern tile("48 8d 15 rel 48 8d 8c 24 ???? e8 ???? 8b 93 u4 48 8b c8 e8 ????");
		constexpr Pattern tile_short("48 8d 15 rel 48 8d 4c 24 ? e8 ???? 8b 93 u4 48 8b c8 e8 ????");
		constexpr Pattern server_load("48 c1 e9 20 49 d3 e0 49 03 d0 48 f7 da f0 48 01 15 ???? "
									  "4d 2b c8 49 8b c9 e8 ???? 84 db 0f 84 ?? 00 00 49 8b 87 u4");
		constexpr Pattern collection("84 db jz 49 8b 87 u4 4c 8d 4d ? 4c 89 4d ? 48 8d 4d ? 48 89 4d ? "
									 "48 8d 55 ? 48 89 55 ? 48 8b 70 50 48 8b 58 48");
		constexpr Pattern gold_store("81 79 08 fb d6 a0 dd 75 ? 48 8b 82 u4 8b 88 u4 eb ? c7 44 24 ? 00 00 00 00");
		constexpr Pattern gold_short("81 79 08 fb d6 a0 dd 75 ? 48 8b 82 u4 8b 88 u4 eb ? c7 42 ? 00 00 00 00");
		constexpr Pattern social_load("48 8b 81 u4 48 8b a9 u4 48 89 84 24 88 00 00 00 "
									  "48 3b e8 0f 84 ? 00 00 00 48 83 7d 58 07");
		constexpr Pattern social_loop("48 8b b1 u4 48 8b 99 u4 48 3b de 74 ? "
									  "48 83 7b 50 00 74 ? 80 bb u4 00 74 rel8 48 8d 53 40");
		constexpr Pattern advance("48 81 c3 u4 48 3b de 75 rel8");
		constexpr Pattern activity("48 83 7b 50 00");
		constexpr Pattern party("49 8b 88 u4 49 8b 90 u4 48 3b d1 74 ? 48 8b c2 "
								"83 38 00 74 ? 48 83 c0 50 48 3b c1 75 ?");
		constexpr Pattern padded_party("49 8b 88 u4 49 8b 90 u4 48 3b d1 74 ? 48 8b c2 0f 1f 80 00 00 00 00 "
									   "83 38 00 74 ? 48 83 c0 50 48 3b c1 75 ?");
		constexpr Pattern tree_a("48 8b 86 u4 48 8b 18 48 3b d8 0f 84 ???? 66 90 "
								 "48 8b 7b 28 f6 87 u4 01 75 ? 81 bf u4 00 00 00 40 73 ? f6 87 ???? 04");
		constexpr Pattern tree_b("48 8b 86 u4 48 8b 18 48 3b d8 0f 84 ???? 66 90 "
								 "48 8b 53 28 f6 82 u4 01 75 ? 81 ba u4 00 00 00 40 73 ? f6 82 ???? 04");
		constexpr Pattern confirm_tree("48 8b 87 u4 48 8b 18 48 3b d8 0f 84 ???? 0f 1f 80 00 00 00 00 "
									   "48 8b 73 28 f6 86 u4 01 75 ? 48 8b ce e8 ???? 84 c0");
		constexpr Pattern ui_root("83 3d ???? ff 75 ? 48 8d 05 ???? 48 89 05 ???? 48 8d 0d ???? "
								  "33 c0 48 89 05 ???? 48 89 05 ???? e8 ???? 48 8d 0d ???? e8 ???? "
								  "48 8d 05 rel 48 83 c4 28 c3");
		constexpr Pattern visibility("66 0f 6e c0 8b 82 u4 0f 5b c0 c1 e8 07 f3 0f 59 c1 a8 01 74 09");
		constexpr Pattern getter("48 8d 05 rel c3");

		Result<Site> either(Section const& text, Pattern const& a, Pattern const& b, Bytes missing)
		{
			UniqueSite sites;
			sites.scan(text, a);
			sites.scan(text, b);
			return sites.require(missing);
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
					if (!first) first = s;
					auto const& a = *first;
					mismatch = (s[0] & 0xf8) != 0x88 || (s[0] & 7) == 4 || s[5] != s[0] - 8 || s[1] != s[6] ||
					           !code.contains(s[4]) || s[1] != a[1] || s[3] != a[3] || s[4] != a[4] || s[7] != a[7] ||
					           (*legacy && (**legacy)[0] != s[1]);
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
			auto team = either(code, party, padded_party, "PoE2 party signature not found");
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
			auto tree = either(code, tree_a, tree_b, "PoE2 entity tree signature not found");
			if (!tree) return std::unexpected(tree.error());
			auto confirm = unique(code, confirm_tree, "PoE2 entity tree confirmation not found");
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
			auto site = either(code, gold_store, gold_short, "PoE2 gold signature not found");
			if (!site) return std::unexpected(site.error());
			if (!field((*site)[0], 8) || !field((*site)[1], 4)) return fail(Errc::decode, "invalid PoE2 gold fields");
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
		// The local-player vector immediately follows the corroborated server pointer.
		auto local = data.transform([](Offset offset) { return offset + 8; });
		if (local && !field(*local, 8)) local = fail(Errc::decode, "invalid local entity vector");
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
		out.record("local", "Local entities", {"server"}, evidence(l.local), "local entity vector");
		out.record("player", "Character", {"local"}, require(evidence(l.player), {"Stats", "Player"}),
			"Stats and Player getters, name and level");
		out.record("experience", "Experience", {"player"},
			l.player ? evidence(l.player->experience) : evidence(l.player), "labeled Player experience field");
		out.record("gold", "Gold", {"player"}, evidence(l.gold), "gold fields");
		out.record("social", "Social", {"server"}, evidence(l.social), "social and party vectors");
		out.record("entities", "Entities", {"area", "player"},
			require(evidence(l.entities), {"NPC", "Monster", "Life", "Render", "ObjectMagicProperties", "Positioned"}),
			"tree and component getters");
		return out;
	}
} // namespace retinue::poe2
