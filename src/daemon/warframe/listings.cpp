module;
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.market;
import retinue.compute;
import retinue.daemon.query;
import retinue.daemon.documents_p;
import retinue.document;

namespace retinue::service
{
	namespace
	{
		void quantities(MarketItems::Entry& row, Listing const& item, Stock const& stock)
		{
			auto& path = item.path;
			if (path.empty() || item.set || !item.subtypes.empty() || item.limits.charges || item.limits.amber_stars ||
				item.limits.cyan_stars)
				return;
			if (!item.limits.rank)
			{
				if (auto it = stock.counts.find(path); it != stock.counts.end()) row.owned = it->second;
				return;
			}
			// Unranked evidence cannot prove that a particular rank is absent.
			if (!stock.upgrades) return;
			auto& rows = stock.upgrades->rows;
			if (rows.contains(Stock::Upgrades::key(path, {}))) return;
			for (unsigned rank = 0; rank <= *item.limits.rank; ++rank)
			{
				auto it = rows.find(Stock::Upgrades::key(path, rank));
				if (it == rows.end()) continue;
				if (row.by_rank.empty()) row.by_rank.resize(*item.limits.rank + 1);
				row.by_rank[rank] = it->second.owned;
			}
		}
	} // namespace

	MarketItems describe_listings(ReadMarketItems const& read, Cursor mark, Listings const& items, Stock const* stock)
	{
		std::map<std::string_view, Listings::value_type const*> matches;
		for (auto& id : read.item_ids) matches.emplace(id, nullptr);
		for (auto& entry : items)
		{
			auto it = matches.find(entry.second.id);
			if (it == matches.end()) continue;
			// An ambiguous provider ID is never an editable identity.
			if (it->second) matches.erase(it);
			else it->second = &entry;
		}
		std::map<std::string_view, unsigned> paths;
		if (stock)
		{
			for (auto& [_, row] : matches)
				if (row && !row->second.path.empty()) paths.emplace(row->second.path, 0);
			for (auto& [_, listing] : items)
				if (auto it = paths.find(listing.path); it != paths.end()) ++it->second;
		}
		MarketItems result{mark, {}};
		for (auto& [_, row] : matches)
		{
			if (!row || row->second.name.empty()) continue;
			auto& listing = row->second;
			auto& entry = result.entries.emplace_back(row->first, listing.describe(), listing.category);
			if (stock && !listing.path.empty() && paths.at(listing.path) == 1) quantities(entry, listing, *stock);
		}
		return result;
	}

	namespace
	{
		using query::Cell;
		Cell price_field(Quote const& price, std::string_view key)
		{
			auto& summary = price.summary;
			if (key == "lowest_sell" && price.platinum) return std::uint64_t(*price.platinum);
			if (key == "highest_buy" && summary.bid) return std::uint64_t(*summary.bid);
			if (key == "quoted_at") return summary.quoted_at;
			if (key == "sell_orders") return std::uint64_t(summary.sellers);
			if (key == "buy_orders") return std::uint64_t(summary.buyers);
			return {};
		}

		struct MarketDocuments
		{
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc{nullptr, yyjson_doc_free};
			std::vector<yyjson_val*> rows;
			query::Documents documents;
			std::map<std::pair<unsigned, bool>, std::string> fragments;

			bool load(std::string const& raw)
			{
				doc.reset(yyjson_read(raw.data(), raw.size(), 0));
				auto* entries = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "data");
				rows.reserve(yyjson_arr_size(entries));
				auto it = yyjson_arr_iter_with(entries);
				while (auto* entry = yyjson_arr_iter_next(&it)) rows.push_back(entry);
				return !rows.empty();
			}

			Cell value(unsigned ordinal, std::string_view key, Quote const* price)
			{
				bool whole = key == "data";
				if (key.starts_with("data.quote.")) return price ? price_field(*price, key.substr(11)) : Cell{};
				if (key == "data.quote" && !price) return {};
				if (ordinal >= rows.size()) return {};
				if (!price || (!whole && key != "data.quote")) return documents.value(rows[ordinal], key);

				// Borrow ordinary paths. Only a whole object needs the catalog and the price merged.
				auto [it, fresh] = fragments.try_emplace(std::pair{ordinal, whole});
				if (fresh)
				{
					json::Document data;
					if (whole)
					{
						data.root = yyjson_val_mut_copy(data.doc, rows[ordinal]);
						yyjson_mut_obj_remove_key(data.root, "quote");
					}
					json::Object out(data, data.root);
					auto quote = whole ? out.object("quote") : out;
					for (auto field : {"lowest_sell", "highest_buy", "quoted_at", "sell_orders", "buy_orders"})
					{
						auto number = price_field(*price, field);
						if (auto* n = std::get_if<std::uint64_t>(&number)) quote.number(field, *n);
						else yyjson_mut_obj_add_null(data.doc, quote.node, field);
					}
					auto bytes = data.encode();
					if (!bytes) return {};
					it->second = std::move(*bytes);
				}
				return query::Fragment{it->second};
			}
		};

		Answer catalog_page(compute::Team& team, ReadDataset op, Cursor mark, MarketSource const& source)
		{
			if (op.order.empty()) op.order = "name";
			query::Scan scan(op, mark);
			if (auto fault = scan.fault()) return std::unexpected(*fault);
			MarketDocuments raw;
			auto fields = scan.columns();
			for (unsigned i = 0; i < fields.size(); ++i)
			{
				auto key = fields[i].name;
				if (!key.starts_with("data") || key.starts_with("data.quote.") ||
					(!scan.needed(i, false) && !scan.needed(i, true)))
					continue;
				if (!source.raw || !raw.load(*source.raw)) return std::unexpected(Fault::provider);
				break;
			}
			return query::read_fields(team, op, scan, *source.items,
				[&](auto& item, query::Field const& column) -> Cell
				{
					auto& row = item.second;
					auto key = column.name;
					if (key == "slug") return item.first;
					if (key == "name") return row.name.empty() ? item.first : row.name;
					if (key == "item") return row.path;
					if (key == "image") return row.image;
					if (key == "ducats") return row.has_ducats ? Cell{std::uint64_t(row.ducats)} : Cell{};
					if (key == "set") return row.set;
					if (key == "id") return row.id.empty() ? item.first : row.id;
					if (key == "type") return std::string_view("market_item");
					if (key == "tags" || key == "tag") return row.tags.empty() ? Cell{} : Cell{query::Texts{row.tags}};
					auto found = source.quotes->find(item.first);
					auto* price = found == source.quotes->end() ? nullptr : &found->second;
					if (key.starts_with("data")) return raw.value(row.ordinal, key, price);
					return price ? price_field(*price, key) : Cell{};
				});
		}
	} // namespace

	Answer query_market(
		compute::Team& team, ReadDataset const& op, Cursor mark, MarketSource const& source, RelicIndex const& relics)
	{
		using query::Cell;
		if (op.dataset == "market")
		{
			auto answer = catalog_page(team, op, mark, source);
			if (answer && source.stale_observed_ms)
				if (auto* page = std::get_if<DatasetPage>(&*answer)) page->stale_observed_ms = source.stale_observed_ms;
			return answer;
		}
		if (op.dataset == "relics")
			return query::read(team, op, mark, relics->variants,
				[](auto& item)
				{
					auto& row = item.second;
					return std::array<Cell, 8>{item.first, row.name, row.era, row.vaulted,
						std::uint64_t(row.rewards.size()), row.family, row.grade, row.image};
				});
		if (op.dataset != "rewards") return std::unexpected(Fault::invalid);
		struct Edge
		{
			Variant const* relic;
			Reward const* reward;
		};
		std::vector<Edge> edges;
		for (auto& [_, relic] : relics->variants)
			for (auto& reward : relic.rewards) edges.emplace_back(&relic, &reward);
		return query::read(team, op, mark, edges,
			[](Edge const& edge)
			{
				auto& reward = *edge.reward;
				return std::array<Cell, 9>{edge.relic->name, edge.relic->era,
					reward.slug.empty() ? Cell{} : Cell{std::string_view(reward.slug)}, reward.chance,
					std::uint64_t(reward.ducats), reward.forma, reward.name, reward.item, reward.rarity};
			});
	}
} // namespace retinue::service
