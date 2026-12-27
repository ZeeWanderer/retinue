module;
#include <algorithm>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.projections;
import retinue.compute;
import retinue.daemon.reads;
import retinue.daemon.products;

namespace retinue::service
{
	namespace
	{
		std::string_view name(yyjson_val* row, char const* key)
		{
			auto* text = yyjson_obj_get(row, key);
			if (!yyjson_is_str(text) || yyjson_get_len(text) > 1024) return {};
			auto value = std::string_view(yyjson_get_str(text), yyjson_get_len(text));
			return value.contains('\0') ? std::string_view{} : value;
		}

		RecipeTable::Details details(yyjson_val* row, yyjson_val* ingredients)
		{
			auto number = [row](char const* key) -> std::optional<double>
			{
				auto* value = yyjson_obj_get(row, key);
				if (yyjson_is_num(value)) return yyjson_get_num(value);
				return {};
			};
			RecipeTable::Details result;
			result.build_time = number("buildTime");
			result.build_price = number("buildPrice");
			result.skip_build_time_price = number("skipBuildTimePrice");
			result.result_count = number("num");
			auto* consume = yyjson_obj_get(row, "consumeOnUse");
			if (yyjson_is_bool(consume)) result.consume_on_use = yyjson_get_bool(consume) ? "true" : "false";
			else if (yyjson_is_str(consume)) result.consume_on_use = name(row, "consumeOnUse");
			result.ingredients_count = yyjson_arr_size(ingredients);
			if (auto* secret = yyjson_obj_get(row, "secretIngredients"); yyjson_is_arr(secret))
				result.secret_ingredients_count = yyjson_arr_size(secret);
			return result;
		}
	} // namespace

	std::uint64_t Stock::ingredient_count(std::string_view id) const
	{
		// Recipes can consume equipment (including several copies of one weapon).
		// Instance rows describe the same copies, not another source of units.
		auto it = counts.find(id);
		auto stacked = it == counts.end() ? 0 : it->second;
		if (!equipment) return stacked;
		auto gear = equipment->find(id);
		if (gear == equipment->end()) return stacked;
		auto room = std::numeric_limits<std::uint64_t>::max() - stacked;
		return stacked + std::min<std::uint64_t>(room, gear->second.owned);
	}

	// Ingredient coverage is not a claim of craftability. Unlocks and other
	// restrictions do not follow from the public material counts.
	Result<Catalog> parse_catalog(std::string const& bytes, compute::Team& team)
	{
		auto doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
			yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
		auto* recipes = doc ? yyjson_obj_get(yyjson_doc_get_root(doc.get()), "ExportRecipes") : nullptr;
		auto size = yyjson_arr_size(recipes);
		if (!size || size > 32768) return fail(Errc::decode, "recipe catalog");
		auto catalog = std::make_shared<RecipeTable>();
		catalog->revision = content_revision(bytes);
		catalog->items.reserve(size);
		catalog->details.reserve(size);
		std::map<std::string_view, std::uint32_t> materials;
		std::set<std::string_view> ids;
		size_t index, count;
		yyjson_val* row;
		yyjson_arr_foreach(recipes, index, count, row)
		{
			if (team.cancelled()) return fail(Errc::cancelled, "catalog cancelled");
			auto id = name(row, "uniqueName"), result = name(row, "resultType");
			auto* ingredients = yyjson_obj_get(row, "ingredients");
			if (id.empty() || result.empty() || !ids.insert(id).second || !yyjson_is_arr(ingredients) ||
				yyjson_arr_size(ingredients) > 128)
				return fail(Errc::decode, "recipe");
			auto& recipe = catalog->items.emplace_back(std::string(id), std::string(result));
			catalog->details.push_back(details(row, ingredients));
			size_t part, total;
			yyjson_val* ingredient;
			yyjson_arr_foreach(ingredients, part, total, ingredient)
			{
				auto item = name(ingredient, "ItemType");
				auto* quantity = yyjson_obj_get(ingredient, "ItemCount");
				auto amount = yyjson_get_uint(quantity);
				if (item.empty() || !yyjson_is_uint(quantity) || !amount ||
					amount > std::numeric_limits<std::uint32_t>::max())
					return fail(Errc::decode, "recipe ingredient");
				auto [it, inserted] = materials.try_emplace(item, materials.size());
				if (inserted) catalog->materials.emplace_back(item);
				auto prior = std::ranges::find(recipe.parts, it->second, &Recipes::Ingredient::index);
				if (prior == recipe.parts.end()) recipe.parts.push_back({it->second, std::uint32_t(amount)});
				else
				{
					if (amount + prior->required > std::numeric_limits<std::uint32_t>::max())
						return fail(Errc::decode, "ingredient quantity");
					prior->required += amount;
				}
			}
		}
		for (auto const& recipe : catalog->items)
		{
			catalog->outputs.emplace(recipe.id, recipe.result);
			if (recipe.result != recipe.id) catalog->blueprints.emplace(recipe.result, recipe.id);
		}
		for (auto const& id : catalog->materials) catalog->ingredients.insert(id);
		return catalog;
	}

	Result<Page> project(Catalog catalog, Cursor cursor, std::shared_ptr<Stock const> const& stock,
		Page const* previous, compute::Team& team)
	{
		Page out{cursor, catalog, {}, {}, {}, {}};
		Foundry full{cursor, {}, bool(stock), catalog, {}};
		bool patch = stock && previous && previous->counts && previous->catalog == catalog;
		Foundry delta{cursor, {}, true, {}, {}};
		if (stock && stock->offline) full.offline_at_ms = delta.offline_at_ms = stock->observed_at_ms;
		if (stock)
		{
			auto counts = std::make_shared<std::vector<std::uint64_t>>(catalog->materials.size());
			for (std::uint32_t i = 0; i < counts->size(); ++i)
			{
				auto n = stock->ingredient_count(catalog->materials[i]);
				(*counts)[i] = n;
				if (n) full.balances.push_back({i, n});
				if (patch && n != (*previous->counts)[i]) delta.balances.push_back({i, n});
			}
			full.covered = std::ranges::count_if(catalog->items,
				[&](auto const& recipe)
				{
					return !recipe.parts.empty() && std::ranges::all_of(recipe.parts, [&](auto part)
														{ return (*counts)[part.index] >= part.required; });
				});
			delta.covered = full.covered;
			out.counts = std::move(counts);
		}
		if (team.cancelled()) return fail(Errc::cancelled, "projection cancelled");
		out.baseline = std::make_shared<std::string const>(encode_foundry(full));
		if (out.baseline->empty()) return fail(Errc::invalid, "projection size");
		if (patch)
		{
			delta.base = out.base = previous->cursor;
			auto encoded = encode_foundry(delta);
			if (!encoded.empty() && encoded.size() < out.baseline->size())
				out.delta = std::make_shared<std::string const>(std::move(encoded));
		}
		return out;
	}
} // namespace retinue::service
