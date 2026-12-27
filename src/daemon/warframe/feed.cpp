module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.market;
import retinue.daemon.products;

namespace retinue::service
{
	namespace
	{
		auto parse(std::string const& bytes)
		{
			return std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
				yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
		}
		std::string_view text(yyjson_val* row, char const* key)
		{
			auto* field = yyjson_obj_get(row, key);
			if (!yyjson_is_str(field) || yyjson_get_len(field) > 256) return {};
			std::string_view value(yyjson_get_str(field), yyjson_get_len(field));
			if (std::ranges::any_of(value, [](unsigned char c) { return c < 32 || c == 127; })) return {};
			return value;
		}

		std::string era(std::string_view name, std::string_view path)
		{
			auto type = name.substr(0, name.find(' '));
			if (type == "Lith") return "lith";
			if (type == "Meso") return "meso";
			if (type == "Neo") return "neo";
			if (type == "Axi") return "axi";
			if (type == "Requiem") return "requiem";
			if (type == "Vanguard")
			{
				if (path.contains("/T1")) return "lith";
				if (path.contains("/T2")) return "meso";
				if (path.contains("/T3")) return "neo";
				if (path.contains("/T4")) return "axi";
				return "vanguard";
			}
			return {};
		}

		constexpr std::array<std::string_view, 5> grades = {"Intact", "Exceptional", "Flawless", "Radiant", "Relic"};

		std::string normalized(std::string_view text)
		{
			std::string result(text);
			for (char& c : result)
				if (c >= 'A' && c <= 'Z') c += ('a' - 'A');
			return result;
		}

		struct Names
		{
			Listings const& listings;
			std::map<std::string, std::string_view, std::less<>> slugs;
			explicit Names(Listings const& items) : listings(items)
			{
				for (auto const& [slug, listing] : items)
				{
					if (listing.name.empty() || listing.set) continue;
					auto [it, inserted] = slugs.try_emplace(normalized(listing.name), slug);
					if (!inserted) it->second = {};
				}
			}

			std::vector<Reward> rewards(yyjson_val* row, bool secondary) const
			{
				auto* values = yyjson_obj_get(row, "rewards");
				auto size = yyjson_arr_size(values);
				if (!size || size > 32) return {};
				std::vector<Reward> result;
				result.reserve(size);
				auto iter = yyjson_arr_iter_with(values);
				while (auto* entry = yyjson_arr_iter_next(&iter))
				{
					auto* item = secondary ? entry : yyjson_obj_get(entry, "item");
					auto name = text(item, secondary ? "itemName" : "name");
					auto chance = yyjson_get_num(yyjson_obj_get(entry, "chance"));
					auto rarity = text(entry, "rarity");
					if (name.empty() || !(chance > 0 && chance <= 100) || rarity.size() > 64) return {};
					auto& reward = result.emplace_back();
					reward.name = name;
					reward.chance = chance;
					reward.rarity = rarity;
					reward.item = text(item, "uniqueName");
					reward.image = text(item, "imageName");
					reward.forma = name.contains("Forma Blueprint");
					if (reward.forma) continue;
					auto slug = text(yyjson_obj_get(item, "warframeMarket"), "urlName");
					if (!valid_slug(slug))
					{
						auto by_name = slugs.find(normalized(name));
						if (by_name != slugs.end()) slug = by_name->second;
					}
					auto listing = listings.find(slug);
					if (listing == listings.end() || listing->second.set) continue;
					reward.slug = listing->first;
					reward.ducats = listing->second.ducats;
					if (reward.item.empty()) reward.item = listing->second.path;
					if (reward.image.empty() || !listing->second.component_icon.empty())
						reward.image = listing->second.component_image();
				}
				return result;
			}
		};

		// A secondary feed supplies rewards, never identities or vault state. Join
		// only exact, unambiguous (tier, code, refinement) rows.
		unsigned fill_missing(RelicTable& table, Names const& names, std::string const& bytes, unsigned missing)
		{
			if (!missing || bytes.empty()) return missing;
			auto doc = parse(bytes);
			auto* entries = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "relics");
			if (!yyjson_arr_size(entries) || yyjson_arr_size(entries) > 16384) return missing;
			std::map<std::string, yyjson_val*, std::less<>> rows;
			auto iter = yyjson_arr_iter_with(entries);
			while (auto* row = yyjson_arr_iter_next(&iter))
			{
				auto tier = text(row, "tier"), code = text(row, "relicName"), grade = text(row, "state");
				if (tier.empty() || code.empty() || grade.empty() || tier.contains(' ') || code.contains(' ') ||
					grade.contains(' '))
					continue;
				auto [it, unique] =
					rows.try_emplace(std::string(tier) + " " + std::string(code) + " " + std::string(grade), row);
				if (!unique) it->second = nullptr;
			}
			for (auto& [_, variant] : table.variants)
			{
				if (!variant.rewards.empty()) continue;
				auto it = rows.find(variant.name);
				if (it == rows.end() || !it->second) continue;
				variant.rewards = names.rewards(it->second, true);
				if (!variant.rewards.empty()) --missing;
			}
			return missing;
		}
	} // namespace

	namespace
	{
		std::optional<unsigned> number(yyjson_val* entry, char const* name)
		{
			auto* value = yyjson_obj_get(entry, name);
			if (!yyjson_is_uint(value) || yyjson_get_uint(value) > 1000000) return {};
			return unsigned(yyjson_get_uint(value));
		}
		bool offers(yyjson_val* list, std::vector<PublicBook::Offer>& rows)
		{
			if (!yyjson_is_arr(list) || yyjson_arr_size(list) > 128) return false;
			auto orders = yyjson_arr_iter_with(list);
			while (auto* entry = yyjson_arr_iter_next(&orders))
			{
				auto* user = yyjson_obj_get(entry, "user");
				auto& row = rows.emplace_back();
				row.user = text(user, "ingameName");
				row.status = text(user, "status");
				row.platinum = number(entry, "platinum").value_or(0);
				row.quantity = number(entry, "quantity").value_or(1);
				row.per_trade = number(entry, "perTrade").value_or(1);
				row.variant = {number(entry, "rank"), number(entry, "charges"), number(entry, "amberStars"),
					number(entry, "cyanStars"), std::string(text(entry, "subtype"))};
				if (!row.platinum || !row.quantity || !row.per_trade || row.per_trade > 6 || row.status.size() > 32 ||
					!row.variant.valid())
					return false;
			}
			return true;
		}
	} // namespace

	Result<PublicBook> order_book(std::string const& bytes, Listing const& listing)
	{
		auto doc = parse(bytes);
		auto* root = yyjson_doc_get_root(doc.get());
		auto* data = yyjson_obj_get(root, "data");
		auto* error = yyjson_obj_get(root, "error");
		auto* buy = yyjson_obj_get(data, "buy");
		PublicBook book{listing.describe(), {}, {}};
		if ((error && !yyjson_is_null(error)) || !offers(yyjson_obj_get(data, "sell"), book.sell) ||
			(buy && !offers(buy, book.buy)))
			return fail(Errc::decode, "invalid order book");
		auto less = [](auto& a, auto& b)
		{
			return a.platinum < b.platinum;
		};
		std::stable_sort(book.sell.begin(), book.sell.end(), less);
		std::stable_sort(book.buy.rbegin(), book.buy.rend(), less);
		return book;
	}

	Result<Items> index_listings(std::string const& market)
	{
		auto doc = parse(market);
		auto* entries = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "data");
		if (!yyjson_arr_size(entries) || yyjson_arr_size(entries) > 65536)
			return fail(Errc::decode, "invalid market catalog");
		auto items = std::make_shared<Listings>();
		auto parts = yyjson_arr_iter_with(entries);
		unsigned index = 0;
		while (auto* entry = yyjson_arr_iter_next(&parts))
		{
			auto ordinal = index++;
			auto slug = text(entry, "slug");
			auto* ducats = yyjson_obj_get(entry, "ducats");
			auto count = yyjson_get_uint(ducats);
			if (!valid_slug(slug) || count > 10000) continue;
			auto* en = yyjson_obj_get(yyjson_obj_get(entry, "i18n"), "en");
			bool set = false;
			unsigned mastery = 450000;
			auto category = OrderCategory::misc;
			std::vector<std::string> labels;
			auto* list = yyjson_obj_get(entry, "tags");
			if (yyjson_arr_size(list) > 256) return fail(Errc::decode, "too many market tags");
			labels.reserve(yyjson_arr_size(list));
			auto tags = yyjson_arr_iter_with(list);
			while (auto* tag = yyjson_arr_iter_next(&tags))
			{
				if (!yyjson_is_str(tag)) continue;
				std::string_view value(yyjson_get_str(tag), yyjson_get_len(tag));
				if (value.empty()) continue;
				labels.emplace_back(value);
				if (value == "set") set = true;
				if (value == "relic") category = OrderCategory::relics;
				else if (value == "arcane" && category != OrderCategory::relics) category = OrderCategory::arcanes;
				else if (value == "mod" && category == OrderCategory::misc) category = OrderCategory::mods;
				if (value == "warframe" || value == "archwing" || value == "sentinel") mastery = 900000;
			}
			Listing listing{std::string(text(entry, "gameRef")), std::string(text(en, "name")),
				std::string(text(en, "thumb")), unsigned(count), mastery, set, std::string(text(entry, "id")),
				yyjson_get_bool(yyjson_obj_get(entry, "vaulted"))};
			if (listing.image.empty()) listing.image = text(en, "icon");
			if (category == OrderCategory::misc)
			{
				if (set) category = OrderCategory::sets;
				else if (count || slug.ends_with("_blueprint") || slug.ends_with("_chassis") ||
						 slug.ends_with("_neuroptics") || slug.ends_with("_systems"))
					category = OrderCategory::parts;
			}
			listing.category = category;
			listing.tags = std::move(labels);
			listing.has_ducats = yyjson_is_uint(ducats);
			listing.ordinal = ordinal;
			listing.bulk_tradable = yyjson_get_bool(yyjson_obj_get(entry, "bulkTradable"));
			auto component = text(en, "subIcon");
			if (component.starts_with("sub_icons/") && component.size() <= 256) listing.component_icon = component;
			listing.limits = {number(entry, "maxRank"), number(entry, "maxCharges"), number(entry, "maxAmberStars"),
				number(entry, "maxCyanStars"), {}};
			if (!listing.limits.valid() || listing.id.size() > 128) continue;
			auto types = yyjson_arr_iter_with(yyjson_obj_get(entry, "subtypes"));
			while (auto* type = yyjson_arr_iter_next(&types))
			{
				if (!yyjson_is_str(type) || listing.subtypes.size() >= 64 || !yyjson_get_len(type) ||
					yyjson_get_len(type) > 128)
					continue;
				listing.subtypes.emplace_back(yyjson_get_str(type), yyjson_get_len(type));
			}
			if (!items->emplace(slug, std::move(listing)).second) return fail(Errc::decode, "duplicate listing");
		}
		if (items->empty()) return fail(Errc::decode, "empty market catalog");
		return items;
	}

	Result<RelicCatalog> index_relics(std::string const& variants, Listings const& items)
	{
		auto catalog = parse(variants);
		auto* rows = yyjson_doc_get_root(catalog.get());
		if (!yyjson_arr_size(rows) || yyjson_arr_size(rows) > 16384) return fail(Errc::decode, "invalid relic catalog");
		auto table = std::make_shared<RelicTable>();
		Names names(items);
		unsigned missing = 0;
		auto it = yyjson_arr_iter_with(rows);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			auto path = text(row, "uniqueName"), name = text(row, "name");
			auto first = name.find(' '), last = name.rfind(' ');
			if (path.empty() || name.size() > 128 || first == last || last <= first + 1) continue;
			auto tier = era(name, path);
			auto grade = name.substr(last + 1);
			auto rank = std::ranges::find(grades, grade);
			if (tier.empty() || rank == grades.end()) continue;
			Variant relic;
			relic.name = name;
			relic.era = tier;
			relic.family = name.starts_with("Vanguard ") ? "vanguard" : tier;
			relic.grade = grade;
			relic.image = text(row, "imageName");
			relic.vaulted = yyjson_get_bool(yyjson_obj_get(row, "vaulted"));
			relic.rewards = names.rewards(row, false);
			if (relic.rewards.empty()) ++missing;
			auto [entry, unique] = table->variants.try_emplace(std::string(path), std::move(relic));
			if (!unique) return fail(Errc::decode, "duplicate relic identity");
			auto& group = table->families[entry->second.group()];
			if (group.size() >= 8) return fail(Errc::decode, "too many relic variants");
			// Distinct inventory paths can have the same name and grade (Lith G12).
			auto slot = std::ranges::find_if(group,
				[&](auto const& key)
				{
					auto const& prior = table->variants.at(key);
					auto other = std::ranges::find(grades, prior.grade);
					return other > rank || (other == rank && key > path);
				});
			group.insert(slot, entry->first);
		}
		if (table->variants.empty() || table->families.size() > 2048) return fail(Errc::decode, "invalid relic index");
		return RelicCatalog{table, missing, missing, missing, {0, content_revision(variants)}};
	}

	RelicCatalog repair(
		RelicCatalog const& primary, Listings const& items, std::string const& latest, std::string const& prior)
	{
		if (!primary.missing || (latest.empty() && prior.empty())) return primary;
		Names names(items);
		auto table = std::make_shared<RelicTable>(*primary.entries);
		auto after = fill_missing(*table, names, latest, primary.missing);
		auto remaining = fill_missing(*table, names, prior, after);
		auto sources = primary.sources;
		if (after < primary.missing) sources.drops = content_revision(latest);
		if (remaining < after)
		{
			if (sources.drops) sources.prior = content_revision(prior);
			else sources.drops = content_revision(prior);
		}
		return {table, primary.missing, after, remaining, sources};
	}
} // namespace retinue::service
