module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <uv.h>
#include <vector>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service;
import retinue.operations;
import retinue.compute;
import retinue.daemon.files;
import retinue.daemon.jobs;
import retinue.daemon.http;
import :json_p;

namespace retinue::service::trade
{
	namespace
	{
		struct Base
		{
			std::string category, domain;
			std::set<std::string> tags;
			bool operator==(Base const&) const = default;
		};
		struct Affix
		{
			std::string name, kind, domain, family, primary;
			unsigned level{};
			std::vector<std::pair<std::string, bool>> weights;
			bool allowed(Base const& base) const
			{
				if (domain != base.domain || domain.empty()) return false;
				// The first matching weight is authoritative, including a veto.
				for (auto& [tag, allow] : weights)
					if (base.tags.contains(tag)) return allow;
				return false;
			}
		};
		using Signature = std::vector<std::string>;
		using Identities = std::map<std::string, Signature, std::less<>>;
		// Only use a description fallback when these exact internal IDs are present
		// in the current metadata. It cannot override conflicting trade identifiers.
		const std::map<std::string, Signature> templates{{"# to Strength", {"additional_strength"}},
			{"# to Dexterity", {"additional_dexterity"}}, {"# to Intelligence", {"additional_intelligence"}},
			{"# to Strength and Dexterity", {"additional_strength_and_dexterity"}},
			{"# to Strength and Intelligence", {"additional_strength_and_intelligence"}},
			{"# to Dexterity and Intelligence", {"additional_dexterity_and_intelligence"}},
			{"# to all Attributes", {"additional_all_attributes"}}, {"# to maximum Life", {"base_maximum_life"}},
			{"# to maximum Mana", {"base_maximum_mana"}}, {"#% to Fire Resistance", {"base_fire_damage_resistance_%"}},
			{"#% to Cold Resistance", {"base_cold_damage_resistance_%"}},
			{"#% to Lightning Resistance", {"base_lightning_damage_resistance_%"}},
			{"#% to Chaos Resistance", {"base_chaos_damage_resistance_%"}},
			{"#% to all Elemental Resistances", {"base_resist_all_elements_%"}},
			{"#% to Fire and Chaos Resistances", {"fire_and_chaos_damage_resistance_%"}},
			{"#% to Cold and Chaos Resistances", {"cold_and_chaos_damage_resistance_%"}},
			{"#% to Lightning and Chaos Resistances", {"lightning_and_chaos_damage_resistance_%"}},
			{"#% increased Movement Speed", {"base_movement_velocity_+%"}},
			{"# Prefix Modifier allowed", {"local_maximum_prefixes_allowed_+"}},
			{"# Suffix Modifier allowed", {"local_maximum_suffixes_allowed_+"}},
			{"#% increased Attack Speed", {"local_attack_speed_+%"}},
			{"#% to Critical Hit Chance", {"local_critical_strike_chance"}},
			{"Adds # to # Physical Damage",
				{"local_minimum_added_physical_damage", "local_maximum_added_physical_damage"}},
			{"#% increased Physical Damage", {"local_physical_damage_+%", "local_weapon_no_physical_damage"}},
			{"Adds # to # Fire Damage", {"local_minimum_added_fire_damage", "local_maximum_added_fire_damage"}},
			{"Adds # to # Cold Damage", {"local_minimum_added_cold_damage", "local_maximum_added_cold_damage"}},
			{"Adds # to # Lightning Damage",
				{"local_minimum_added_lightning_damage", "local_maximum_added_lightning_damage"}},
			{"# to Armour", {"local_base_physical_damage_reduction_rating"}},
			{"#% increased Armour", {"local_physical_damage_reduction_rating_+%"}},
			{"# to Evasion Rating", {"local_base_evasion_rating"}},
			{"#% increased Evasion Rating", {"local_evasion_rating_+%"}},
			{"# to maximum Energy Shield", {"local_energy_shield"}},
			{"#% increased Energy Shield", {"local_energy_shield_+%"}},
			{"#% increased Armour and Evasion", {"local_armour_and_evasion_+%"}},
			{"#% increased Armour and Energy Shield", {"local_armour_and_energy_shield_+%"}},
			{"#% increased Evasion and Energy Shield", {"local_evasion_and_energy_shield_+%"}},
			{"# to maximum Runic Ward", {"base_maximum_ward"}}, {"#% increased Runic Ward", {"local_ward_+%"}},
			{"# to Spirit", {"local_spirit"}}, {"#% increased Spirit", {"local_spirit_+%"}},
			{"#% increased Rarity of Items found", {"base_item_found_rarity_+%"}},
			{"# to Level of all Melee Skills", {"melee_skill_gem_level_+"}},
			{"# to Level of all Projectile Skills", {"projectile_skill_gem_level_+"}},
			{"# to Level of all Trap Skills", {"trap_skill_gem_level_+"}},
			{"Maximum Quality is #%", {"local_maximum_quality_is_%"}},
			{"# Life Regeneration per second", {"base_life_regeneration_rate_per_minute"}}};
		void insert(Identities& ids, std::string id, Signature const& signature)
		{
			auto [row, added] = ids.try_emplace(std::move(id), signature);
			if (!added && row->second != signature) row->second.clear();
		}

		struct Dataset
		{
			std::map<std::string, Base, std::less<>> bases;
			std::vector<Affix> mods;
			std::map<std::string, std::vector<unsigned>> names, families;
			Identities by_trade, by_label;
		};
		using Data = std::shared_ptr<Dataset const>;
		enum class Kind
		{
			bases,
			affixes,
			stats
		};

		bool bases(Dataset& data, Json root)
		{
			if (yyjson_obj_size(root) > 100000) return false;
			return pairs(root,
					   [&](Json, Json value)
					   {
						   auto name = str(value, "name");
						   Base base{str(value, "item_class"), str(value, "domain"), {}};
						   if (name.empty() || base.domain.empty()) return true;
						   each(field(value, "tags"),
							   [&](Json tag)
							   {
								   if (auto id = string(tag); !id.empty()) base.tags.insert(std::move(id));
								   return true;
							   });
						   auto [it, added] = data.bases.try_emplace(name, base);
						   if (!added && it->second != base) it->second = {};
						   return true;
					   }) &&
			       !data.bases.empty();
		}

		bool affixes(Dataset& data, Json root)
		{
			if (yyjson_obj_size(root) > 100000) return false;
			return pairs(root,
					   [&](Json, Json value)
					   {
						   auto kind = str(value, "generation_type");
						   if ((kind != "prefix" && kind != "suffix") ||
							   yyjson_is_true(field(value, "is_essence_only")))
							   return true;
						   Affix mod;
						   mod.name = str(value, "name");
						   mod.kind = kind;
						   mod.domain = str(value, "domain");
						   mod.family = str(value, "type");
						   mod.level = number(value, "required_level");
						   mod.primary = str(yyjson_arr_get_first(field(value, "stats")), "id");
						   if (mod.name.empty() || mod.family.empty() || mod.primary.empty() || mod.domain.empty() ||
							   !yyjson_is_uint(field(value, "required_level")))
							   return true;
						   if (!each(field(value, "spawn_weights"),
								   [&](Json pair)
								   {
									   auto tag = str(pair, "tag");
									   if (tag.empty() || !yyjson_is_num(field(pair, "weight"))) return false;
									   mod.weights.emplace_back(
										   std::move(tag), yyjson_get_num(field(pair, "weight")) > 0);
									   return true;
								   }) ||
							   mod.weights.empty())
							   return true;
						   data.names[mod.name].push_back(data.mods.size());
						   data.families[mod.family].push_back(data.mods.size());
						   data.mods.push_back(std::move(mod));
						   return true;
					   }) &&
			       !data.mods.empty();
		}

		bool stats(Dataset& data, Json root)
		{
			std::set<Signature> signatures;
			if (yyjson_arr_size(root) > 100000 || !each(root,
													  [&](Json stat)
													  {
														  Signature keys;
														  if (!each(field(stat, "ids"),
																  [&](Json id)
																  {
																	  keys.push_back(string(id));
																	  return !keys.back().empty() && keys.size() <= 16;
																  }) ||
															  keys.empty())
															  return true;
														  each(field(stat, "trade_stats"),
															  [&](Json trade)
															  {
																  if (auto id = str(trade, "id"); !id.empty())
																	  insert(data.by_trade, id, keys);
																  return true;
															  });
														  signatures.emplace(std::move(keys));
														  return true;
													  }))
				return false;
			for (auto& [label, signature] : templates)
				if (signatures.contains(signature)) insert(data.by_label, label, signature);
			return !signatures.empty();
		}

		Data decode(Kind kind, std::string_view raw)
		{
			auto doc = document(raw);
			if (!doc) return {};
			auto root = yyjson_doc_get_root(doc.get());
			auto data = std::make_shared<Dataset>();
			bool valid = kind == Kind::bases   ? bases(*data, root) :
			             kind == Kind::affixes ? affixes(*data, root) :
			                                     stats(*data, root);
			return valid ? data : Data{};
		}

		Signature resolve_ids(std::string_view ids, Index const& index, Dataset const& stats)
		{
			Signature const* known{};
			while (!ids.empty())
			{
				auto split = ids.find(',');
				auto id = ids.substr(0, split);
				auto direct = stats.by_trade.find(id);
				Signature const* current{};
				if (direct != stats.by_trade.end()) current = &direct->second;
				else
				{
					auto found = index.by_id.find(id);
					if (found == index.by_id.end()) return {};
					std::string_view text = index.entries[found->second].label;
					if (text.ends_with(" (Local)")) text.remove_suffix(8);
					if (text.starts_with("+#")) text.remove_prefix(1);
					auto match = stats.by_label.find(text);
					if (match == stats.by_label.end()) return {};
					current = &match->second;
				}
				if (current->empty() || (known && *current != *known)) return {};
				known = current;
				if (split == ids.npos) break;
				ids.remove_prefix(split + 1);
			}
			return known ? *known : Signature{};
		}

		struct File
		{
			Data index;
			bool expired{};
		};
		struct Parsed
		{
			File file;
			bool save{};
		};
	} // namespace

	struct Details
	{
		Data bases, mods, stats;
	};

	bool Book::base_has_tag(std::string const& name, std::string const& tag) const
	{
		if (!details.data) return false;
		auto& bases = details.data->bases->bases;
		auto it = bases.find(name);
		return it != bases.end() && !it->second.domain.empty() && it->second.tags.contains(tag);
	}

	void enrich(Item& item, Book const& book, std::string const& name)
	{
		auto& info = book.details;
		item.ranking = info.loading ? "loading" : !info.data ? "unavailable" : info.stale ? "stale" : "ready";
		if (!info.data) return;
		auto& data = *info.data;
		auto found = data.bases->bases.find(name);
		auto* base = found == data.bases->bases.end() || found->second.domain.empty() ? nullptr : &found->second;
		if (item.category.empty() && base) item.category = category(base->category);
		bool map = item.item_class == "Waystones";
		if (map && (!base || base->category != "Map"))
		{
			item.ranking = "unknown_base";
			return;
		}
		auto& mods = *data.mods;
		std::map<unsigned, unsigned> counts;
		for (auto& row : item.modifiers) ++counts[row.group];
		for (auto& row : item.modifiers)
		{
			if (row.resolution == "resolved") row.sources = resolve_ids(row.id, book[Section::stats], *data.stats);
			if (!base || row.name.empty() || row.affix.empty()) continue;
			auto candidates = mods.names.find(row.name);
			if (candidates == mods.names.end()) continue;
			std::string family;
			auto kind = lower(row.affix);
			for (auto i : candidates->second)
			{
				auto& mod = mods.mods[i];
				if (mod.kind != kind || !mod.allowed(*base)) continue;
				if (!map && !row.sources.empty() && mod.primary != row.sources.front()) continue;
				if (!family.empty() && mod.family != family)
				{
					family.clear();
					break;
				}
				family = mod.family;
			}
			if (family.empty()) continue;
			if (map)
			{
				row.warning = family;
				if (counts[row.group] == 1) row.warning_roll = warning_roll(row.text);
			}
			if (!row.tier) continue;
			std::set<unsigned> levels;
			for (auto i : mods.families.find(family)->second)
			{
				auto& mod = mods.mods[i];
				if (mod.kind == kind && mod.allowed(*base)) levels.insert(mod.level);
			}
			row.tiers = std::max<unsigned>(row.tier, levels.size());
			unsigned available = std::ranges::count_if(levels, [&](auto level) { return level <= item.level; });
			row.best_tier = std::min(row.tier, 1 + row.tiers - available);
		}
	}

	struct Ranking::State
	{
		uv_loop_t& loop;
		Jobs& jobs;
		Http& http;
		std::string directory, origin;
		Enrichment current;
		std::uint64_t expiry{}, used{};
		std::optional<compute::Submission> job;
		std::vector<compute::Completion<Enrichment>> waiters;
		bool stopped{};

		State(uv_loop_t& loop, Jobs& jobs, Http& http, std::string cache, std::string url)
			: loop(loop), jobs(jobs), http(http), directory(std::move(cache) + "/affixes/"), origin(std::move(url))
		{
		}

		compute::Product<File> source(compute::Graph& graph, Kind kind, std::string name)
		{
			auto path = directory + name;
			auto raw = graph.blocking(
				[path](std::stop_token)
				{
					using namespace std::chrono;
					std::error_code ec;
					auto t = std::filesystem::last_write_time(path, ec);
					auto now = std::filesystem::file_time_type::clock::now();
					auto fresh = !ec && t <= now && now - t < hours(24);
					return std::pair{read_regular(path, 32u << 20), fresh};
				});
			auto local = graph.produce([kind](compute::Team&, auto& stored)
				{ return File{stored.first.empty() ? Data{} : decode(kind, stored.first), !stored.second}; }, raw);
			auto response = jobs.reactor<HttpResponse>(
				graph,
				[this, name = std::move(name)](auto finish, File const& prior)
				{
					if (stopped) return;
					if (prior.index && !prior.expired) return finish(HttpResponse{});
					http.read({Provider::poe_catalog, origin + name, 32u << 20, {}, PublicRead::Priority::background},
						[finish = std::move(finish)](HttpResponse response) mutable { finish(std::move(response)); });
				},
				local);
			auto parsed = graph.produce(
				[kind](compute::Team&, File const& prior, HttpResponse const& reply)
				{
					if (reply.status == 200)
					{
						auto data = decode(kind, reply.body());
						if (data) return Parsed{{std::move(data), false}, reply.fresh_seconds != 0u};
					}
					return Parsed{prior, false};
				},
				local, response);
			return graph.blocking(
				[path](std::stop_token stop, Parsed const& parsed, HttpResponse const& reply)
				{
					if (parsed.save && !stop.stop_requested()) replace_cache(path, reply.body());
					return parsed.file;
				},
				parsed, response);
		}

		void publish(Enrichment data)
		{
			job.reset();
			if (stopped) return;
			current = std::move(data);
			expiry = uv_now(&loop) + (current.data && !current.stale ? 3600000 : 60000);
			auto callers = std::exchange(waiters, {});
			for (auto& finish : callers) finish(current);
		}

		void acquire(bool refresh, bool wait, compute::Completion<Enrichment> finish)
		{
			if (stopped) return;
			used = uv_now(&loop);
			if (refresh && !job && used >= expiry)
			{
				compute::Graph graph;
				auto bases = source(graph, Kind::bases, "base_items.min.json");
				auto mods = source(graph, Kind::affixes, "mods.min.json");
				auto stats = source(graph, Kind::stats, "stat_translations/stat_descriptions.min.json");
				auto product = graph.produce(
					[](compute::Team&, File const& bases, File const& mods, File const& stats)
					{
						if (!bases.index || !mods.index || !stats.index) return Enrichment{};
						return Enrichment{std::make_shared<Details>(bases.index, mods.index, stats.index), false,
							bases.expired || mods.expired || stats.expired};
					},
					bases, mods, stats);
				auto submission = jobs.submit(std::move(graph), product,
					[this](Result<Enrichment> result) { publish(result.value_or(Enrichment{})); });
				if (submission) job = std::move(*submission);
				else publish({});
			}
			if (job && wait) waiters.push_back(std::move(finish));
			else finish(Enrichment{current.data, bool(job), current.stale});
		}
	};

	Ranking::Ranking(uv_loop_t& loop, Jobs& jobs, Http& http, std::string cache, std::string origin)
		: state_(std::make_unique<State>(loop, jobs, http, std::move(cache), std::move(origin)))
	{
	}
	Ranking::~Ranking() = default;
	void Ranking::acquire(bool refresh, bool wait, compute::Completion<Enrichment> finish)
	{
		state_->acquire(refresh, wait, std::move(finish));
	}
	void Ranking::retire()
	{
		auto& s = *state_;
		if (!s.job && uv_now(&s.loop) - s.used >= 60000)
		{
			s.current = {};
			s.expiry = 0;
		}
	}
	void Ranking::stop()
	{
		auto& s = *state_;
		s.stopped = true;
		if (s.job) s.job->stop.request_stop();
		s.waiters.clear();
	}
} // namespace retinue::service::trade
