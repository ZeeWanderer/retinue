module;
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module retinue.poe2.companion.preferences;
export import retinue.game_input;
export import retinue.operations;

export namespace retinue::poe2::companion
{
	namespace trade = service::trade;
	enum class Panel
	{
		hidden,
		evaluate,
		inspect,
		market,
		library,
		notebook,
		settings,
		stash,
		commands,
		mini,
		recap_mini,
		recap_full
	};
	constexpr bool is_recap(Panel p)
	{
		return p == Panel::recap_mini || p == Panel::recap_full;
	}
	using WindowPositions = std::map<Panel, std::array<double, 2>>;

	enum class Shortcut : unsigned
	{
		evaluate,
		inspect,
		market,
		notes,
		stash,
		commands,
		trade_switch,
		previous,
		next,
		discard,
		locate,
		finish,
		wait,
		invite,
		visit,
		request,
		gone,
		close,
		hud,
		preset
	};

	inline constexpr std::array shortcut_titles{"Evaluate", "Inspect", "Market", "Notes", "Stash", "Commands",
		"Switch direction", "Previous offer", "Next offer", "Dismiss offer", "Locate stash item", "Mark done",
		"Wait reply", "Invite", "Visit hideout", "Trade request", "Sold reply"};
	static_assert(shortcut_titles.size() == unsigned(Shortcut::close));
	inline constexpr std::array function_keys{5u, 6u, 7u, 8u, 10u, 11u, 12u};
	session::Chord canonical(session::Chord key);
	std::string key_name(session::Chord key);

	enum class Profile
	{
		quick,
		broad,
		base,
		exact,
		custom
	};
	struct ProfileId
	{
		Profile kind{};
		unsigned id{};
		bool operator==(ProfileId const&) const = default;
	};
	inline constexpr std::array categories{"nonunique", "unique", "base", "unmodifiable", "relic-flask"};
	inline constexpr std::array category_names{
		"Non-unique", "Unique", "Crafting base", "Unmodifiable", "Relics and flasks"};
	inline constexpr std::array sections{"explicit", "implicit", "pseudo", "fractured", "desecrated", "crafted",
		"enchant", "augment", "skill", "sanctum"};
	struct Rule
	{
		ProfileId key;
		std::string name;
		std::array<bool, categories.size()> applies;
		int lower{}, upper{50};
		bool copy{};
		std::vector<std::string> types;
		std::uint64_t id() const
		{
			return (std::uint64_t(key.kind) << 32) | key.id;
		}
		bool custom() const
		{
			return key.kind == Profile::custom;
		}
		bool operator==(Rule const&) const = default;
	};
	struct Profiles
	{
		std::vector<Rule> rules{
			{{Profile::base}, "Crafting Base", {false, false, true}, 0, 50, false, {"implicit", "fractured", "skill"}},
			{{Profile::quick}, "Quick Price", {true, false, true}, 0, 50, false, {}},
			{{Profile::exact}, "Exact Match", {false, true, false, true, true}, 0, 50, false, {}},
			{{Profile::broad}, "Broad (-10%)", {true, true, true, true, true}, -10, 50, true, {}}};
		std::array<ProfileId, categories.size()> defaults{
			{{Profile::quick}, {Profile::exact}, {Profile::base}, {Profile::exact}, {Profile::exact}}};
		unsigned next_id{1};
		bool show_hidden{};
		bool operator==(Profiles const&) const = default;
		Rule const* find(ProfileId) const;
		void repair();
		std::vector<trade::Recipe> recipes() const;
		static unsigned category(std::string_view);
		std::string problem() const;
	};

	struct Hazard
	{
		const char* id;
		const char* label;
		unsigned group;
	};
	inline constexpr std::array hazard_groups{"Suggested", "Offence", "Defence", "Hazards"};
	inline constexpr std::array<Hazard, 32> hazards{{
		{"MapPlayerMaximumResists", "Lower maximum player resistances", 0},
		{"MapMonsterCritIncrease", "Monster critical chance and damage", 0},
		{"MapMonsterDamageAsChaos", "Extra chaos damage", 0},
		{"MapMonsterDamageAsCold", "Extra cold damage", 0},
		{"MapMonsterDamageAsFire", "Extra fire damage", 0},
		{"MapMonsterDamageAsLightning", "Extra lightning damage", 0},
		{"MapMonstersElementalPenetration", "Elemental resistance penetration", 0},
		{"MapMonsterDamageIncrease", "Monster damage", 1},
		{"MapMonsterSpeedIncrease", "Monster attack, cast and movement speed", 1},
		{"MapMonsterAccuracy", "Monster accuracy", 1},
		{"MapMonsterArmourBreak", "Armour break", 1},
		{"MapMonsterBleeding", "Bleeding", 1},
		{"MapMonsterPoisoning", "Poison", 1},
		{"MapMonsterElementAilmentChance", "Elemental ailment chance", 1},
		{"MapMonsterStunBuildup", "Stun buildup", 1},
		{"MapMonsterLifeIncrease", "Monster life", 2},
		{"MapMonsterArmoured", "Monster armour", 2},
		{"MapMonsterEnergyShield", "Monster energy shield", 2},
		{"MapMonsterEvasive", "Monster evasion", 2},
		{"MapMonsterElementalResistances", "Monster elemental resistances", 2},
		{"MapMonsterStunAilmentThreshold", "Monster stun and ailment thresholds", 2},
		{"MapMonstersBaseSelfCriticalMultiplier", "Reduced critical damage taken", 2},
		{"MapMonstersCurseEffectOnSelf", "Reduced effect of curses", 2},
		{"MapPlayerCooldownRecovery", "Slower cooldown recovery", 3},
		{"MapPlayerFlaskChargeGain", "Reduced flask charges gained", 3},
		{"MapPlayerRecoveryRate", "Slower life and energy shield recovery", 3},
		{"MapPlayerElementalWeakness", "Elemental Weakness zones", 3},
		{"MapPlayerEnfeeble", "Enfeeble zones", 3},
		{"MapPlayerTemporalChains", "Temporal Chains zones", 3},
		{"MapSpreadBurningGround", "Burning ground", 3},
		{"MapSpreadChilledGround", "Chilled ground", 3},
		{"MapSpreadShockedGround", "Shocked ground", 3},
	}};

	enum class Tip
	{
		inventory,
		waystone,
		market,
		price,
		dps
	};
	using Completed = std::array<bool, 5>;

	enum class ReplyGroup
	{
		quick,
		incoming,
		outgoing
	};
	inline constexpr std::array quick_labels{"Wait", "Interested?", "Sold", "Thanks"};
	struct Replies
	{
		std::array<std::vector<std::string>, 3> groups{
			{{"I'm in {area}. Can you wait a moment?", "Still interested in {itemname} for {price}?",
				 "Sorry, {itemname} has sold.", "Thank you, {trader}!"},
				{}, {}}};
		auto& entries(this auto& self, ReplyGroup group)
		{
			return self.groups[unsigned(group)];
		}
		bool valid() const;
		bool operator==(Replies const&) const = default;
	};
	struct TradeWindow
	{
		std::string visibility{"with_offers"};
		bool compact{}, bottom_up{}, pinned{}, collapse{true}, party{};
		bool request_sound{true}, arrival_sound{true};
		unsigned height{30}, opacity{60}, request_volume{75}, arrival_volume{75};
		// Horizontal travel and distance from the growing edge, normalized to 16 bits.
		std::optional<std::array<unsigned, 2>> position;
		bool operator==(TradeWindow const&) const = default;
	};

	enum class SearchOption
	{
		price,
		listed,
		status
	};
	struct SearchChoice
	{
		std::string_view id, label;
	};
	// The preference menus are a subset of the provider's per-search choices.
	inline std::span<SearchChoice const> search_choices(SearchOption option)
	{
		static constexpr SearchChoice prices[]{{"", "Exalted Orb Equivalent"},
			{"exalted_divine", "Exalted or Divine Orbs"}, {"exalted", "Exalted Orb"}, {"chaos", "Chaos Orb"},
			{"annul", "Orb of Annulment"}, {"divine", "Divine Orb"}};
		static constexpr SearchChoice times[]{{"", "Any Time"}, {"3hours", "Up to 3 Hours Ago"},
			{"12hours", "Up to 12 Hours Ago"}, {"1day", "Up to a Day Ago"}, {"3days", "Up to 3 Days Ago"},
			{"1week", "Up to a Week Ago"}, {"1month", "Up to a Month Ago"}};
		static constexpr SearchChoice statuses[]{{"available", "Instant Buyout and In Person"},
			{"securable", "Instant Buyout Only"}, {"online", "In Person Trade Only"}, {"any", "Any"}};
		if (option == SearchOption::price) return prices;
		if (option == SearchOption::listed) return times;
		return statuses;
	}
	struct SearchDefaults
	{
		std::string currency, indexed, status;
		bool operator==(SearchDefaults const&) const = default;
		auto& value(this auto& self, SearchOption option)
		{
			if (option == SearchOption::price) return self.currency;
			if (option == SearchOption::listed) return self.indexed;
			return self.status;
		}
	};

	struct Settings
	{
		Replies replies;
		TradeWindow inbox;
		WindowPositions windows;
		std::string league, status{"securable"}, alerts{"off"}, language{"english"}, recap{"off"};
		SearchDefaults evaluate_defaults, market_defaults;
		trade::Draft fresh_search(Panel owner) const
		{
			auto& defaults = owner == Panel::evaluate ? evaluate_defaults : market_defaults;
			trade::Draft draft;
			draft.status = defaults.status.empty() ? status : defaults.status;
			draft.currency = defaults.currency;
			if (owner == Panel::evaluate) draft.indexed = defaults.indexed;
			draft.sort = "price";
			return draft;
		}
		double scale{1};
		bool xp{}, mini{}, corner{}, area_log{}, offers{}, outgoing{true}, wheel{}, stash_wheel{}, command_wheel{};
		std::array<session::Chord, shortcut_titles.size()> keys{{{'e', false, true}, {'q', false, true},
			{'m', false, true}, {32, false, false, true}, {'f', false, true, true}, {'q', false, true, true},
			{0xffb0, true}, {0xffb7, true}, {0xffb4, true}, {0xffae, true}, {0xffb6, true}, {0xffaa, true},
			{0xffb5, true}, {0xffb8, true}, {0xffaf, true}, {0xffb9, true}, {0xffb3, true}}};
		struct Preset
		{
			std::string name, value;
			unsigned key{};
			bool stash{};
			std::optional<unsigned> original{};
			bool operator==(Preset const& other) const
			{
				return name == other.name && value == other.value && key == other.key && stash == other.stash;
			}
		};
		struct Limit
		{
			std::optional<double> minimum, maximum;
			bool operator==(Limit const&) const = default;
		};
		std::vector<Preset> presets;
		Profiles profiles;
		std::optional<Completed> tips;
		std::map<std::string, Limit, std::less<>> warnings;
		Settings();
		bool operator==(Settings const&) const = default;
		std::string key_problem(unsigned index, session::Chord) const;
		std::string preset_problem() const;
		std::optional<bool> warning(trade::Modifier const&) const;
	};
	struct WarningSummary
	{
		std::string message;
		bool partial{};
		unsigned matches{};
	};
	WarningSummary summarize(trade::Item const&, Settings const&);
	bool waystone(trade::Item const&);
	struct WarningLine
	{
		unsigned index;
		std::string label, ranges;
		bool editable;
	};
	std::vector<WarningLine> warning_lines(trade::Item const&);
} // namespace retinue::poe2::companion
