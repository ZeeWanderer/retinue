module;

#include <map>
#include <string>
#include <vector>
#include <yyjson.h>

export module retinue.warframe.reports;
export import retinue.document;
import retinue.warframe.player;

export namespace retinue::warframe::reports
{
	using namespace player;

	void describe_executable(
		json::Document& out, yyjson_mut_val* file, session::Loaded const& image, session::FileIdentity const& info)
	{
		yyjson_mut_obj_add_strcpy(out.doc, file, "path", image.path.c_str());
		yyjson_mut_obj_add_uint(out.doc, file, "size", info.size);
		if (info.modified_ms) yyjson_mut_obj_add_uint(out.doc, file, "modified_unix_ms", *info.modified_ms);
		yyjson_mut_obj_add_strcpy(out.doc, file, "sha256", info.sha256.c_str());
	}

	void pools(json::Object out, session::Loaded const& game, session::FileIdentity const& id, Pools const& data)
	{
		out.number("schema", 2);
		describe_executable(out.out, out.object("executable").node, game, id);
		auto a = out.object("archimedea");
		auto catalog = a.object("catalog");
		auto list = [](json::Object dest, char const* key, Pools::Items const& names)
		{
			auto items = dest.array(key);
			for (auto& path : names) yyjson_mut_arr_add_strcpy(dest.doc(), items, path.c_str());
		};
		list(catalog, "suits", data.suits);
		list(catalog, "primaries", data.primaries);
		list(catalog, "secondaries", data.secondaries);
		list(catalog, "melees", data.melees);
		list(a, "owned_suit_items", data.owned_suits);
		list(a, "owned_weapon_items", data.owned_weapons);
		auto aliases = [&](char const* key, std::vector<Alias> const& names)
		{
			auto items = a.array(key);
			for (auto& link : names)
			{
				auto entry = a.add(items);
				entry.text("source", link.source);
				entry.text("canonical", link.canonical);
			}
		};
		aliases("suit_aliases", data.suit_aliases);
		aliases("weapon_aliases", data.weapon_aliases);
	}

	void inventory_report(json::Object out, Inventory const& data, bool summary)
	{
		out.text("sync", data.sync);
		if (summary)
		{
			auto count = out.object("collections");
			count.number("MiscItems", data.items.size());
			count.number("Recipes", data.recipes.size());
			count.number("PendingRecipes", data.pending.size());
			return;
		}
		auto group = out.object("fields");
		auto stacks = [&](char const* key, Inventory::Stacks const& items)
		{
			auto list = group.array(key);
			for (auto& [name, qty] : items)
			{
				auto entry = group.add(list);
				entry.text("ItemType", name);
				entry.number("ItemCount", qty);
			}
		};
		stacks("MiscItems", data.items);
		stacks("Recipes", data.recipes);
		auto jobs = group.array("PendingRecipes");
		for (auto& [id, job] : data.pending)
		{
			auto item = group.add(jobs);
			item.object("ItemId").text("$oid", id);
			item.text("ItemType", job.recipe);
			item.object("CompletionDate").object("$date").text("$numberLong", std::to_string(job.completion_ms));
			if (!job.target.empty()) item.text("TargetItemId", job.target);
			if (!job.fingerprint.empty()) item.text("TargetFingerprint", job.fingerprint);
			if (!job.ingredient.empty()) item.text("IngredientId", job.ingredient);
		}
	}
} // namespace retinue::warframe::reports
