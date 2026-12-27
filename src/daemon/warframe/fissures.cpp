module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.world;
import retinue.compute;
import retinue.daemon.query;
import retinue.daemon.documents_p;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.world_data_p;

namespace retinue::service
{
	namespace world_data
	{
		std::string tier(std::string_view modifier)
		{
			constexpr std::string_view names[]{"Lith", "Meso", "Neo", "Axi", "Requiem", "Omnia"};
			if (modifier.size() == 6 && modifier.starts_with("VoidT") && modifier[5] >= '1' && modifier[5] <= '6')
				return std::string(names[modifier[5] - '1']);
			return std::string(modifier);
		}
		std::string mission(std::string_view code, std::string_view fallback)
		{
			static constexpr std::pair<std::string_view, std::string_view> names[]{{"MT_ALCHEMY", "Alchemy"},
				{"MT_ARMAGEDDON", "Void Armageddon"}, {"MT_ARTIFACT", "Disruption"}, {"MT_ASCENSION", "Ascension"},
				{"MT_ASSAULT", "Assault"}, {"MT_ASSASSINATION", "Assassination"}, {"MT_ARENA", "Rathuum"},
				{"MT_CAPTURE", "Capture"}, {"MT_CORRUPTION", "Void Flood"}, {"MT_COUNTER_INTEL", "Deception"},
				{"MT_DEFENSE", "Defense"}, {"MT_DESCENT", "The Descendia"}, {"MT_ENDLESS_CAPTURE", "Legacyte Harvest"},
				{"MT_ENDLESS_DUVIRI", "The Circuit"}, {"MT_ENDLESS_EXTERMINATION", "Sanctuary Onslaught"},
				{"MT_EVACUATION", "Defection"}, {"MT_EXCAVATE", "Excavation"}, {"MT_EXTERMINATION", "Exterminate"},
				{"MT_HIVE", "Hive Sabotage"}, {"MT_INTEL", "Spy"}, {"MT_LANDSCAPE", "Free Roam"},
				{"MT_MOBILE_DEFENSE", "Mobile Defense"}, {"MT_OFFERING", "Shrine Defense"},
				{"MT_PURIFY", "Infested Salvage"}, {"MT_PVP", "Conclave"}, {"MT_PVPVE", "Faceoff"}, {"MT_RACE", "Rush"},
				{"MT_RAILJACK", "Skirmish"}, {"MT_RESCUE", "Rescue"}, {"MT_RETRIEVAL", "Hijack"},
				{"MT_SABOTAGE", "Sabotage"}, {"MT_SECTOR", "Solar Rail Conflict"}, {"MT_SURVIVAL", "Survival"},
				{"MT_TERRITORY", "Interception"}, {"MT_VAULTS", "Netracells"}, {"MT_VOID_CASCADE", "Void Cascade"}};
			for (auto [key, label] : names)
				if (code == key) return std::string(label);
			return std::string(fallback.empty() ? code : fallback);
		}

	} // namespace world_data
	using namespace world_data;

	namespace
	{
		struct WorldRow
		{
			std::string_view section;
			std::uint64_t index{}, start{}, end{};
			yyjson_val* data{};
			std::string id{};
		};

		bool rotations(std::vector<WorldRow>& rows, yyjson_val* root, std::uint64_t now)
		{
			auto* windows = yyjson_obj_get(root, "EndlessXpSchedule");
			if (!yyjson_is_arr(windows) || yyjson_arr_size(windows) > 512) return false;
			auto it = yyjson_arr_iter_with(windows);
			while (auto* week = yyjson_arr_iter_next(&it))
			{
				auto start = timestamp(week, "Activation"), end = timestamp(week, "Expiry");
				if (!start || end <= start) return false;
				if (now < start || now >= end) continue;
				auto* list = yyjson_obj_get(week, "CategoryChoices");
				if (!yyjson_is_arr(list) || yyjson_arr_size(list) > 64) return false;
				auto categories = yyjson_arr_iter_with(list);
				while (auto* option = yyjson_arr_iter_next(&categories))
				{
					auto category = field(option, "Category");
					auto* rewards = yyjson_obj_get(option, "Choices");
					if (category.empty() || !yyjson_is_arr(rewards) || yyjson_arr_size(rewards) > 128) return false;
					rows.push_back({category, 0, start, end, option});
				}
			}
			return true;
		}

		std::optional<Schedule> schedule(yyjson_val* root)
		{
			Schedule result;
			auto* syndicates = yyjson_obj_get(root, "SyndicateMissions");
			if (syndicates && (!yyjson_is_arr(syndicates) || yyjson_arr_size(syndicates) > 1024)) return {};
			auto jobs = yyjson_arr_iter_with(syndicates);
			while (auto* row = yyjson_arr_iter_next(&jobs))
			{
				if (field(row, "Tag") == "CetusSyndicate") result.cetus = timestamp(row, "Activation");
			}
			struct Section
			{
				char const* key;
				char const* kind;
				char const* label;
			};
			constexpr Section sections[]{{"VoidTraders", "baro", "Baro Ki'Teer"},
				{"PrimeVaultTraders", "resurgence", "Prime Resurgence"}, {"Sorties", "sortie", "Sortie"},
				{"LiteSorties", "archon", "Archon Hunt"}, {"VoidStorms", "storm", "Void Storm"},
				{"Alerts", "alert", "Alert"}, {"Invasions", "invasion", "Invasion"}, {"Events", "event", "Event"},
				{"DailyDeals", "deal", "Daily Deal"}, {"Goals", "goal", "Goal"},
				{"Conquests", "conquest", "Archimedea"}, {"GlobalUpgrades", "boost", "Global Boost"}};
			std::map<std::string, unsigned> ids{{"earth", 1}, {"cetus", 1}, {"vallis", 1}, {"cambion", 1}};
			for (auto [key, kind, label] : sections)
			{
				auto* list = yyjson_obj_get(root, key);
				if (!list || yyjson_is_null(list)) continue;
				if (!yyjson_is_arr(list) || yyjson_arr_size(list) > 4096) return {};
				auto rows = yyjson_arr_iter_with(list);
				while (auto* row = yyjson_arr_iter_next(&rows))
				{
					auto start = timestamp(row, "Activation"), end = timestamp(row, "Expiry");
					if (!start) start = timestamp(row, "StartDate");
					if (!end) end = timestamp(row, "EndDate");
					if (!end || end <= start) continue;
					auto node = field(row, "Node");
					if (node.empty()) node = field(yyjson_obj_get(row, "MissionInfo"), "location");
					auto id = std::string(field(yyjson_obj_get(row, "_id"), "$oid"));
					auto name = field(row, "Character");
					if (name.empty()) name = field(row, "Name");
					if (name.empty() || name.starts_with('/')) name = label;
					// The two Archimedeas share the weekly window and have neither an OID nor a node.
					auto type = field(row, "Type");
					if (std::string_view(kind) == "conquest")
					{
						if (type == "CT_LAB") name = "Deep Archimedea";
						if (type == "CT_HEX") name = "Temporal Archimedea";
					}
					if (id.empty()) id = std::format("{}:{}:{}:{}:{}", kind, type, node, start, end);
					auto& occurrence = ids[id];
					if (++occurrence > 1)
					{
						auto base = std::move(id);
						id = std::format("{}#{}", base, occurrence);
						while (!ids.try_emplace(id, 1).second) id = std::format("{}#{}", base, ++occurrence);
					}
					if (result.windows.size() >= 1020) return {};
					result.windows.push_back(
						{std::move(id), kind, std::string(name), {}, std::string(node), start, end});
				}
			}
			return result;
		}
	} // namespace

	Nodes decode_nodes(std::string const& bytes)
	{
		auto doc = parse(bytes);
		auto root = yyjson_doc_get_root(doc.get());
		if (!yyjson_is_obj(root) || yyjson_obj_size(root) > 16384) return {};
		auto entries = std::make_shared<std::map<std::string, NodeLabel, std::less<>>>();
		auto it = yyjson_obj_iter_with(root);
		while (auto key = yyjson_obj_iter_next(&it))
		{
			auto row = yyjson_obj_iter_get_val(key);
			auto name = field(row, "value");
			if (text(key).empty() || name.empty()) continue;
			entries->emplace(std::string(text(key)), NodeLabel{std::string(name), std::string(field(row, "type"))});
		}
		return entries->empty() ? Nodes{} : entries;
	}

	Result<Observation> decode_world(std::shared_ptr<std::string const> const& bytes, std::uint64_t as_of_ms)
	{
		if (!bytes) return fail(Errc::decode, "missing world");
		auto doc = parse(*bytes);
		auto root = yyjson_doc_get_root(doc.get());
		auto rows = yyjson_obj_get(root, "VoidFissures");
		if (!rows) rows = yyjson_obj_get(root, "ActiveMissions");
		if (!rows && !yyjson_obj_get(root, "EndlessXpSchedule")) return fail(Errc::decode, "invalid world");
		Observation result{{}, {}, schedule(root), bytes, false};
		if (!yyjson_is_arr(rows) || yyjson_arr_size(rows) > 512) return result;
		auto now = as_of_ms ? as_of_ms :
		                      std::chrono::duration_cast<std::chrono::milliseconds>(
								  std::chrono::system_clock::now().time_since_epoch())
		                          .count();
		std::vector<Fissure> items;
		std::set<std::string> ids;
		auto it = yyjson_arr_iter_with(rows);
		while (auto row = yyjson_arr_iter_next(&it))
		{
			if (yyjson_is_false(yyjson_obj_get(row, "Active"))) continue;
			auto expiry = timestamp(row, "Expiry");
			auto node = field(row, "Node");
			auto mode = field(row, "MissionType");
			auto modifier = field(row, "Modifier");
			auto hard = yyjson_obj_get(row, "Hard");
			if (!expiry || node.empty() || mode.empty() || modifier.empty() || (hard && !yyjson_is_bool(hard)))
				return result;
			if (expiry <= std::uint64_t(now)) continue;
			auto id = std::string(field(yyjson_obj_get(row, "_id"), "$oid"));
			if (id.empty()) id = std::format("{}:{}:{}:{}", modifier, mode, node, expiry);
			if (!ids.insert(id).second) continue;
			items.push_back({std::move(id), tier(modifier), std::string(mode), {}, std::string(node), expiry,
				yyjson_is_true(hard)});
		}
		std::ranges::sort(items,
			[](auto& a, auto& b) { return a.expiry_ms == b.expiry_ms ? a.id < b.id : a.expiry_ms < b.expiry_ms; });
		result.items = std::move(items);
		result.missions_valid = true;
		return result;
	}

	Answer world_records(compute::Team& team, ReadDataset const& op, Cursor cursor, std::string const& bytes,
		Nodes const& nodes, Labels const& labels, ItemPin const& catalog, ModPin const& mods)
	{
		using namespace std::string_view_literals;
		using query::Cell;
		query::Scan scan(op, cursor);
		if (auto why = scan.fault()) return std::unexpected(*why);
		auto doc = parse(bytes);
		auto* root = yyjson_doc_get_root(doc.get());
		if (op.dataset != "trader-items" && !yyjson_is_obj(root)) return std::unexpected(Fault::provider);
		if (op.dataset != "world" && op.dataset != "circuit")
			return activities(team, op, scan, root, nodes, labels, catalog, mods);
		std::vector<WorldRow> rows;
		if (op.dataset == "circuit")
		{
			if (!rotations(rows, root, op.as_of_ms)) return std::unexpected(Fault::provider);
		}
		else
		{
			auto sections = yyjson_obj_iter_with(root);
			while (auto* key = yyjson_obj_iter_next(&sections))
			{
				if (team.cancelled()) return std::unexpected(Fault::expired);
				auto section = text(key);
				auto* data = yyjson_obj_iter_get_val(key);
				auto count = yyjson_is_arr(data) ? yyjson_arr_size(data) : 1;
				if (section.empty() || count > 500000 - rows.size()) return std::unexpected(Fault::provider);
				auto it = yyjson_arr_iter_with(data);
				for (std::size_t i = 0; i < count; ++i)
				{
					auto* entry = yyjson_is_arr(data) ? yyjson_arr_iter_next(&it) : data;
					auto start = timestamp(entry, "Activation"), end = timestamp(entry, "Expiry");
					if (!start) start = timestamp(entry, "StartDate");
					if (!end) end = timestamp(entry, "EndDate");
					rows.push_back({section, i, start, end, entry});
				}
			}
		}

		for (auto& row : rows)
		{
			if (op.dataset == "circuit") row.id = row.section;
			else
			{
				auto oid = field(yyjson_obj_get(row.data, "_id"), "$oid");
				row.id = oid.empty() ? std::format("{}:#{}", row.section, row.index) :
				                       std::format("{}:{}", row.section, oid);
			}
		}
		query::Documents documents;
		return query::read_fields(team, op, scan, rows,
			[&](WorldRow const& row, query::Field const& column) -> Cell
			{
				auto key = column.name;
				if (key == "id") return row.id;
				if (key == "section" || key == "category") return row.section;
				if (key == "name")
					return row.section == "EXC_NORMAL" ? "Normal"sv :
					       row.section == "EXC_HARD"   ? "Steel Path"sv :
					                                     row.section;
				if (key == "index") return row.index;
				if (key == "starts_ms") return row.start ? Cell{row.start} : Cell{};
				if (key == "expiry_ms") return row.end ? Cell{row.end} : Cell{};
				auto* v = key.starts_with("choices") ? yyjson_obj_get(row.data, "Choices") : row.data;
				return documents.value(v, key);
			});
	}

	Observation resolve_world(Observation result, Nodes const& nodes)
	{
		result.nodes = nodes;
		if (nodes && result.schedule)
			for (auto& window : result.schedule->windows)
			{
				auto it = nodes->find(window.node);
				if (it != nodes->end()) window.node = it->second.name;
			}
		for (auto& item : result.items)
		{
			NodeLabel const* label = nullptr;
			if (nodes)
			{
				auto found = nodes->find(item.code);
				if (found != nodes->end()) label = &found->second;
			}
			item.node = label ? label->name : item.code;
			item.mission = mission(item.mission, label ? std::string_view(label->type) : std::string_view{});
		}
		return result;
	}

	std::string alert_text(Fissure const& item)
	{
		auto seconds = std::time_t(item.expiry_ms / 1000);
		std::tm local{};
		char until[12]{};
		if (localtime_r(&seconds, &local)) std::strftime(until, sizeof(until), "%H:%M", &local);
		return std::format("New {}{} fissure: {} at {}. Until {}", item.hard ? "Steel Path " : "", item.tier,
			item.mission, item.node, until);
	}
} // namespace retinue::service
