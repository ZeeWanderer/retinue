module;
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.reference;
import :rows_p;
import retinue.operations;
import retinue.compute;
import retinue.daemon.products;
import retinue.daemon.query;
import retinue.daemon.warframe.catalog;

namespace retinue::service::reference
{
	namespace
	{
		std::optional<double> number(yyjson_val* row, char const* key)
		{
			auto* field = yyjson_obj_get(row, key);
			if (!yyjson_is_num(field) || !std::isfinite(yyjson_get_num(field))) return {};
			return yyjson_get_num(field);
		}

		bool add_drops(EnemyIndex& index, yyjson_val* list)
		{
			if (!list || yyjson_is_null(list)) return true;
			if (!yyjson_is_arr(list) || yyjson_arr_size(list) > 4096) return false;
			auto it = yyjson_arr_iter_with(list);
			std::set<std::tuple<std::string, std::string, std::string, double>> unique;
			while (auto* row = yyjson_arr_iter_next(&it))
			{
				if (!yyjson_is_obj(row)) return false;
				auto* value = yyjson_obj_get(row, "chance");
				if (!value || yyjson_is_null(value)) continue;
				auto chance = number(row, "chance");
				auto item = text(row, "location");
				if (!chance || *chance < 0 || *chance > 1 || item.empty()) return false;
				auto rarity = text(row, "rarity"), table = text(row, "type");
				if (!unique.emplace(item, rarity, table, *chance).second) continue;
				if (index.drops.size() >= 500000) return false;
				index.drops.emplace_back(
					std::move(item), std::move(rarity), std::move(table), *chance, unsigned(index.enemies.size() - 1));
			}
			index.enemies.back().drops = unique.size();
			return true;
		}
	} // namespace

	Result<EnemyPin> decode(compute::Team& team, VerifiedFile const& file)
	{
		return decode_enemies(team, *file.bytes, file.version);
	}

	Result<EnemyPin> decode_enemies(
		compute::Team& team, std::string const& bytes, std::optional<std::string_view> release)
	{
		auto data = parse(bytes);
		if (!data) return fail(Errc::decode, "invalid enemy JSON");
		auto* rows = yyjson_doc_get_root(data.get());
		auto index = std::make_shared<EnemyIndex>();
		if (release) index->version = *release;
		else if (yyjson_is_obj(rows))
		{
			index->version = text(rows, "version");
			rows = yyjson_obj_get(rows, "entries");
		}
		auto size = yyjson_arr_size(rows);
		if (!size || size > 65536) return fail(Errc::decode, "invalid enemy catalog");
		index->revision = content_revision(bytes);
		if (release) index->revision = content_revision(index->version + "/" + std::to_string(index->revision));
		index->enemies.reserve(size);
		std::set<std::string_view> ids;
		auto it = yyjson_arr_iter_with(rows);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			if (team.cancelled()) return fail(Errc::cancelled, "enemy load cancelled");
			auto& enemy = index->enemies.emplace_back();
			enemy.id = text(row, "uniqueName");
			enemy.name = text(row, "name");
			if (enemy.id.empty() || enemy.name.empty() || !ids.insert(enemy.id).second)
				return fail(Errc::decode, "invalid enemy identity");
			enemy.faction = text(row, "faction");
			if (enemy.faction.empty()) enemy.faction = text(row, "type");
			enemy.health = number(row, "health");
			enemy.shield = number(row, "shield");
			enemy.armor = number(row, "armor");
			enemy.description = text(row, "description");
			auto kinds = yyjson_arr_iter_with(yyjson_obj_get(row, "resistances"));
			std::set<std::string> seen;
			while (auto* kind = yyjson_arr_iter_next(&kinds))
			{
				auto value = text(kind, "type");
				if (value.empty() || !seen.insert(value).second) continue;
				if (!enemy.resistances.empty()) enemy.resistances += ", ";
				enemy.resistances += value;
				if (enemy.resistances.size() > 4096) return fail(Errc::decode, "oversized enemy resistances");
			}
			if (!add_drops(*index, yyjson_obj_get(row, "drops"))) return fail(Errc::decode, "invalid enemy drops");
		}
		return index;
	}

	Answer page(compute::Team& team, ReadDataset const& op, std::uint64_t epoch, EnemyIndex const& index)
	{
		using query::Cell;
		Cursor cursor{epoch, index.revision};
		auto version = index.version.empty() ? Cell{} : Cell(index.version);
		if (op.dataset == "drops")
			return query::read(team, op, cursor, index.drops,
				[&index, version](Drop const& row)
				{
					auto& enemy = index.enemies[row.enemy];
					return std::array<Cell, 7>{
						row.item, enemy.name, row.chance, row.rarity, row.table, enemy.id, version};
				});
		return query::read(team, op, cursor, index.enemies,
			[version](Enemy const& row)
			{
				auto cell = [](auto n)
				{
					return n ? Cell(*n) : Cell{};
				};
				return std::array<Cell, 10>{row.id, row.name, row.faction, cell(row.health), cell(row.shield),
					cell(row.armor), row.resistances, row.drops, row.description, version};
			});
	}
} // namespace retinue::service::reference
