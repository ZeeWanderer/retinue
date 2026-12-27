module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <vector>
#include <google/protobuf/timestamp.pb.h>
#include <google/protobuf/util/time_util.h>
#include <string>
#include <string_view>
#include <utility>

module retinue.datasets;

namespace retinue::service::query
{
	namespace
	{
		consteval Field substring(Field field)
		{
			field.substring = true;
			return field;
		}

		constexpr Field enemies[]{{"id", Kind::text, true}, substring({"name", Kind::text, true}),
			{"faction", Kind::text, true}, {"health", Kind::number, false, true}, {"shield", Kind::number, false, true},
			{"armor", Kind::number, false, true}, substring({"resistances", Kind::text, true}), {"drops", Kind::count},
			{"description", Kind::text, true}, {"source_version", Kind::text, false, true, false}};
		constexpr Field drops[]{substring({"item", Kind::text, true}), substring({"enemy", Kind::text, true}),
			{"chance", Kind::number}, {"rarity", Kind::text, true}, {"table", Kind::text, true},
			{"enemy_id", Kind::text, true}, {"source_version", Kind::text, false, true, false}};
		constexpr Field codex[]{{"id", Kind::text, true}, substring({"name", Kind::text, true, true}),
			{"category", Kind::text, true}, substring({"file", Kind::text, true}), {"secret", Kind::flag},
			{"excluded", Kind::flag}, {"mastery", Kind::count, false, true}, {"description", Kind::text, true},
			{"total_damage", Kind::number, false, true, false}, {"critical_chance", Kind::number, false, true, false},
			{"critical_multiplier", Kind::number, false, true, false},
			{"proc_chance", Kind::number, false, true, false}, {"armor", Kind::number, false, true, false},
			{"health", Kind::number, false, true, false}, {"shield", Kind::number, false, true, false},
			{"sprint_speed", Kind::number, false, true, false}, {"power", Kind::number, false, true, false},
			{"stamina", Kind::number, false, true, false}, {"fire_rate", Kind::number, false, true, false},
			{"magazine_size", Kind::number, false, true, false}, {"reload_time", Kind::number, false, true, false},
			{"accuracy", Kind::number, false, true, false}, {"damage_per_shot", Kind::number, false, true, false},
			{"build_time", Kind::number, false, true, false}, {"build_price", Kind::number, false, true, false},
			{"skip_build_time_price", Kind::number, false, true, false},
			{"result_count", Kind::number, false, true, false}, {"trigger", Kind::text, true, true, false},
			{"noise", Kind::text, true, true, false}, {"result_type", Kind::text, true, true, false},
			{"consume_on_use", Kind::text, true, true, false}, {"abilities", Kind::text, true, true, false},
			{"abilities_count", Kind::count, false, true, false},
			{"ingredients_count", Kind::count, false, true, false},
			{"secret_ingredients_count", Kind::count, false, true, false},
			{"product_category", Kind::text, false, true, false}};
		constexpr Field recipes[]{{"id", Kind::text, true}, {"result", Kind::text, true}, {"ingredients", Kind::count},
			{"build_time", Kind::number, false, true, false}, {"build_price", Kind::number, false, true, false},
			{"skip_build_time_price", Kind::number, false, true, false},
			{"result_count", Kind::number, false, true, false}, {"consume_on_use", Kind::text, true, true, false},
			{"ingredients_count", Kind::count, false, false, false},
			{"secret_ingredients_count", Kind::count, false, true, false}};
		constexpr Field ingredients[]{{"recipe", Kind::text, true}, {"result", Kind::text, true},
			{"item", Kind::text, true}, {"required", Kind::count}};
		constexpr Field profile[]{{"type", Kind::text, true}, substring({"id", Kind::text, true}),
			substring({"name", Kind::text, true, true}), {"source", Kind::text, true}, {"representation", Kind::text},
			{"origin", Kind::text}, {"collection", Kind::text, true, true},
			substring({"item_type", Kind::text, true, true}), {"count", Kind::count, false, true},
			{"xp", Kind::count, false, true}, {"rank", Kind::count, false, true}, {"live", Kind::flag},
			{"updated_ms", Kind::instant}, substring({"instance_id", Kind::text, true, true, false}),
			substring({"item_name", Kind::text, true, true, false}), substring({"path", Kind::text, true, true, false}),
			{"kind", Kind::text, true, true, false}, substring({"equipment_id", Kind::text, true, true, false}),
			substring({"loadout_id", Kind::text, true, true, false}), {"group", Kind::text, true, true, false},
			{"tag", Kind::text, true, true, false}, substring({"skill", Kind::text, true, true, false}),
			substring({"focus_school", Kind::text, true, true, false}), {"slot", Kind::text, true, true, false},
			substring({"school", Kind::text, true, true, false}), {"player_name", Kind::text, true, true, false},
			substring({"last_region_played", Kind::text, true, true, false}), {"region", Kind::text, true, true, false},
			{"active", Kind::flag, false, true, false}, {"favorite", Kind::flag, false, true, false},
			{"equipped", Kind::flag, false, true, false}, {"completed", Kind::flag, false, true, false},
			{"hidden", Kind::flag, false, true, false}, {"is_universal", Kind::flag, false, true, false},
			{"initiated", Kind::flag, false, true, false}, {"config_index", Kind::count, false, true, false},
			{"customization_index", Kind::count, false, true, false},
			{"upgrade_count", Kind::count, false, true, false}, {"upgrade_version", Kind::count, false, true, false},
			{"forma_count", Kind::count, false, true, false}, {"feature_flags", Kind::count, false, true, false},
			{"title", Kind::count, false, true, false}, {"free_favors_earned", Kind::count, false, true, false},
			{"free_favors_used", Kind::count, false, true, false}, {"level", Kind::count, false, true, false},
			{"completes", Kind::count, false, true, false}, {"tier", Kind::count, false, true, false},
			{"player_level", Kind::count, false, true, false}, {"regular_credits", Kind::count, false, true, false},
			{"premium_credits", Kind::count, false, true, false},
			{"premium_credits_free", Kind::count, false, true, false},
			{"fusion_points", Kind::count, false, true, false}, {"trades_remaining", Kind::count, false, true, false},
			{"daily_focus", Kind::count, false, true, false}, {"focus_capacity", Kind::count, false, true, false},
			{"credits", Kind::count, false, true, false}, {"platinum", Kind::count, false, true, false},
			{"personal_platinum", Kind::count, false, true, false}, {"trades", Kind::count, false, true, false},
			{"focus", Kind::count, false, true, false}, {"endo", Kind::count, false, true, false},
			{"pending", Kind::count, false, true, false}, {"progress", Kind::dynamic, false, true, false},
			{"standing", Kind::integer, false, true, false}, substring({"data", Kind::dynamic, false, true, false}),
			substring({"typed", Kind::dynamic, false, true, false}), {"content", Kind::text, true, true, false}};
		constexpr Field inventory[]{{"item", Kind::text, true}, {"owned", Kind::count}};
		constexpr Field equipment[]{
			{"item", Kind::text, true}, {"owned", Kind::count}, {"xp", Kind::count}, {"subsumed", Kind::flag}};
		constexpr Field instances[]{{"id", Kind::text, true}, {"item", Kind::text, true},
			{"collection", Kind::text, true}, {"name", Kind::text, true}, {"xp", Kind::count}, {"forma", Kind::count},
			{"features", Kind::count}, {"configs", Kind::count}, {"reactor", Kind::flag}, {"incarnon", Kind::flag}};
		constexpr Field configs[]{{"instance", Kind::text, true}, {"item", Kind::text, true}, {"index", Kind::count},
			{"name", Kind::text, true}, {"upgrades", Kind::count}};
		constexpr Field equipment_choices[]{{"instance", Kind::text, true}, {"item", Kind::text, true},
			{"index", Kind::count, false, true}, {"name", Kind::text, true}, {"upgrades", Kind::count, false, true},
			{"custom_name", Kind::text, false, false, false}};
		constexpr Field components[]{{"parent", Kind::text, true}, {"item", Kind::text, true},
			{"name", Kind::text, true}, {"required", Kind::count}, {"owned", Kind::count, false, true},
			{"blueprints", Kind::count, false, true}};
		constexpr Field arsenal[]{{"id", Kind::text, true}, {"name", Kind::text, true}, {"category", Kind::text, true},
			{"type", Kind::text, true}, {"prime", Kind::flag}, {"vaulted", Kind::flag, false, true},
			{"owned", Kind::count, false, true}, {"rank", Kind::count, false, true}, {"max_rank", Kind::count},
			{"mastered", Kind::flag, false, true}, {"subsumed", Kind::flag, false, true},
			{"pending", Kind::flag, false, true}, {"incarnon", Kind::flag, false, true},
			{"shards", Kind::flag, false, true}};
		constexpr Field mods[]{{"id", Kind::text, true}, substring({"name", Kind::text, true}),
			{"type", Kind::text, true}, {"polarity", Kind::text, true}, {"rarity", Kind::text, true},
			substring({"compat", Kind::text, true}), {"base_drain", Kind::integer, false, true},
			{"max_rank", Kind::count, false, true}, {"image", Kind::text},
			{"description", Kind::text, true, false, false}, {"effects", Kind::text, true, false, false},
			{"max_stats", Kind::text, false, true, false}};
		constexpr Field market[]{{.name = "slug", .type = Kind::text, .search = true, .substring = true},
			{.name = "name", .type = Kind::text, .search = true, .substring = true}, {"item", Kind::text, true},
			{"image", Kind::text}, {"ducats", Kind::count, false, true}, {"set", Kind::flag},
			{.name = "id", .type = Kind::text, .search = true, .substring = true},
			{"lowest_sell", Kind::count, false, true}, {"highest_buy", Kind::count, false, true},
			{"quoted_at", Kind::instant, false, true}, {"sell_orders", Kind::count, false, true, false},
			{"buy_orders", Kind::count, false, true, false},
			{.name = "tags",
				.type = Kind::text,
				.search = true,
				.nullable = true,
				.selected = false,
				.substring = true},
			{.name = "tag", .type = Kind::text, .nullable = true, .selected = false, .substring = true},
			{"type", Kind::text, false, false, false},
			{.name = "data", .type = Kind::dynamic, .search = true, .selected = false, .substring = true}};
		constexpr Field relics[]{{"item", Kind::text, true}, {"name", Kind::text, true}, {"era", Kind::text, true},
			{"vaulted", Kind::flag}, {"rewards", Kind::count}, {"family", Kind::text, true},
			{"grade", Kind::text, true}, {"image", Kind::text}};
		constexpr Field rewards[]{{"relic", Kind::text, true}, {"era", Kind::text, true},
			{"slug", Kind::text, true, true}, {"chance", Kind::number}, {"ducats", Kind::count}, {"forma", Kind::flag},
			{"name", Kind::text, true}, {"item", Kind::text, true}, {"rarity", Kind::text, true}};
		constexpr Field overframe[]{{"item", Kind::text, true}, {"name", Kind::text, true}, {"class", Kind::text, true},
			{"external", Kind::count}};
		constexpr Field cycles[]{substring({"id", Kind::text}), {"kind", Kind::text, true},
			substring({"name", Kind::text, true}), {"phase", Kind::text, true}, substring({"node", Kind::text, true}),
			{"starts_ms", Kind::instant}, {"expiry_ms", Kind::instant}};
		constexpr Field fissures[]{substring({"id", Kind::text}), substring({"tier", Kind::text, true}),
			substring({"mission", Kind::text, true}), substring({"node", Kind::text, true}), {"code", Kind::text},
			{"expiry_ms", Kind::instant}, {"hard", Kind::flag}};
		constexpr Field world[]{{"section", Kind::text, true}, {"index", Kind::count},
			{"starts_ms", Kind::instant, false, true}, {"expiry_ms", Kind::instant, false, true},
			substring({"data", Kind::dynamic, false, true, false}), substring({"id", Kind::text, false, false, false})};
		constexpr Field circuit[]{substring({"name", Kind::text, true}), {"category", Kind::text, true},
			{"starts_ms", Kind::instant}, {"expiry_ms", Kind::instant}, substring({"choices", Kind::dynamic, true}),
			substring({"data", Kind::dynamic, false, false, false}),
			substring({"id", Kind::text, false, false, false})};

		// The row key is always addressable, even in projections whose default
		// table doesn't need to display the provider's opaque identifier.
		template <bool search_source = true, std::size_t N>
		consteval auto activity(Field const (&extra)[N])
		{
			constexpr Field common[]{substring({"id", Kind::text, false, false, false}),
				substring({"name", Kind::text, true}), {"phase", Kind::text, true, true},
				{"starts_ms", Kind::instant, false, true}, {"expiry_ms", Kind::instant, false, true},
				substring({"data", Kind::dynamic, search_source, true, false})};
			std::array<Field, std::size(common) + N> result;
			auto out = std::ranges::copy(common, result.begin()).out;
			for (auto field : extra)
			{
				if (field.type == Kind::text && field.name != "type" && field.name != "archimedea")
					field.substring = true;
				*out++ = field;
			}
			return result;
		}
		constexpr Field node{"node", Kind::text, true, true};
		constexpr Field faction{"faction", Kind::text, true, true};
		constexpr Field item{"item", Kind::text, true, true};
		constexpr Field details = substring({"details", Kind::dynamic, false, true});
		constexpr Field missions{"stages", Kind::text, true, true};
		constexpr Field reward_text{"reward_text", Kind::text, true, true};
		constexpr Field summary{"summary", Kind::text, true, true};
		constexpr Field progress{"progress", Kind::text, true, true};
		constexpr Field modifier_details{"modifier_details", Kind::text, true, true};
		// The raw event contains every translation. Free terms search the chosen
		// message; an explicit data.Messages path can still query other languages.
		constexpr auto notices = activity<false>({{"link", Kind::text, true, true},
			{"priority", Kind::dynamic, false, true}, {"flags", Kind::text, true, true}});
		constexpr auto alerts = activity({node, faction, {"mission", Kind::text, true, true},
			{"min_level", Kind::count, false, true}, {"max_level", Kind::count, false, true}, reward_text,
			substring({"reward", Kind::dynamic, true, true})});
		constexpr auto invasions = activity({node, {"attacker", Kind::text, true, true},
			{"defender", Kind::text, true, true}, {"count", Kind::dynamic, false, true},
			{"goal", Kind::count, false, true}, {"completed", Kind::flag, false, true}, progress,
			{"attacker_reward_text", Kind::text, true, true}, {"defender_reward_text", Kind::text, true, true},
			substring({"attacker_reward", Kind::dynamic, true, true}),
			substring({"defender_reward", Kind::dynamic, true, true})});
		constexpr auto sorties = activity({faction, missions, {"modifiers", Kind::text, true, true}, modifier_details,
			substring({"reward", Kind::dynamic, true, true})});
		constexpr auto conquests = activity({{"type", Kind::text, true}, {"archimedea", Kind::text, true}, missions,
			{"deviations", Kind::text, true, true}, {"risks", Kind::text, true, true},
			{"elite_risks", Kind::text, true, true}, {"personal_modifiers", Kind::text, true, true},
			{"mission_details", Kind::text, true, true}, modifier_details, {"seed", Kind::dynamic, false, true},
			substring({"missions", Kind::dynamic, false, true}), {"variables", Kind::dynamic, false, true}});
		constexpr auto personal_conquests = []
		{
			constexpr Field personal[]{{"loadout_status", Kind::text, true},
				{"loadout_seed", Kind::integer, false, true, false}, {"offline", Kind::flag},
				{"loadout_warning", Kind::text, true, true}, substring({"loadouts", Kind::text, true, true}),
				substring({"suits", Kind::text, true, true, false}),
				substring({"primaries", Kind::text, true, true, false}),
				substring({"secondaries", Kind::text, true, true, false}),
				substring({"melees", Kind::text, true, true, false})};
			std::array<Field, conquests.size() + std::size(personal)> result;
			std::ranges::copy(personal, std::ranges::copy(conquests, result.begin()).out);
			return result;
		}();
		constexpr Field loadouts[]{substring({"id", Kind::text, false, false, false}), {"type", Kind::text, true},
			{"status", Kind::text, true}, {"category", Kind::text, true, true},
			substring({"name", Kind::text, true, true}), substring({"item", Kind::text, true, true, false}),
			{"source", Kind::text, true, true}, {"owned", Kind::flag, false, true},
			{"effective_seed", Kind::integer, false, true, false}, {"offline", Kind::flag},
			{"warning", Kind::text, true, true}, {"build", Kind::text, false, true, false},
			{"starts_ms", Kind::instant, false, true, false}, {"expiry_ms", Kind::instant, false, true, false}};
		constexpr auto storms = activity({node, {"tier", Kind::text, true, true}});
		constexpr auto days =
			activity({{"season", Kind::dynamic, true}, {"day", Kind::count}, summary, {"events", Kind::dynamic, true}});
		constexpr auto trader = activity({node, {"items", Kind::count, false, true}});
		constexpr auto resurgence =
			activity({node, {"items", Kind::count, false, true}, {"featured", Kind::text, true, true}});
		constexpr auto offers = activity({item, {"credits", Kind::count, false, true},
			{"ducats", Kind::count, false, true}, {"aya", Kind::count, false, true},
			{"regal_aya", Kind::count, false, true}, {"stock", Kind::text, true}, {"mod", Kind::text, true, true}});
		constexpr auto deals = activity({item, {"sale_price", Kind::count, false, true},
			{"original_price", Kind::count, false, true}, {"discount", Kind::dynamic, false, true},
			{"sold", Kind::count, false, true}, {"total", Kind::count, false, true}});
		constexpr auto location = activity({node, details});
		constexpr auto goals = activity({node, progress, reward_text, details});
		constexpr auto summaries = activity({summary, details});
		constexpr auto records = activity({details});
		constexpr Field teshin[]{substring({"id", Kind::text, false, false, false}),
			substring({"name", Kind::text, true}), {"cost", Kind::count}, substring({"availability", Kind::text, true}),
			{"starts_ms", Kind::instant, false, true}, {"expiry_ms", Kind::instant, false, true}};
		constexpr Field incidents[]{{"application", Kind::text, true}, {"name", Kind::text, true},
			{"build", Kind::text, true}, {"detail", Kind::text, true}, {"first_ms", Kind::instant},
			{"last_ms", Kind::instant}, {"count", Kind::count}, {"resolved", Kind::flag},
			{"resolved_ms", Kind::instant, false, true}};
		constexpr Field logs[]{{"id", Kind::text, false, false, false}, {"application", Kind::text, true},
			{"timestamp_ms", Kind::instant, false, true}, {"level", Kind::text, true, true},
			{"event", Kind::text, true, true}, {"message", Kind::text, true}, {"path", Kind::text, false, false, false},
			{"data", Kind::dynamic, false, true, false}};
		constexpr Field captures[]{{"source", Kind::text, true}, {"name", Kind::text, true}, {"current", Kind::flag},
			{"state", Kind::text, true}, {"updated_ms", Kind::instant, false, true}, {"job", Kind::text, true, true},
			{"directory", Kind::text, false, true}, {"error", Kind::text, true, true},
			{"elapsed_ms", Kind::count, false, true}, {"read_bytes", Kind::count, false, true},
			{"written_bytes", Kind::count, false, true}, {"expires_ms", Kind::instant, false, true},
			{"revision", Kind::count, false, true}, {"data", Kind::dynamic, false, true}};
		constexpr Field diagnostics[]{{"kind", Kind::text, true}, {"identity", Kind::text, true},
			{"name", Kind::text, true, true}, {"collection", Kind::text, true}, {"scope", Kind::text, true},
			{"fallback", Kind::text, true}, {"reason", Kind::text, true}, {"catalog_revision", Kind::text, false, true},
			{"class", Kind::text, true, true}, {"attempts", Kind::text, true, true}, {"count", Kind::count},
			{"first_seen", Kind::instant}, {"last_seen", Kind::instant}};
		constexpr Dataset catalog[]{{"codex", Source::reference, Access::catalog, codex},
			{"incidents", Source::incidents, Access::history, incidents}, {"logs", Source::logs, Access::history, logs},
			{"captures", Source::captures, Access::history, captures},
			{"diagnostics", Source::diagnostics, Access::inventory, diagnostics},
			{"items", Source::reference, Access::catalog, codex},
			{"enemies", Source::reference, Access::catalog, enemies},
			{"drops", Source::reference, Access::catalog, drops},
			{"recipes", Source::recipes, Access::catalog, recipes},
			{"ingredients", Source::recipes, Access::catalog, ingredients},
			{"player", Source::player, Access::inventory, profile},
			{"inventory", Source::player, Access::inventory, inventory},
			{"equipment", Source::player, Access::equipment, equipment},
			{"instances", Source::gear, Access::instances, instances},
			{"configs", Source::gear, Access::instances, configs},
			{"equipment_choices", Source::gear, Access::instances, equipment_choices},
			{"components", Source::collection, Access::personal, components},
			{"arsenal", Source::collection, Access::personal, arsenal},
			{"mastery", Source::collection, Access::equipment, arsenal},
			{"mods", Source::reference, Access::catalog, mods}, {"market", Source::market, Access::catalog, market},
			{"relics", Source::market, Access::catalog, relics}, {"rewards", Source::market, Access::catalog, rewards},
			{"overframe", Source::overframe, Access::catalog, overframe},
			{"fissures", Source::world, Access::catalog, fissures}, {"cycles", Source::world, Access::catalog, cycles},
			{"events", Source::world, Access::catalog, cycles}, {"circuit", Source::world, Access::catalog, circuit},
			{"world", Source::world, Access::catalog, world},
			{"announcements", Source::world, Access::catalog, notices, "Events"},
			{"alerts", Source::world, Access::catalog, alerts, "Alerts"},
			{"invasions", Source::world, Access::catalog, invasions, "Invasions"},
			{"sorties", Source::world, Access::catalog, sorties, "Sorties"},
			{"lite-sorties", Source::world, Access::catalog, sorties, "LiteSorties"},
			{"archimedea", Source::world, Access::catalog, conquests, "Conquests"},
			{"archimedea-personal", Source::world, Access::inventory, personal_conquests, "Conquests"},
			{"archimedea-loadouts", Source::world, Access::inventory, loadouts, "Conquests"},
			{"voidstorms", Source::world, Access::catalog, storms, "VoidStorms"},
			{"calendar", Source::world, Access::catalog, days, "KnownCalendarSeasons"},
			{"baro", Source::world, Access::catalog, trader, "VoidTraders"},
			{"baro-items", Source::world, Access::catalog, offers, "VoidTraders"},
			{"trader-items", Source::world, Access::catalog, offers},
			{"prime-vault", Source::world, Access::catalog, resurgence, "PrimeVaultTraders"},
			{"prime-vault-items", Source::world, Access::catalog, offers, "PrimeVaultTraders"},
			{"teshin", Source::world, Access::catalog, teshin},
			{"daily-deals", Source::world, Access::catalog, deals, "DailyDeals"},
			{"flash-sales", Source::world, Access::catalog, deals, "FlashSales"},
			{"arbitration", Source::world, Access::catalog, location, "Arbitration"},
			{"syndicate-missions", Source::world, Access::catalog, location, "SyndicateMissions"},
			{"node-overrides", Source::world, Access::catalog, location, "NodeOverrides"},
			{"goals", Source::world, Access::catalog, goals, "Goals"},
			{"global-upgrades", Source::world, Access::catalog, summaries, "GlobalUpgrades"},
			{"construction-projects", Source::world, Access::catalog, location, "ConstructionProjects"},
			{"descents", Source::world, Access::catalog, summaries, "Descents"},
			{"experiment-recommended", Source::world, Access::catalog, records, "ExperimentRecommended"},
			{"featured-guilds", Source::world, Access::catalog, records, "FeaturedGuilds"},
			{"hub-events", Source::world, Access::catalog, records, "HubEvents"},
			{"in-game-market", Source::world, Access::catalog, summaries, "InGameMarket"},
			{"library", Source::world, Access::catalog, records, "LibraryInfo"},
			{"pvp-active-tournaments", Source::world, Access::catalog, records, "PVPActiveTournaments"},
			{"pvp-alternative-modes", Source::world, Access::catalog, records, "PVPAlternativeModes"},
			{"pvp-challenges", Source::world, Access::catalog, records, "PVPChallengeInstances"},
			{"persistent-enemies", Source::world, Access::catalog, records, "PersistentEnemies"},
			{"prime-access", Source::world, Access::catalog, records, "PrimeAccessAvailability"},
			{"prime-token", Source::world, Access::catalog, records, "PrimeTokenAvailability"},
			{"prime-vault-availabilities", Source::world, Access::catalog, records, "PrimeVaultAvailabilities"},
			{"project-pct", Source::world, Access::catalog, records, "ProjectPct"},
			{"season-info", Source::world, Access::catalog, records, "SeasonInfo"},
			{"sku-sales", Source::world, Access::catalog, records, "SkuSales"},
			{"twitch-promos", Source::world, Access::catalog, records, "TwitchPromos"},
			{"meta", Source::world, Access::catalog, records}};
	} // namespace

	std::span<Dataset const> datasets()
	{
		return catalog;
	}

	Dataset const* dataset(std::string_view key)
	{
		for (auto& table : catalog)
			if (table.name == key) return &table;
		return nullptr;
	}

	// Query shorthand is local to a dataset. Explicit column names and
	// case-sensitive document paths retain their exact wire spelling.
	std::string_view Dataset::predicate(std::string_view key) const
	{
		if (key.empty() || key.contains('.') || field(key)) return key;
		if (source == Source::reference)
		{
			if (name == "items" || name == "codex")
			{
				if (key == "masteryreq") return "mastery";
				if (key == "ingredients") return "ingredients_count";
				if (key == "secretingredients") return "secret_ingredients_count";
				if (key == "num") return "result_count";
			}
			if (name == "mods" && key == "fusionlimit") return "max_rank";
			if (name == "enemies" && key == "dropcount") return "drops";
			// Legacy camelCase export keys otherwise differ only by separators.
			for (auto& column : fields)
				if (column.name.contains('_') &&
					std::ranges::equal(key, column.name | std::views::filter([](char c) { return c != '_'; })))
					return column.name;
			return key;
		}
		if (source != Source::world) return key;
		if (name == "archimedea-personal")
		{
			if (key == "warframe" || key == "warframes") return "suits";
			if (key == "primary") return "primaries";
			if (key == "secondary") return "secondaries";
			if (key == "melee") return "melees";
		}
		if (name == "archimedea" || name == "archimedea-personal")
		{
			if (key == "archimedea_kind") return "archimedea";
			if (key == "mission") return "stages";
			if (key == "deviation") return "deviations";
			if (key == "risk") return "risks";
			if (key == "elite_risk") return "elite_risks";
			if (key == "personal_modifier" || key == "modifier") return "personal_modifiers";
			if (key == "mission_detail") return "mission_details";
			if (key == "modifier_detail") return "modifier_details";
		}
		if (name == "archimedea-loadouts")
		{
			if (key == "loadout_status") return "status";
			if (key == "loadout_seed") return "effective_seed";
		}
		if (key == "boss" && (name == "sorties" || name == "lite-sorties")) return "name";
		if (key == "sides" && name == "invasions") return "name";
		if (key == "character" && name == "baro") return "name";
		if (key == "steel_essence" && name == "teshin") return "cost";
		if (key == "location" && field("node")) return "node";
		if (key == "start" || key == "window_start") return "starts_ms";
		if (key == "end" || key == "window_end" || key == "expiry") return "expiry_ms";
		return key;
	}

	std::optional<std::vector<Order>> Dataset::order(std::string_view spec, bool descending) const
	{
		if (descending && (spec.empty() || spec.starts_with('-') || spec.contains(','))) return {};
		if (spec.empty())
		{
			if (name == "player") spec = "type,name";
			else if (source == Source::reference) spec = name == "drops" ? "item,enemy" : "name";
		}
		std::vector<Order> keys;
		while (!spec.empty())
		{
			auto pos = spec.find(',');
			auto key = spec.substr(0, pos);
			bool reverse = key.starts_with('-');
			if (reverse) key.remove_prefix(1);
			auto* column = field(key);
			if (!column && source == Source::reference)
			{
				std::string normalized(key);
				for (auto& c : normalized)
					if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
				column = field(predicate(normalized));
			}
			if ((!column && !path(key)) || keys.size() >= 4) return {};
			// Dynamic columns are bound to actual indices by the service scan.
			auto index = column ? unsigned(column - fields.data()) : unsigned(fields.size() + keys.size());
			if (std::ranges::find(keys, index, &Order::index) != keys.end()) return {};
			keys.emplace_back(index, descending || reverse);
			if (pos == spec.npos) break;
			spec.remove_prefix(pos + 1);
			if (spec.empty()) return {};
		}
		return keys;
	}

	std::optional<std::uint64_t> timestamp(std::string_view value)
	{
		google::protobuf::Timestamp time;
		using google::protobuf::util::TimeUtil;
		if (!TimeUtil::FromString(value, &time) || time.seconds() < 0) return {};
		return TimeUtil::TimestampToMilliseconds(time);
	}

	std::string_view name(Kind type)
	{
		switch (type)
		{
		case Kind::text: return "text";
		case Kind::count: return "count";
		case Kind::instant: return "timestamp_ms";
		case Kind::integer: return "integer";
		case Kind::number: return "number";
		case Kind::flag: return "boolean";
		case Kind::dynamic: return "dynamic";
		}
		std::unreachable();
	}

	std::string_view prerequisite(Access access)
	{
		switch (access)
		{
		case Access::catalog: return "catalog";
		case Access::history: return "private service records";
		case Access::personal: return "optional player data";
		case Access::inventory: return "observed inventory";
		case Access::equipment: return "observed equipment";
		case Access::instances: return "observed item instances";
		}
		std::unreachable();
	}
} // namespace retinue::service::query
