module;

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

export module retinue.protocol.warframe.inventory;
export import retinue.protocol.common;

export namespace retinue::service
{
	struct WatchFoundry
	{
		Cursor applied;
	};
	struct WatchPlayer
	{
		enum class View
		{
			metadata,
			hud,
			full
		};
		Cursor applied;
		View view = View::metadata;
	};
	struct PlayerProfile
	{
		std::string name, region;
		std::optional<unsigned> level;
		std::optional<std::uint64_t> credits, platinum, personal_platinum, trades, focus, endo;
		std::vector<std::string> pending;
	};
	struct WatchArsenal
	{
		Cursor applied;
	};
	struct ReadMastery
	{
		Cursor arsenal;
	};
	struct MasterySummary
	{
		struct Chart
		{
			unsigned normal{}, steel{}, junctions{}, steel_junctions{};
			std::optional<unsigned> nodes_total, junctions_total;
			std::uint64_t version{};
		};
		struct Rank
		{
			std::uint64_t current, required;
		};
		Cursor arsenal;
		std::optional<Chart> chart{};
		std::optional<unsigned> railjack{}, duviri{};
		std::optional<Rank> rank{};
	};
	struct Arsenal
	{
		struct Component
		{
			std::string id, name, image, slug;
			unsigned required{};
			std::uint64_t owned{}, blueprints{};
			unsigned allocated{};
			std::vector<std::string> recipes{};
			double relic_probability{};
			bool tradable{}, relic_drop{};
		};
		struct Item
		{
			std::string id, name, category, type, image;
			bool prime{};
			std::optional<bool> vaulted;
			unsigned mastery{}, rank_limit{}, mastery_per_rank{}, owned{}, rank{};
			bool subsumed{}, pending{}, ingredient{}, incarnon{}, shards{};
			std::vector<Component> components;
			std::uint64_t complete_sets{};
			double relic_probability{};
		};
		struct Stack
		{
			std::string id, name, category, image, slug;
			std::uint64_t owned{};
		};
		Cursor cursor;
		std::string version;
		bool observed{}, equipment_observed{};
		std::optional<PlayerProfile> profile;
		std::vector<Item> items;
		std::vector<Stack> stacks;
		Cursor upgrades{}, instances{};
		std::uint64_t offline_at_ms{};
	};
	struct UpgradeKey
	{
		std::string item;
		std::optional<unsigned> rank;
		bool arcane{};
		bool operator==(UpgradeKey const&) const = default;
	};
	struct ReadUpgradeCards
	{
		std::vector<UpgradeKey> keys;
	};
	struct UpgradeCards
	{
		struct Card
		{
			UpgradeKey key;
			std::string name, rarity, compatibility, image, polarity;
			std::optional<unsigned> limit;
			std::string effects, variant;
		};
		std::vector<Card> cards;
	};
	struct ReadUpgrades
	{
		Cursor expected;
		bool arcanes{};
		bool operator==(ReadUpgrades const&) const = default;
	};
	struct UpgradeInventory
	{
		struct Row
		{
			std::string id, item, name, image;
			std::uint64_t owned{};
			std::optional<unsigned> rank, limit;
			std::vector<std::string> equipped_in;
		};
		Cursor cursor;
		bool arcanes{}, loadouts_observed{};
		std::vector<Row> items;
	};
	struct GearInstance
	{
		struct Polarity
		{
			unsigned slot;
			std::string value;
		};
		struct Upgrade
		{
			unsigned slot;
			std::string item;
			std::optional<unsigned> rank;
			std::string instance;
		};
		struct Config
		{
			unsigned index{};
			std::string name;
			std::vector<Upgrade> upgrades;
			std::vector<std::string> abilities;
			std::optional<unsigned> replaced_slot{};
		};
		std::string id, item, collection, name;
		std::uint64_t xp{};
		unsigned forma{}, features{};
		std::vector<Polarity> overrides;
		std::vector<Config> configs;
		std::vector<std::string> shards;
		std::string evolutions;
	};
	struct ReadGear
	{
		Cursor expected;
		std::string instance;
		std::optional<unsigned> snapshot;
	};
	struct GearDetail
	{
		struct Slot
		{
			std::string id;
			unsigned position;
			std::string role, polarity;
			bool unlocked, planner;
		};
		Cursor cursor;
		GearInstance gear;
		std::string name, layout, image;
		unsigned capacity{};
		std::vector<Slot> slots;
		std::string baseline, member_id, member;
	};
	struct ObserveStock
	{
		struct Count
		{
			std::string item;
			std::uint64_t owned;
		};
		std::uint64_t sequence;
		std::uint32_t part;
		bool more;
		std::vector<Count> counts;
		struct Equipment
		{
			std::string item;
			unsigned owned;
			std::uint64_t xp;
			bool subsumed;
			bool incarnon{}, shards{};
		};
		std::uint64_t baseline{};
		std::vector<Equipment> equipment{};
		std::optional<PlayerProfile> profile{};
		bool has_instances{};
		std::vector<GearInstance> instances{};
		struct Upgrade
		{
			std::string item;
			std::optional<unsigned> rank;
			std::uint64_t owned;
		};
		bool has_upgrades{};
		std::vector<Upgrade> upgrades{};
		std::string inventory_source{}, native_source{};
	};
	struct StockReceipt
	{
		std::uint64_t sequence;
		std::uint32_t part;
		bool published;
	};

	struct Recipes
	{
		struct Ingredient
		{
			std::uint32_t index, required;
		};
		struct Recipe
		{
			std::string id, result;
			std::vector<Ingredient> parts;
		};
		std::vector<std::string> materials;
		std::vector<Recipe> items;
	};

	struct Foundry
	{
		struct Balance
		{
			std::uint32_t index;
			std::uint64_t owned;
		};
		Cursor cursor;
		std::optional<Cursor> base;
		bool observed;
		std::shared_ptr<Recipes const> catalog;
		std::vector<Balance> balances;
		std::optional<std::uint32_t> covered{};
		std::uint64_t offline_at_ms{};
	};

	// Only grant the next credit after validating the entire update. Missing
	// input and an observation of an empty inventory are different states.
	struct FoundryView
	{
		Cursor cursor;
		std::shared_ptr<Recipes const> catalog;
		std::optional<std::vector<std::uint64_t>> counts;
		std::optional<std::uint32_t> covered;
		std::uint64_t offline_at_ms{};

		Status apply(Foundry const& data)
		{
			if (!data.cursor.epoch || !data.cursor.revision ||
				(!data.observed && (!data.balances.empty() || data.offline_at_ms)))
				return fail(Errc::decode, "invalid foundry projection");
			if (data.base)
			{
				if (data.catalog || !catalog || !counts || !data.observed || *data.base != cursor ||
					data.cursor.epoch != cursor.epoch || data.cursor.revision <= cursor.revision)
					return fail(Errc::decode, "foundry cursor gap");
			}
			else if (!data.catalog) return fail(Errc::decode, "missing foundry catalog");
			auto& recipes = data.base ? catalog : data.catalog;
			if (recipes->items.empty() || data.observed != data.covered.has_value() ||
				(data.covered && *data.covered > recipes->items.size()))
				return fail(Errc::decode, "invalid ingredient coverage");
			auto size = recipes->materials.size();
			std::optional<std::uint32_t> last;
			for (auto row : data.balances)
			{
				if (row.index >= size || (last && row.index <= *last))
					return fail(Errc::decode, "invalid foundry balance");
				last = row.index;
			}
			if (!data.base)
			{
				catalog = data.catalog;
				if (data.observed) counts.emplace(size);
				else counts.reset();
			}
			for (auto row : data.balances) (*counts)[row.index] = row.owned;
			covered = data.covered;
			offline_at_ms = data.offline_at_ms;
			cursor = data.cursor;
			return {};
		}
	};
} // namespace retinue::service
