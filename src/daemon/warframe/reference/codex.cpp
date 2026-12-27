module;
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <map>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.reference;
import :rows_p;
import retinue.operations;
import retinue.compute;
import retinue.daemon.http;
import retinue.daemon.products;
import retinue.daemon.query;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.projections;

namespace retinue::service::reference
{
	namespace
	{
		// Only store fields present in this partition. The public schema owns
		// the column indexes and types, including absent-vs-zero semantics.
		struct Projection
		{
			unsigned column;
			query::Kind kind;
			char const* key;
		};

		constexpr struct
		{
			std::string_view name;
			char const* key;
		} mapping[]{{"total_damage", "totalDamage"}, {"critical_chance", "criticalChance"},
			{"critical_multiplier", "criticalMultiplier"}, {"proc_chance", "procChance"}, {"armor", "armor"},
			{"health", "health"}, {"shield", "shield"}, {"sprint_speed", "sprintSpeed"}, {"power", "power"},
			{"stamina", "stamina"}, {"fire_rate", "fireRate"}, {"magazine_size", "magazineSize"},
			{"reload_time", "reloadTime"}, {"accuracy", "accuracy"}, {"damage_per_shot", "damagePerShot"},
			{"build_time", "buildTime"}, {"build_price", "buildPrice"}, {"skip_build_time_price", "skipBuildTimePrice"},
			{"result_count", "num"}, {"trigger", "trigger"}, {"noise", "noise"}, {"result_type", "resultType"},
			{"consume_on_use", "consumeOnUse"}, {"abilities", "abilities"}, {"ingredients_count", "ingredients"},
			{"secret_ingredients_count", "secretIngredients"}, {"product_category", "productCategory"}};

		std::vector<Projection> properties()
		{
			auto columns = query::dataset("items")->fields;
			std::vector<Projection> slots;
			for (auto [name, key] : mapping)
			{
				auto* field = query::dataset("items")->field(name);
				if (field) slots.emplace_back(unsigned(field - columns.data()), field->type, key);
			}
			return slots;
		}

		void attributes(Entry& record, yyjson_val* row, std::vector<Projection> const& slots)
		{
			for (auto& [i, kind, key] : slots)
			{
				auto* value = yyjson_obj_get(row, key);
				if (!value) continue;
				if (std::string_view(key) == "abilities")
				{
					if (!yyjson_is_arr(value)) continue;
					std::string names;
					std::uint64_t count = 0;
					auto it = yyjson_arr_iter_with(value);
					while (auto* entry = yyjson_arr_iter_next(&it))
					{
						auto name = text(entry, "name");
						if (name.empty()) continue;
						if (!names.empty()) names += ", ";
						names += name;
						++count;
					}
					auto& table = *query::dataset("items");
					if (auto* field = table.field("abilities_count"))
						record.attributes.emplace_back(unsigned(field - table.fields.data()), count);
					record.attributes.emplace_back(i, std::move(names));
				}
				else if (kind == query::Kind::number && yyjson_is_num(value))
					record.attributes.emplace_back(i, yyjson_get_num(value));
				else if (kind == query::Kind::count && yyjson_is_arr(value))
					record.attributes.emplace_back(i, std::uint64_t(yyjson_arr_size(value)));
				else if (kind == query::Kind::text && yyjson_is_str(value))
					record.attributes.emplace_back(i, text(row, key));
				else if (std::string_view(key) == "consumeOnUse" && yyjson_is_bool(value))
					record.attributes.emplace_back(i, std::string(yyjson_get_bool(value) ? "true" : "false"));
			}
		}
	} // namespace

	std::vector<ExportFile> default_files(bool items)
	{
		using enum ExportFile;
		if (items) return {recipes, weapons, frames, resources, gear, keys, relics, sorties};
		return {weapons, frames, resources, gear, keys, relics, customs, flavour, regions, sentinels, drones};
	}

	std::vector<ExportFile> selection(LocalCatalog const& local, bool items)
	{
		if (!items || local.files.empty()) return default_files(items);
		// File selection names manifest entries. Never pass user paths to openat or HTTP.
		std::vector<ExportFile> chosen;
		for (auto& name : local.files)
		{
			unsigned i = 0;
			while (i < unsigned(ExportFile::count) && export_spec(ExportFile(i)).filename != name) ++i;
			if (i == unsigned(ExportFile::count)) return {};
			if (!std::ranges::contains(chosen, ExportFile(i))) chosen.push_back(ExportFile(i));
		}
		return chosen;
	}

	Result<Partition> decode_part(compute::Team& team, std::string_view key, std::string_view filename,
		std::string const& bytes, bool items, bool managed)
	{
		auto data = parse(bytes);
		if (!data) return fail(Errc::decode, "invalid Codex JSON");
		auto* rows = yyjson_obj_getn(yyjson_doc_get_root(data.get()), key.data(), key.size());
		auto count = yyjson_arr_size(rows);
		if (!count || count > 65536) return fail(Errc::decode, "invalid Codex export");
		auto part = std::make_shared<Part>();
		bool extra = !items && (key == "Manifest" || key == "ExportSortieRewards" || key == "ExportFusionBundles");
		part->key = key;
		part->filename = filename;
		part->revision = content_revision(bytes);
		if (!extra) part->entries.reserve(count);
		static const auto slots = properties();
		if (slots.size() != std::size(mapping) || query::dataset("items")->fields.size() != 9 + slots.size())
			return fail(Errc::invalid, "inconsistent export projection");
		auto it = yyjson_arr_iter_with(rows);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			if (team.cancelled()) return fail(Errc::cancelled, "Codex load cancelled");
			if (!yyjson_is_obj(row)) return fail(Errc::decode, "invalid export row");
			auto id = text(row, key == "ExportSortieRewards" ? "rewardName" : "uniqueName");
			if ((managed || !items) && id.empty()) return fail(Errc::decode, "missing export identity");
			if (extra)
			{
				if (key == "Manifest" && text(row, "textureLocation").empty())
					return fail(Errc::decode, "missing image location");
				continue;
			}
			auto name = text(row, "displayName");
			if (name.empty()) name = text(row, "name");
			if (name.empty()) name = text(row, "locName");
			if (name.empty()) name = text(row, "ItemName");
			if (!items && name.empty()) continue;
			auto category = text(row, "productCategory");
			if (category.empty()) category = key.starts_with("Export") ? key.substr(6) : key;
			auto& record = part->entries.emplace_back();
			record.id = std::move(id);
			record.name = std::move(name);
			record.category = std::move(category);
			record.files = {&part->filename, 1};
			record.description = text(row, "description");
			attributes(record, row, slots);
			record.secret = yyjson_get_bool(yyjson_obj_get(row, "codexSecret"));
			record.excluded = yyjson_get_bool(yyjson_obj_get(row, "excludeFromCodex"));
			if (auto* level = yyjson_obj_get(row, "masteryReq"); yyjson_is_uint(level))
				record.mastery = yyjson_get_uint(level);
		}
		if (!extra && part->entries.empty()) return fail(Errc::decode, "empty Codex export");
		return part;
	}

	Result<Codex> merge(compute::Team& team, compute::Reads<Partition> parts, bool items)
	{
		auto result = std::make_shared<Catalog>();
		std::string revisions = items ? "items/" : "codex/";
		std::map<std::string_view, std::size_t> seen;
		// Use manifest order, not arrival order. The same definition may
		// occur in several files, including both weapons and sentinels.
		for (std::size_t i = 0; i < parts.size(); ++i)
		{
			auto& part = parts[i];
			result->parts.push_back(part);
			revisions += part->key;
			revisions += ":" + std::to_string(part->revision) + "/";
			for (auto& entry : part->entries)
			{
				if (team.cancelled()) return fail(Errc::cancelled, "Codex merge cancelled");
				if (items)
				{
					result->all.push_back(&entry);
					continue;
				}
				auto [slot, inserted] = seen.try_emplace(entry.id, result->all.size());
				if (inserted)
				{
					result->all.push_back(&entry);
					continue;
				}
				// Most entries borrow a single immutable partition. Only duplicates
				// need owned storage for the merged fields and source names.
				auto index = slot->second;
				auto& canonical = result->all[index];
				auto [it, first] = result->combined.try_emplace(index);
				auto& [row, files] = it->second;
				if (first)
				{
					row = *canonical;
					files.push_back(row.files.front());
					canonical = &row;
				}
				if (!std::ranges::contains(files, part->filename)) files.push_back(part->filename);
				row.files = files;
				if (row.description.empty()) row.description = entry.description;
				if (!row.mastery) row.mastery = entry.mastery;
				for (auto& field : entry.attributes)
					if (!std::ranges::contains(row.attributes, field.column, &Entry::Attribute::column))
						row.attributes.push_back(field);
			}
		}
		if (!items)
			for (auto* row : result->all)
				if (!row->excluded) result->visible.push_back(row);
		result->revision = content_revision(revisions);
		return result;
	}

	namespace
	{
		Result<Partition> read_part(compute::Team& team, ExportDocument const& file, bool items)
		{
			if (file.response.status != 200) return fail(Errc::io, "public export unavailable");
			if (file.key == "ExportRecipes" && !file.path.empty())
			{
				// A newly cached recipe partition also feeds the typed Foundry catalog.
				auto recipes = parse_catalog(file.response.body(), team);
				if (!recipes) return std::unexpected(recipes.error());
			}
			return decode_part(team, file.key, std::string_view(file.name).substr(0, file.name.find('!')),
				file.response.body(), items, true);
		}

		std::vector<ExportDocument> pending_files(compute::Team&, compute::Reads<ExportDocument> files)
		{
			std::vector<ExportDocument> pending;
			for (std::size_t i = 0; i < files.size(); ++i)
				if (!files[i].path.empty()) pending.push_back(files[i]);
			return pending;
		}

		bool persist(std::stop_token stop, std::vector<ExportDocument> const& files)
		{
			for (auto& file : files)
				if (stop.stop_requested() || !file.persist()) return false;
			return true;
		}
	} // namespace

	compute::Product<Codex> catalog(
		compute::Graph& graph, PublicExports& exports, bool items, LocalCatalog const* requested)
	{
		auto files = requested ? selection(*requested, items) : default_files(items);
		if (files.empty())
			return graph.produce(
				[](compute::Team&) -> Result<Codex> { return fail(Errc::invalid, "unknown export filename"); });
		auto documents = exports.documents(graph, files);
		std::vector<compute::Product<Partition>> decoded;
		for (auto raw : documents)
			decoded.push_back(graph.produce([items](compute::Team& team, ExportDocument const& file)
				{ return read_part(team, file, items); }, raw));

		auto ready = graph.gather<Partition>(decoded,
			[items](compute::Team& team, compute::Reads<Partition> parts) { return merge(team, parts, items); });
		// A normal read can use a validated in-memory result even when the cache
		// is unwritable. Never publish files from a partially decoded selection.
		return graph.blocking(
			[](std::stop_token stop, Codex const& result, std::vector<ExportDocument> const& pending)
			{
				persist(stop, pending);
				return result;
			},
			ready, graph.gather<ExportDocument>(documents, pending_files));
	}

	Answer page(compute::Team& team, ReadDataset const& op, std::uint64_t epoch, Catalog const& catalog)
	{
		using query::Cell;
		auto hidden = op.local && op.local->include_excluded;
		auto& rows = op.dataset == "codex" && !hidden ? catalog.visible : catalog.all;
		auto revision = hidden ? content_revision("all/" + std::to_string(catalog.revision)) : catalog.revision;
		return query::read(team, op, {epoch, revision}, rows,
			[](Entry const* r)
			{
				// Fixed base fields, mapped attributes, and the derived ability count.
				std::array<Cell, 8 + std::size(mapping) + 1> cells{};
				cells[0] = r->id;
				if (!r->name.empty()) cells[1] = r->name;
				cells[2] = r->category;
				cells[3] = query::Texts{r->files};
				cells[4] = r->secret;
				cells[5] = r->excluded;
				if (r->mastery) cells[6] = *r->mastery;
				cells[7] = r->description;
				for (auto& [column, attr] : r->attributes)
					cells[column] = std::visit([](auto const& value) -> Cell { return value; }, attr);
				return cells;
			});
	}
} // namespace retinue::service::reference

namespace retinue::service
{
	compute::Product<bool> cache_exports(
		compute::Graph& graph, PublicExports& exports, compute::Product<ExportIndex> index, KnowledgeSource source)
	{
		std::vector<compute::Product<ExportDocument>> files;
		for (auto raw : exports.documents(graph, index, source))
		{
			files.push_back(graph.produce(
				[](compute::Team& team, ExportDocument const& doc) -> Result<ExportDocument>
				{
					if (doc.key == "ExportUpgrades")
					{
						if (doc.response.status != 200) return fail(Errc::io, "upgrades unavailable");
						auto mods = decode_upgrades(team, doc.response.body());
						if (!mods) return std::unexpected(mods.error());
					}
					else
					{
						auto part = reference::read_part(team, doc, false);
						if (!part) return std::unexpected(part.error());
					}
					return doc;
				},
				raw));
		}
		return graph.blocking(
			[](std::stop_token stop, std::vector<ExportDocument> const& pending) -> Result<bool>
			{
				if (!reference::persist(stop, pending)) return fail(Errc::io, "cannot save public export");
				return true;
			},
			graph.gather<ExportDocument>(files, reference::pending_files));
	}
} // namespace retinue::service
