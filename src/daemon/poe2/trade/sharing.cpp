module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service;
import retinue.operations;
import retinue.document;
import :json_p;

namespace retinue::service::trade
{
	Collection const* Intent::collection() const
	{
		if (auto* q = std::get_if<Export>(&input.operation)) return &q->tree;
		return std::holds_alternative<Import>(input.operation) ? &decoded : nullptr;
	}

	bool valid_collection(Collection const& tree)
	{
		constexpr std::array<std::string_view, 16> colors{"bright-red", "hot-pink", "vivid-purple", "lavender",
			"forest-green", "bright-green", "mint-green", "pale-green", "cyan", "royal-blue", "primary-blue",
			"sky-blue", "lemon-yellow", "deep-orange", "lime-yellow", "peach"};
		if (tree.empty() || tree.size() > 256) return false;
		std::array<unsigned, 256> depths{};
		unsigned folders{}, favorites{};
		std::optional<bool> exchange;
		for (unsigned i = 0; i < tree.size(); ++i)
		{
			auto& entry = tree[i];
			if (entry.name.empty() || entry.name.size() > 256 || (entry.parent.has_value() != (i != 0))) return false;
			if (!entry.color.empty() && std::ranges::find(colors, entry.color) == colors.end()) return false;
			if (entry.parent && (*entry.parent >= i || !depths[*entry.parent])) return false;
			if (!entry.draft)
			{
				depths[i] = entry.parent ? depths[*entry.parent] + 1 : 1;
				if (depths[i] > 64 || ++folders > 128) return false;
				continue;
			}
			auto& d = *entry.draft;
			if (++favorites > 128 || !d.copied_item.empty() || !d.conditions.empty() || d.omit_base) return false;
			bool is_exchange = !d.want.empty();
			if (exchange && *exchange != is_exchange) return false;
			exchange = is_exchange;
			if (is_exchange && (!d.base.empty() || !d.name.empty() || !d.rarity.empty() || !d.indexed.empty() ||
								   !d.currency.empty() || d.price.min || d.price.max || d.level.min || d.level.max))
				return false;
			if (!is_exchange && (d.stock.min || d.stock.max)) return false;
		}
		return true;
	}

	// Parent indexes have already been checked. Build provider-shaped queries in
	// one document without issuing them or serializing any account or folder IDs.
	void convert(Reply& reply, Collection const& tree, bool preview, Book const& book)
	{
		json::Document doc;
		json::Object root{doc, doc.root};
		root.text("game", "poe2");
		root.text("type", tree.front().draft ? "favorite" : "folder");
		bool exchange = false;
		struct Folder
		{
			yyjson_mut_val* children;
			yyjson_mut_val* favorites;
		};
		std::vector<Folder> folders(tree.size());
		for (unsigned i = 0; i < tree.size(); ++i)
		{
			auto& row = tree[i];
			auto* parent = row.parent ? &folders[*row.parent] : nullptr;
			auto entry = parent ? root.add(row.draft ? parent->favorites : parent->children) : root.object("entry");
			entry.text("name", row.name);
			if (!row.color.empty()) entry.text("color", row.color);
			if (row.draft)
			{
				exchange = !row.draft->want.empty();
				if (!shared_query(entry.object("request"), *row.draft, book))
				{
					reply.status = "invalid_filters";
					return;
				}
			}
			else folders[i] = {entry.array("children"), entry.array("favorites")};
		}
		if (preview)
		{
			reply.preview = tree;
			return;
		}
		root.text("kind", exchange ? "exchange" : "search");
		auto body = doc.encode();
		if (body) reply.share_code = encode_share(*body);
		if (reply.share_code.empty()) reply.status = "share_too_large";
	}
} // namespace retinue::service::trade
