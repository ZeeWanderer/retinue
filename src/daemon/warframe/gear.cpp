module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <picosha2.h>
#include <yyjson.h>

module retinue.daemon.warframe.gear;
import retinue.daemon.reads;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.projections;
import retinue.compute;
import retinue.document;
import retinue.daemon.query;
import retinue.daemon.products;

namespace retinue::service
{
	namespace
	{
		std::string layout(GearInstance const& item, Definition const* def)
		{
			constexpr std::pair<std::string_view, std::string_view> classes[]{{"Suits", "warframe"},
				{"LongGuns", "primary"}, {"Pistols", "secondary"}, {"Melee", "melee"}, {"SpaceSuits", "archwing"},
				{"SpaceGuns", "archgun"}, {"SpaceMelee", "archmelee"}, {"MechSuits", "necramech"},
				{"SentinelWeapons", "companion_weapon"}, {"Hoverboards", "kdrive"}, {"Sentinels", "companion"},
				{"Robotics", "companion"}, {"KubrowPets", "companion"}, {"MoaPets", "companion"},
				{"OperatorAmps", "amp"}, {"DataKnives", "parazon"}};
			for (auto [key, type] : classes)
				if (item.collection == key) return std::string(type);
			if (def)
			{
				if (def->category == "Primary") return "primary";
				if (def->category == "Secondary") return "secondary";
				if (def->category == "Melee") return "melee";
			}
			return "unknown";
		}

	} // namespace

	void resolve_slots(GearDetail& out, Definition const* def)
	{
		auto& gear = out.gear;
		auto& type = out.layout;
		auto add =
			[&](std::string id, unsigned position, std::string role, std::string polarity, bool unlocked, bool planner)
		{
			if (polarity.empty()) polarity = "none";
			out.slots.emplace_back(std::move(id), position, std::move(role), std::move(polarity), unlocked, planner);
		};
		if (type == "warframe") add("aura", 8, "aura", def ? def->aura : "", true, true);
		if (type == "melee") add("stance", 8, "stance", def ? def->stance : "", true, true);
		bool gun = type == "primary" || type == "secondary";
		if (gun || type == "warframe" || type == "melee")
			add("exilus", gun ? 8 : 9, "exilus", def ? def->exilus : "", gear.features & 2, true);
		if (type == "parazon")
		{
			for (unsigned i = 0; i < 6; ++i)
			{
				auto role = i < 3 ? "requiem" : "parazon";
				add(std::format("{}-{}", role, i % 3 + 1), i, role, {}, true, false);
			}
		}
		else if (type != "amp" && type != "unknown")
		{
			unsigned count = type == "necramech" ? 12 : type == "companion" ? 10 : 8;
			for (unsigned i = 0; i < count; ++i)
			{
				auto polarity = def && i < def->polarities.size() ? def->polarities[i] : "";
				// The inventory numbers regular slots in reverse visual order.
				add(std::format("mod-{}", i + 1), count - i - 1, "mod", polarity, true, true);
			}
		}
		if (gun || type == "warframe" || type == "melee" || type == "amp" || type == "archgun")
		{
			unsigned offset = gun ? 9 : type == "archgun" ? 8 : type == "amp" ? 0 : 10;
			add("arcane-1", offset, "arcane", {}, gear.features & 32, false);
			if (type != "melee" && (!gun || (gear.features & 64)))
				add("arcane-2", offset + 1, "arcane", {}, gear.features & 64, false);
		}
		auto position = [&](unsigned i) -> GearDetail::Slot&
		{
			auto it = std::ranges::find(out.slots, i, &GearDetail::Slot::position);
			if (it != out.slots.end()) return *it;
			add(std::format("observed-{}", i + 1), i, "observed", {}, true, false);
			return out.slots.back();
		};
		for (auto& p : gear.overrides) position(p.slot).polarity = p.value;
		for (auto& config : gear.configs)
			for (auto& mod : config.upgrades) position(mod.slot).unlocked = true;
	}

	void write_topology(json::Object row, GearDetail const& detail, bool observed)
	{
		auto shape = row.object("topology");
		shape.text("layout_class", detail.layout);
		auto* regions = shape.array("regions");
		auto* polarities = observed ? row.array("effective_polarities") : nullptr;
		std::string_view last;
		yyjson_mut_val* slots = nullptr;
		for (auto& slot : detail.slots)
		{
			auto kind = std::string_view(slot.role == "mod" ? "mods" : slot.role == "arcane" ? "arcanes" : "special");
			if (last != kind)
			{
				auto region = row.add(regions);
				region.text("id", kind);
				slots = region.array("slots");
				last = kind;
			}
			auto target = row.add(slots);
			target.text("id", slot.id);
			target.text("role", slot.role);
			target.number("player_index", slot.position);
			if (observed) target.flag("unlocked", slot.unlocked);
			target.flag("planner", slot.planner);
			if (!observed) continue;
			auto polarity = row.add(polarities);
			polarity.text("slot_id", slot.id);
			polarity.number("player_index", slot.position);
			polarity.text("polarity", slot.polarity);
		}
	}

	namespace
	{
		void strings(json::Object row, char const* key, std::vector<std::string> const& values)
		{
			auto* out = row.array(key);
			for (auto& value : values) yyjson_mut_arr_add_strcpy(row.doc(), out, value.c_str());
		}

		Result<std::string> baseline(GearDetail const& detail)
		{
			json::Document doc;
			json::Object row{doc, doc.root};
			auto& item = detail.gear;
			row.text("definition_id", item.item);
			row.text("instance_id", item.id);
			row.text("class", detail.layout);
			row.number("capacity", detail.capacity);
			row.number("forma_count", item.forma);
			row.number("feature_flags", item.features);
			auto features = row.object("features");
			features.flag("double_capacity", item.features & 1);
			features.flag("utility_slot", item.features & 2);
			features.flag("arcane_slot", item.features & 32);
			features.flag("second_arcane_slot", item.features & 64);
			features.flag("incarnon_genesis", item.features & 512);
			strings(row, "shard_slots", item.shards);
			write_topology(row, detail, true);
			return doc.encode();
		}

		Result<std::string> member(GearDetail& detail, GearInstance::Config const& config, ModPin const& mods)
		{
			json::Document doc;
			json::Object row{doc, doc.root};
			row.text("kind", "player_config");
			row.text("name", config.name);
			auto saved = row.object("snapshot");
			saved.text("definition_id", detail.gear.item);
			saved.text("instance_id", detail.gear.id);
			saved.number("feature_flags", detail.gear.features);
			saved.text("skill_tree", detail.gear.evolutions);
			strings(saved, "shard_slots", detail.gear.shards);
			auto choice = saved.object("config");
			choice.number("config_index", config.index);
			choice.text("name", config.name);
			if (config.replaced_slot)
			{
				auto replacement = choice.object("ability_override");
				replacement.text("Ability", config.abilities.front());
				replacement.number("Index", *config.replaced_slot);
			}
			else strings(choice, "ability_override", config.abilities);
			std::map<unsigned, GearInstance::Upgrade const*> ordered;
			for (auto& mod : config.upgrades) ordered.emplace(mod.slot, &mod);
			std::vector<std::pair<json::Object, ModIndex::Mod const*>> enrichment;
			auto* upgrades = choice.array("upgrade_slots");
			for (auto [slot, mod] : ordered)
			{
				auto value = choice.add(upgrades);
				value.number("slot", slot);
				value.text("item_type", mod->item);
				if (!mod->instance.empty()) value.text("instance_id", mod->instance);
				if (mod->rank) value.number("rank", *mod->rank);
				if (!mods) continue;
				auto found = mods->entries.find(mod->item);
				if (found != mods->entries.end()) enrichment.emplace_back(value, &found->second);
			}

			// Only the slot-ordered loadout identifies a revision, not XP or catalog enrichment.
			std::size_t size{};
			std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_val_write(saved.node, 0, &size), std::free);
			if (!bytes) return fail(Errc::decode, "serialize gear configuration");
			auto fingerprint = picosha2::hash256_hex_string(bytes.get(), bytes.get() + size);
			detail.member_id = std::format("config:{}:{}:{}", detail.gear.id, config.index, fingerprint);
			row.text("id", detail.member_id);
			saved.text("fingerprint", fingerprint);
			saved.number("xp", detail.gear.xp);
			write_topology(saved.object("presentation"), detail, true);
			for (auto& [value, data] : enrichment)
			{
				value.text("name", data->name);
				value.text("polarity", data->polarity);
				if (data->base) yyjson_mut_obj_add_int(value.doc(), value.node, "base_drain", *data->base);
			}
			return doc.encode();
		}

		Answer detail(Cursor mark, GearInstance const& item, std::optional<unsigned> select, ItemPin const& catalog,
			ModPin const& mods)
		{
			if (mods && mods->version != catalog->version) return std::unexpected(Fault::conflict);
			auto it = catalog->definitions.find(item.item);
			auto* def = it != catalog->definitions.end() ? it->second : nullptr;
			GearDetail result;
			result.cursor = mark;
			result.gear = item;
			result.layout = layout(item, def);
			if (def)
			{
				result.name = def->name;
				result.image = def->image;
				result.capacity = std::max(30u, def->ranks);
			}
			resolve_slots(result, def);
			// A copy has capacity and polarities even before a configuration is saved.
			if (def && result.layout != "unknown")
			{
				auto base = baseline(result);
				if (!base || base->size() > max_frame - 2048) return std::unexpected(Fault::invalid);
				result.baseline = std::move(*base);
			}
			if (select)
			{
				if (result.baseline.empty()) return std::unexpected(Fault::provider);
				auto config = std::ranges::find(item.configs, *select, &GearInstance::Config::index);
				if (config == item.configs.end()) return std::unexpected(Fault::invalid);
				auto snapshot = member(result, *config, mods);
				if (!snapshot || snapshot->size() > max_frame - 2048) return std::unexpected(Fault::invalid);
				result.member = std::move(*snapshot);
			}
			return result;
		}

		Answer list(compute::Team& team, ReadDataset const& op, Stock::Instances const& data)
		{
			using query::Cell;
			if (op.dataset == "instances")
			{
				return query::read(team, op, data.cursor, data.rows,
					[](auto& entry)
					{
						auto& row = entry.second;
						return std::array<Cell, 10>{row.id, row.item, row.collection, row.name, row.xp,
							std::uint64_t(row.forma), std::uint64_t(row.features), std::uint64_t(row.configs.size()),
							bool(row.features & 1), bool(row.features & 512)};
					});
			}
			struct Record
			{
				GearInstance const* item;
				GearInstance::Config const* config;
			};
			std::vector<Record> configs;
			for (auto& [_, item] : data.rows)
			{
				if (team.cancelled()) return std::unexpected(Fault::expired);
				if (op.dataset == "equipment_choices" && item.configs.empty()) configs.emplace_back(&item, nullptr);
				for (auto& config : item.configs) configs.emplace_back(&item, &config);
			}
			if (op.dataset == "equipment_choices")
				return query::read(team, op, data.cursor, configs,
					[](Record r)
					{
						auto& item = *r.item;
						if (!r.config)
							return std::array<Cell, 6>{item.id, item.item, Cell{}, item.name, Cell{}, item.name};
						return std::array<Cell, 6>{item.id, item.item, std::uint64_t(r.config->index), r.config->name,
							std::uint64_t(r.config->upgrades.size()), item.name};
					});
			return query::read(team, op, data.cursor, configs,
				[](Record r)
				{
					return std::array<Cell, 5>{r.item->id, r.item->item, std::uint64_t(r.config->index), r.config->name,
						std::uint64_t(r.config->upgrades.size())};
				});
		}
	} // namespace

	std::uint64_t gear_identity(GearInstance const& item)
	{
		// Only the copy-owned inputs to baseline() and resolve_slots(). The catalog
		// proves the other half. Names, XP and mod ranks cannot change the target.
		std::string bytes = std::format("{}:{}:", item.forma, item.features);
		auto append = [&](std::string const& s)
		{
			bytes += std::to_string(s.size()) + ":" + s;
		};
		append(item.id);
		append(item.item);
		append(item.collection);
		bytes += std::to_string(item.shards.size()) + ":";
		for (auto& shard : item.shards) append(shard);
		for (auto& p : item.overrides)
		{
			bytes += "p" + std::to_string(p.slot) + ":";
			append(p.value);
		}
		if (!item.configs.empty())
		{
			// Occupancy only matters if it unlocks or introduces a slot. Use
			// the same layout as the baseline, without copying configurations.
			GearDetail base;
			base.layout = layout(item, nullptr);
			base.gear.features = item.features;
			resolve_slots(base, nullptr);
			std::set<unsigned> unlocked;
			for (auto& slot : base.slots)
				if (slot.unlocked) unlocked.insert(slot.position);
			for (auto& config : item.configs)
				for (auto& mod : config.upgrades)
					if (unlocked.insert(mod.slot).second) bytes += "u" + std::to_string(mod.slot);
		}
		return content_revision(bytes);
	}

	Result<std::string> gear_baseline(GearInstance const& item, ItemPin const& catalog)
	{
		auto result = detail({}, item, {}, catalog, {});
		if (!result) return fail(Errc::decode, "equipment baseline");
		auto& gear = std::get<GearDetail>(*result);
		if (gear.baseline.empty()) return fail(Errc::decode, "equipment definition");
		return std::move(gear.baseline);
	}

	std::shared_ptr<Stock::Instances const> Gear::instances() const
	{
		auto stock = player_.inventory();
		return stock ? stock->instances : nullptr;
	}

	void Gear::read(std::uint64_t ticket, ReadDataset op)
	{
		auto data = instances();
		if (!data) return send_(ticket, std::unexpected(Fault::busy));
		compute::Graph graph;
		auto page = graph.produce([data, op = std::move(op)](compute::Team& team) { return list(team, op, *data); });
		reads_.submit(ticket, std::move(graph), page, [this, data] { return instances() == data; });
	}

	void Gear::read(std::uint64_t ticket, ReadGear op)
	{
		auto data = instances();
		if (!data || data->cursor != op.expected) return send_(ticket, std::unexpected(Fault::conflict));
		auto it = data->rows.find(op.instance);
		if (it == data->rows.end()) return send_(ticket, std::unexpected(Fault::invalid));
		bool need_mods = false;
		if (op.snapshot)
		{
			auto& configs = it->second.configs;
			auto selected = std::ranges::find(configs, *op.snapshot, &GearInstance::Config::index);
			if (selected == configs.end()) return send_(ticket, std::unexpected(Fault::invalid));
			need_mods = !selected->upgrades.empty();
		}
		compute::Graph graph;
		auto items = items_.equipment(graph);
		auto mods = need_mods ? items_.mods(graph) : graph.input(ModPin{});
		auto page =
			graph.produce([data, it, select = op.snapshot](compute::Team&, ItemPin const& catalog, ModPin const& mods)
				{ return detail(data->cursor, it->second, select, catalog, mods); }, items, mods);
		reads_.submit(ticket, std::move(graph), page, [this, data] { return instances() == data; });
	}
} // namespace retinue::service
