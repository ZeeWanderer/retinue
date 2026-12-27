module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

module retinue.warframe.player;

namespace retinue::warframe::player
{
	namespace
	{
		using layout::Equipment;
		using Variants = std::unordered_map<Address, Address>;
		constexpr std::string_view suit_base = "/Lotus/Types/Game/PowerSuits/PlayerPowerSuit";

		bool derives(Records& r, Address actual, Address type)
		{
			for (unsigned i = 0; i < 32 && actual; ++i)
			{
				if (actual == type) return true;
				auto parent = r.read(actual, r.fields.parent);
				if (!parent || *parent == actual) break;
				actual = *parent;
			}
			return false;
		}

		Result<Table> store(Records& r, Equipment const& layout)
		{
			auto index = r.registry(layout.registry);
			if (!index) return std::unexpected(index.error());
			Address rules{};
			for (unsigned i = 0; i < index->size(); ++i)
			{
				auto entry = index->row(i);
				if (field<unsigned>(entry, 0) != layout.registry.rules) continue;
				auto owner = r.read(field<Address>(entry, 8));
				if (rules || !owner || !*owner) return fail(Errc::decode, "ambiguous or invalid game rules");
				rules = *owner;
			}
			if (auto ok = index->check(r.memory); !ok) return std::unexpected(ok.error());
			auto members = r.read<std::array<Address, 1024>>(rules);
			if (!members) return fail(Errc::decode, "game rules unavailable");

			// The rules member can be a resource, a holder or a reference to a holder.
			std::optional<Table> result;
			auto const& m = layout.manifests;
			for (auto ref : *members)
			{
				for (unsigned level = 0; level <= 2 && ref && ref % 8 == 0; ++level)
				{
					if (!r.memory.readable(ref, 0x48)) break;
					auto type = r.read(ref, r.fields.type);
					if (type && derives(r, *type, r.base + layout.items))
					{
						auto table = r.table(ref, m.store, m.store_stride, 100000);
						if (table && table->size())
						{
							if (result && result->owner != table->owner)
								return fail(Errc::decode, "ambiguous store manifest");
							result = std::move(*table);
						}
					}
					auto next = r.read(ref);
					if (!next || *next == ref) break;
					ref = *next;
				}
			}
			if (!result) return fail(Errc::decode, "store manifest unavailable");
			return std::move(*result);
		}

		Result<Address> first_mode(Records& r, std::span<char const> row, unsigned offset)
		{
			auto modes = field<Range>(row, offset);
			if (modes.length > modes.capacity || modes.length % 8 || modes.capacity > 512 * 8)
				return fail(Errc::decode, "invalid variant modes");
			if (!modes.length) return Address{};
			if (!r.memory.readable(modes.data, modes.length)) return fail(Errc::decode, "unreadable variant modes");
			return r.read(modes.data);
		}

		unsigned score(Records& r, Table const& table, unsigned modes)
		{
			Address previous{};
			unsigned total{};
			for (unsigned i = 0; i < std::min(table.size(), 32u); ++i)
			{
				auto row = table.row(i);
				auto key = field<Address>(row, 0);
				if (!key || key < previous) return 0;
				previous = key;
				auto path = r.name(key);
				if (!path) return 0;
				total += path->starts_with("/Lotus/");
				auto target = first_mode(r, row, modes);
				if (!target) return 0;
				if (*target)
				{
					auto name = r.name(*target);
					if (!name) return 0;
					if (name->starts_with("/Lotus/")) total += 2;
				}
			}
			return total;
		}

		Result<Table> variants(Records& r, Equipment const& layout)
		{
			auto& m = layout.manifests;
			if (m.variant_stride > 128 || m.variant_stride < 24 || m.modes > m.variant_stride - 16)
				return fail(Errc::decode, "invalid variant entry layout");
			auto descriptor = r.base + layout.variants;
			unsigned best{}, candidates{};
			bool ambiguous = false;
			std::optional<Table> result;
			// The variant registry is independent of the store. Only consider aligned
			// descriptor fields in private regions; rank by interpretable mode pairs.
			std::vector<Address> scratch(1u << 19);
			for (auto& region : r.memory.regions())
			{
				if (!region.heap()) continue;
				auto cursor = region.begin;
				while (cursor < region.end)
				{
					auto count = std::min<std::size_t>((region.end - cursor) / 8, scratch.size());
					if (!count) break;
					auto ok = r.memory.read(cursor, {reinterpret_cast<char*>(scratch.data()), count * 8});
					if (!ok)
					{
						if (ok.error().code == Errc::cancelled) return std::unexpected(ok.error());
						break;
					}
					auto words = std::span(scratch).first(count);
					for (auto pos = std::ranges::find(words, descriptor); pos != words.end();
						pos = std::find(pos + 1, words.end(), descriptor))
					{
						Address at = cursor + 8 * (pos - words.begin());
						if (at < r.fields.type) continue;
						if (++candidates > 4096) return fail(Errc::decode, "excessive variant candidates");
						auto table = r.table(at - r.fields.type, m.variants, m.variant_stride, 50000);
						if (!table || !table->size()) continue;
						auto rating = score(r, *table, m.modes);
						if (rating < 24 || rating < best) continue;
						ambiguous = rating == best;
						best = rating;
						result = std::move(*table);
					}
					cursor += count * 8;
				}
			}
			if (ambiguous) return fail(Errc::decode, "ambiguous variant manifest");
			if (!result) return fail(Errc::decode, "variant manifest unavailable");
			auto current = r.read(result->owner - m.variants, r.fields.type);
			if (!current || *current != descriptor) return fail(Errc::decode, "variant manifest moved");
			return std::move(*result);
		}

		struct Item
		{
			Address type;
			unsigned category;
			bool excluded, described, eligible;
			std::string path;
		};

		Result<std::optional<Item>> product(Records& r, layout::Store const& layout, Address ref, double time)
		{
			if (!ref) return std::nullopt;
			auto item = r.read(ref);
			if (!item) return std::unexpected(item.error());
			if (!*item) return std::nullopt;
			auto category = r.read<unsigned char>(*item, layout.category);
			if (!category) return std::unexpected(category.error());
			if (*category != 0 && *category != 1 && *category != 3 && *category != 5) return std::nullopt;
			auto type = r.read(*item, layout.resource);
			auto description = r.read<unsigned>(*item, layout.description);
			auto exclusion = r.read<unsigned char>(*item, layout.exclusion);
			auto flags = r.read<unsigned char>(*item, layout.flags);
			auto start = r.read<std::int64_t>(*item, layout.start);
			auto expiry = r.read<std::int64_t>(*item, layout.expiry);
			if (!type || !*type || !description || !exclusion || !flags || !start || !expiry)
				return fail(Errc::decode, "store item fields unavailable");
			auto path = r.name(*type);
			if (!path) return std::unexpected(path.error());
			bool active = (!*start || *start <= time) && (!*expiry || *expiry >= time) && (*flags & 0x20);
			return Item{*type, *category, (*exclusion & 1) != 0, *description != 0, active, std::move(*path)};
		}

		bool base_weapon(std::string_view name)
		{
			for (auto token : {"MK1", "StartingRifle", "Wraith", "Vandal", "Prisma", "Syndicate", "Modular", "Gear"})
				if (name.contains(token)) return false;
			return true;
		}

		struct Catalog
		{
			Pools pools;
			std::unordered_map<Address, std::string> suits;
			Variants weapons;

			Status add(Records& r, Item const& item, Address weapon)
			{
				auto& path = item.path;
				bool suit = item.category == 3;
				bool base = base_weapon(path);
				if (suit)
				{
					pools.owned_suits.push_back(path);
					if (!item.excluded) pools.suits.push_back(path);
				}
				else
				{
					if (!item.described) return {};
					if (base && item.eligible && !item.excluded && !path.contains("Prime") &&
						!path.contains("Bayonet/TnBayonet"))
					{
						auto& pool = item.category == 0 ? pools.secondaries :
						             item.category == 1 ? pools.primaries :
						                                  pools.melees;
						pool.push_back(path);
					}
					if ((!base || item.excluded) && !path.contains("Modular")) return {};
				}

				std::array<Address, 32> chain;
				unsigned size{};
				for (auto next = item.type; next;)
				{
					auto seen = std::span(chain).first(size);
					if (size == chain.size() || std::ranges::contains(seen, next))
						return fail(Errc::decode, "invalid resource inheritance chain");
					chain[size++] = next;
					auto parent = r.read(next, r.fields.parent);
					if (!parent) return std::unexpected(parent.error());
					next = *parent;
				}
				if (suit)
				{
					for (unsigned i = 1; i < size; ++i)
					{
						auto ancestor = r.name(chain[i]);
						if (!ancestor) return std::unexpected(ancestor.error());
						if (*ancestor != suit_base) continue;
						auto [target, inserted] = suits.try_emplace(chain[i - 1], path);
						if (!inserted && target->second != path) pools.suit_aliases.push_back({path, target->second});
						break;
					}
				}
				else
				{
					auto ancestors = std::span(chain).first(size);
					auto boundary = std::ranges::find(ancestors, weapon);
					for (auto current = ancestors.begin(); current != ancestors.end(); ++current)
					{
						auto entry = weapons.find(*current);
						if (entry != weapons.end())
						{
							auto canonical = r.name(entry->second);
							if (!canonical) return std::unexpected(canonical.error());
							pools.owned_weapons.push_back(path);
							if (*canonical != path) pools.weapon_aliases.push_back({path, std::move(*canonical)});
							break;
						}
						if (boundary == ancestors.end() || current > boundary) break;
						auto name = r.name(*current);
						if (!name) return std::unexpected(name.error());
						if (name->contains("Base")) break;
					}
				}
				return {};
			}
		};
	} // namespace

	Result<Pools> metadata(Observation& memory, Address base, layout::Equipment const& layout)
	{
		if (layout.manifests.store_stride < 8 || layout.manifests.store_stride > 128)
			return fail(Errc::invalid, "invalid store entry layout");
		Records r{memory, base, layout.resources, 0, {}};
		auto clock = r.read<double>(base, layout.time);
		if (!clock || !std::isfinite(*clock)) return fail(Errc::decode, "invalid game time");
		auto products = store(r, layout);
		if (!products) return std::unexpected(products.error());
		auto modes = variants(r, layout);
		if (!modes) return std::unexpected(modes.error());
		Catalog catalog;
		for (unsigned i = 0; i < modes->size(); ++i)
		{
			auto row = modes->row(i);
			auto target = first_mode(r, row, layout.manifests.modes);
			if (!target) return std::unexpected(target.error());
			if (*target) catalog.weapons[field<Address>(row, 0)] = *target;
		}
		for (unsigned i = 0; i < products->size(); ++i)
		{
			auto entry = product(r, layout.store, field<Address>(products->row(i), 0), *clock);
			if (!entry) return std::unexpected(entry.error());
			if (!*entry) continue;
			if (auto ok = catalog.add(r, **entry, base + layout.weapon); !ok) return std::unexpected(ok.error());
		}
		auto& pools = catalog.pools;
		for (auto pool : {&pools.suits, &pools.primaries, &pools.secondaries, &pools.melees})
			if (pool->size() < 3 || std::ranges::any_of(*pool, [](auto& name) { return !name.starts_with("/Lotus/"); }))
				return fail(Errc::decode, "incomplete Archimedea equipment pools");
		if (auto ok = modes->check(memory); !ok) return std::unexpected(ok.error());
		if (auto ok = products->check(memory); !ok) return std::unexpected(ok.error());
		if (auto ok = r.check(); !ok) return std::unexpected(ok.error());
		return std::move(pools);
	}
} // namespace retinue::warframe::player
