module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <iconv.h>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.state;

namespace retinue::poe2::state
{
	namespace
	{
		constexpr std::array<std::string_view, 12> states{"AreaLoadingState", "ChangePasswordState", "CreditsState",
			"EscapeState", "InGameState", "LoadingState", "LoginState", "PreGameState", "CreateCharacterState",
			"SelectCharacterState", "DeleteCharacterState", "WaitingState"};

		Result<std::string> text(std::span<char16_t> units, unsigned limit)
		{
			for (auto c : units)
				if (c < 32 || (c >= 0x7f && c <= 0x9f)) return fail(Errc::decode, "control character in game text");
			iconv_t converter = ::iconv_open("UTF-8", "UTF-16LE");
			if (converter == (iconv_t)-1) return fail(Errc::decode, "UTF-16 conversion unavailable");
			std::string result(std::min<std::size_t>(units.size() * 3, limit), '\0');
			char* input = reinterpret_cast<char*>(units.data());
			auto in = units.size_bytes();
			char* output = result.data();
			auto left = result.size();
			auto status = ::iconv(converter, &input, &in, &output, &left);
			::iconv_close(converter);
			if (status == std::size_t(-1) || in) return fail(Errc::decode, "invalid or oversized UTF-16 text");
			result.resize(result.size() - left);
			return result;
		}

		Result<unsigned> xp(Sample& s, Address player, unsigned level)
		{
			auto field = s.layout.player->experience;
			if (!field) return std::unexpected(field.error());
			auto value = s.get<unsigned>(player + *field);
			if (!value) return std::unexpected(value.error());
			if (!valid_experience(level, *value)) return fail(Errc::decode, "experience disagrees with level");
			return *value;
		}
	} // namespace

	bool Sample::valid(Address value) const
	{
		return value >= 65536 && value <= 0x00007fffffff0000 && !(value % 8) && memory.readable(value, 8);
	}

	Result<Address> Sample::pointer(Address address)
	{
		auto p = get<Address>(address);
		if (!p) return p;
		if (!valid(*p)) return fail(Errc::decode, "invalid game pointer");
		return p;
	}

	Result<std::vector<Address>> Sample::pointers(Address address, unsigned limit)
	{
		auto header = get<std::array<Address, 2>>(address);
		if (!header) return std::unexpected(header.error());
		auto [begin, end] = *header;
		if (end < begin || (end - begin) % 8 || end - begin > limit * 8 || (end != begin && !valid(begin)))
			return fail(Errc::decode, "invalid pointer vector");
		std::vector<Address> values((end - begin) / 8);
		auto ok = memory.read(begin, {reinterpret_cast<char*>(values.data()), end - begin});
		if (!ok) return std::unexpected(ok.error());
		for (auto p : values)
			if (!valid(p)) return fail(Errc::decode, "unmapped vector entry");
		return values;
	}

	Result<std::string> Sample::terminated(Address address)
	{
		if (address < 65536 || address > 0x00007fffffff0000) return fail(Errc::decode, "invalid game string");
		std::array<char16_t, 512> units;
		for (unsigned i = 0; i < units.size(); ++i)
		{
			auto u = get<char16_t>(address + i * 2);
			if (!u) return std::unexpected(u.error());
			if (!*u && i) return text(std::span(units).first(i), 512);
			if (!*u) return fail(Errc::decode, "empty game string");
			units[i] = *u;
		}
		return fail(Errc::decode, "unterminated game string");
	}

	Result<std::string> Sample::string(Address object, unsigned max_bytes, bool allow_empty)
	{
		// Historical recordings of local names contain only length, capacity and
		// live characters. Social records also retain the entire inline header.
		using Header = std::array<Address, 4>;
		Header before{};
		if (allow_empty)
		{
			auto h = get<Header>(object);
			if (!h) return std::unexpected(h.error());
			before = *h;
		}
		auto bounds = get<std::array<Address, 2>>(object + 16);
		if (!bounds) return std::unexpected(bounds.error());
		auto [length, capacity] = *bounds;
		if ((!allow_empty && length == 0) || length > capacity || capacity > 4096 || length > 512)
			return fail(Errc::decode, "invalid game string bounds");
		Address address = object;
		if (capacity > 7 && length)
		{
			auto p = pointer(object);
			if (!p) return std::unexpected(p.error());
			address = *p;
		}
		std::array<char16_t, 512> units;
		auto ok = memory.read(address, {reinterpret_cast<char*>(units.data()), length * 2});
		if (!ok) return std::unexpected(ok.error());
		if (allow_empty && get<Header>(object).value_or(Header{UINT64_MAX}) != before)
			return fail(Errc::decode, "social string changed");
		if (!length) return std::string{};
		return text(std::span(units).first(length), max_bytes);
	}

	Result<unsigned> Sample::area_key(Address frame)
	{
		if (!layout.area) return std::unexpected(layout.area.error());
		return get<unsigned>(frame + layout.area->change_key);
	}

	Result<Zone> Sample::zone(Address frame)
	{
		if (!layout.area) return std::unexpected(layout.area.error());
		auto zone = pointer(frame + layout.area->zone);
		if (!zone) return std::unexpected(zone.error());
		auto name_at = get<Address>(*zone + 8);
		if (!name_at) return std::unexpected(name_at.error());
		auto name = terminated(*name_at);
		if (!name) return std::unexpected(name.error());
		auto town = get<std::uint8_t>(*zone + 0x14);
		auto key = area_key(frame);
		if (!town || !key) return fail(Errc::decode, "missing area fields");
		bool local = *town == 1 || (!*town && name->contains("Hideout"));
		return Zone{std::move(*name), local, *key};
	}

	Result<std::vector<Address>> Sample::locals(Address frame)
	{
		if (!layout.local) return std::unexpected(layout.local.error());
		return pointers(frame + *layout.local, 32);
	}

	std::string_view Sample::accessor(Address address) const
	{
		if (address < base || address - base >= layout.size) return {};
		auto item = layout.getters.find(Rva(address - base));
		return item == layout.getters.end() ? std::string_view{} : std::string_view(item->second);
	}

	Result<Components> Sample::components(Address entity, bool local)
	{
		auto values = pointers(entity + 0x10, 128);
		if (!values) return std::unexpected(values.error());
		std::vector<Accessors const*> methods;
		methods.reserve(values->size());
		for (Address component : *values)
		{
			auto table = pointer(component);
			if (!table) return std::unexpected(table.error());
			auto entry = tables.find(*table);
			if (entry == tables.end())
			{
				Accessors names{};
				if (local)
				{
					auto all = get<std::array<Address, 15>>(*table);
					if (!all) return std::unexpected(all.error());
					for (unsigned i = 0; i < names.size(); ++i) names[i] = accessor((*all)[i]);
				}
				else
				{
					if (!slot) return fail(Errc::decode, "unknown component getter slot");
					auto method = get<Address>(*table + *slot * 8);
					if (!method) return std::unexpected(method.error());
					names[*slot] = accessor(*method);
				}
				entry = tables.emplace(*table, names).first;
			}
			methods.push_back(&entry->second);
			if (local)
			{
				for (unsigned i = 0; i < entry->second.size(); ++i)
				{
					if (entry->second[i] != "Stats") continue;
					if (slot && *slot != i) return fail(Errc::decode, "ambiguous component getter");
					slot = i;
				}
			}
		}
		if (!slot) return fail(Errc::decode, "missing component getter");
		Components result;
		for (std::size_t i = 0; i < methods.size(); ++i)
		{
			auto name = (*methods[i])[*slot];
			if (name.empty() && local) continue;
			if (name.empty() || !result.emplace(name, (*values)[i]).second)
				return fail(Errc::decode, "unknown or duplicate entity component");
		}
		if (!local)
		{
			auto after = pointers(entity + 0x10, 128);
			if (!after || *after != *values) return fail(Errc::decode, "entity components changed");
		}
		return result;
	}

	Result<Character> Sample::player(Address frame, Snapshot& out)
	{
		if (!layout.player) return std::unexpected(layout.player.error());
		auto local = locals(frame);
		if (!local || local->empty()) return fail(Errc::decode, "local player unavailable");
		auto fields = components(local->front(), true);
		if (!fields) return std::unexpected(fields.error());
		auto found = fields->find("Player");
		if (found == fields->end()) return fail(Errc::decode, "missing Player component");
		auto p = found->second;
		auto name = string(p + layout.player->name, 256);
		if (!name) return std::unexpected(name.error());
		auto level = get<std::uint8_t>(p + layout.player->level);
		if (!level || *level < 1 || *level > 100) return fail(Errc::decode, "invalid character level");
		Character character{std::move(*name), {}, *level, {}, {}, {}};
		if (auto info = pointer(p + 0x1a8))
		{
			if (auto at = get<Address>(*info + 0x10))
			{
				auto profession = terminated(*at);
				if (profession && profession->size() <= 128) character.profession = std::move(*profession);
			}
		}
		if (auto i = fields->find("Life"); i != fields->end())
		{
			auto life = get<int>(i->second + 0x1e0);
			if (!life || *life < 0 || *life >= 100000000) return fail(Errc::decode, "invalid character life");
			character.life = *life;
		}
		character.experience = optional_field(out, "experience", xp(*this, p, *level));
		return character;
	}

	Result<int> Sample::gold(Address frame)
	{
		if (!layout.gold) return std::unexpected(layout.gold.error());
		auto server = pointer(frame + layout.gold->server);
		if (!server) return std::unexpected(server.error());
		auto inventory = pointer(*server + 0x60);
		if (!inventory) return std::unexpected(inventory.error());
		auto data = pointer(*inventory + layout.gold->data);
		if (!data) return std::unexpected(data.error());
		return get<int>(*data + layout.gold->value);
	}

	Status Sample::panels(Snapshot& out)
	{
		if (!layout.panels) return std::unexpected(layout.panels.error());
		auto& panels = *layout.panels;
		auto address = base + panels.root + 8;
		auto root = pointer(address);
		if (!root) return std::unexpected(root.error());
		auto ui = pointer(*root + 8);
		if (!ui) return std::unexpected(ui.error());
		auto status = panels.complete();
		bool any = false;
		for (auto& [name, slot] : panels.slots)
		{
			auto& visible = out.panels[name];
			auto item = get<Address>(*ui + slot.offset);
			if (item && !*item) continue;
			if (!item || !valid(*item) || get<Address>(*item).value_or(0) != base + slot.type)
			{
				status = fail(Errc::decode, "unexpected panel type");
				continue;
			}
			auto flags = get<unsigned>(*item + panels.flags);
			if (!flags) status = std::unexpected(flags.error());
			else
			{
				visible = (*flags & 0x800) != 0;
				any = true;
			}
		}
		if (pointer(address).value_or(0) != *root || pointer(*root + 8).value_or(0) != *ui)
		{
			out.panels.clear();
			return fail(Errc::decode, "panel root changed");
		}
		if (status && !any) return fail(Errc::decode, "no live panels");
		return status;
	}

	Result<Snapshot> observe(session::Observation& memory, Address base, Layout const& layout)
	{
		if (base < 65536 || base > 0x00007fffffff0000 - layout.size) return fail(Errc::invalid, "invalid game base");
		Sample sample{memory, base, layout, {}, {}};
		auto root = sample.pointer(base + layout.root);
		if (!root) return std::unexpected(root.error());
		auto active = sample.pointers(*root + 0x28, 16);
		if (!active) return std::unexpected(active.error());
		auto objects = sample.get<std::array<Address, states.size() * 2>>(*root + 0x50);
		if (!objects) return std::unexpected(objects.error());
		std::map<Address, std::string_view> known;
		for (unsigned i = 0; i < states.size(); ++i)
		{
			auto p = (*objects)[i * 2];
			if (p && (!sample.valid(p) || !known.emplace(p, states[i]).second))
				return fail(Errc::decode, "invalid or duplicate game state");
		}
		Snapshot out{};
		auto has = [&](std::string_view name)
		{
			return std::ranges::contains(out.states, name);
		};
		for (auto address : *active)
		{
			auto entry = known.find(address);
			if (entry == known.end()) continue; // Control blocks share the active vector.
			if (has(entry->second)) return fail(Errc::decode, "duplicate active state");
			out.states.emplace_back(entry->second);
		}
		if (!active->empty() && out.states.empty()) return fail(Errc::decode, "unknown active game state");
		out.scene = has("EscapeState")          ? "escape_menu" :
		            has("AreaLoadingState")     ? "loading" :
		            has("InGameState")          ? "in_game" :
		            has("SelectCharacterState") ? "select_character" :
		            has("LoginState")           ? "login" :
		                                          "unknown";
		if (has("InGameState"))
		{
			auto game = (*objects)[8];
			auto frame = sample.pointer(game + layout.ingame);
			if (!frame) return std::unexpected(frame.error());
			out.area = optional_field(out, "area", sample.zone(*frame));
			if (!has("AreaLoadingState"))
			{
				out.player = optional_field(out, "player", sample.player(*frame, out));
				if (out.player) out.player->gold = optional_field(out, "gold", sample.gold(*frame));
			}
			if (auto status = sample.panels(out); !status) out.issues.push_back({"panels", status.error().operation});
			if (!has("AreaLoadingState"))
			{
				out.social = optional_field(out, "social", sample.party(*frame, out.player ? &*out.player : nullptr));
				if (out.player) out.entities = optional_field(out, "entities", sample.population(*frame));
			}
			if (sample.pointer(*root + 0x90).value_or(0) != game ||
				sample.pointer(game + layout.ingame).value_or(0) != *frame)
				return fail(Errc::decode, "in-game data changed during observation");
		}
		auto current = sample.pointers(*root + 0x28, 16);
		if (!current || *current != *active || sample.pointer(base + layout.root).value_or(0) != *root ||
			!memory.current())
			return fail(Errc::decode, "game session changed during observation");
		return out;
	}
} // namespace retinue::poe2::state
