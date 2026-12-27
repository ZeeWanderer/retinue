module;
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module retinue.protocol.warframe.stats;
export import retinue.protocol.warframe.inventory;
export import retinue.protocol.warframe.builds;

export namespace retinue::service
{
	struct ReadStats
	{
		enum class Role
		{
			automatic,
			primary = 1,
			secondary,
			frame,
			melee
		};
		struct Loadout
		{
			std::string definition;
			std::optional<unsigned> rank;
			std::vector<GearInstance::Upgrade> upgrades;
			std::string evolutions;
			std::vector<std::string> shards, abilities;
			std::optional<unsigned> replaced_slot{};
			std::map<std::string, unsigned> ability_ranks{};
			std::map<unsigned, std::string> upgrade_slots{};
			std::vector<std::string> shard_slots{};
		};
		struct Member
		{
			BuildReceipt group;
			std::string id;
		};
		struct Item
		{
			std::string selector;
			std::optional<unsigned> config;
			bool unmodded{};
		};
		struct Selection
		{
			Role role;
			std::variant<Loadout, ReadGear, Member, Item> source;
			std::string slot{};
		};
		struct Condition
		{
			std::string key;
			unsigned count;
		};
		std::vector<Selection> selections;
		unsigned armor{};
		bool bounds{};
		std::vector<Condition> effects;

		bool uses_inventory() const
		{
			for (auto& selection : selections)
			{
				if (std::holds_alternative<ReadGear>(selection.source)) return true;
				if (auto* item = std::get_if<Item>(&selection.source); item && !item->unmodded) return true;
			}
			return false;
		}
	};
	struct BuildStats
	{
		struct Binding
		{
			std::string slot, definition, instance;
			std::optional<unsigned> config;
			bool unmodded{};
		};
		enum class Mode
		{
			selected,
			inactive,
			lower,
			upper
		};
		struct Condition
		{
			std::string key;
			unsigned limit, selected;
			bool enabled, automatic{};
		};
		struct Metric
		{
			std::string name;
			double value;
		};
		struct Outcome
		{
			unsigned tier;
			double probability, raw;
			unsigned health;
		};
		struct Source
		{
			std::string key;
			std::vector<std::string> depends_on{};
			std::vector<Metric> metrics{};
		};
		struct State
		{
			Mode mode;
			std::vector<Metric> metrics;
			std::vector<Outcome> outcomes;
			std::vector<Source> sources{};
		};
		std::string target, profile, rules, source_digest;
		std::vector<std::string> excluded;
		std::vector<Condition> conditions;
		std::vector<State> states;
		std::optional<Cursor> equipment;
		std::vector<BuildReceipt> groups;
		std::vector<Binding> bindings;
		std::string selection_error;
	};
} // namespace retinue::service
