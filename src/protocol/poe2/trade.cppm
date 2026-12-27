module;
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module retinue.protocol.poe2.trade;

export namespace retinue::service::trade
{
	inline constexpr int exchange_side_limit = 32;
	inline constexpr int listing_limit = 100;
	inline constexpr unsigned exchange_offer_limit = 2048;
	struct Bounds
	{
		std::optional<double> min;
		std::optional<double> max;
	};
	struct Filter
	{
		std::string id;
		Bounds bounds;
		std::string option;
		bool disabled{};
	};
	struct Group
	{
		std::string mode;
		std::vector<Filter> filters;
		Bounds count;
	};
	struct Draft
	{
		std::string league;
		std::string base;
		std::string name;
		std::string rarity;
		std::string status;
		std::string currency;
		std::string indexed;
		std::string sort;
		bool descending{};
		bool ungrouped{};
		Bounds price;
		Bounds level;
		std::vector<Group> groups;
		std::vector<std::string> have;
		std::vector<std::string> want;
		Bounds stock;
		std::string copied_item;
		bool omit_base{};
		std::vector<std::string> conditions;
	};
	inline constexpr unsigned url_limit = 16 * 1024;
	inline constexpr unsigned share_limit = 256 * 1024;
	struct Favorite
	{
		std::string name;
		std::string color;
		std::optional<std::uint32_t> parent;
		std::optional<Draft> draft;
	};
	using Collection = std::vector<Favorite>;
	struct Import
	{
		std::string code;
	};
	struct Export
	{
		Collection tree;
	};
	struct Recipe
	{
		std::uint32_t id{};
		int lower{}, upper{};
		std::vector<std::string> sections;
	};
	struct Inspect
	{
		std::string text;
		bool evaluate{};
		bool cached_only{};
		bool wait_for_details{};
		std::string league;
		std::vector<Recipe> recipes;
	};
	struct Catalog
	{
		std::string section;
		std::string contains;
		std::uint32_t offset{};
		std::uint32_t limit{};
		std::string league;
		std::vector<std::string> ids{};
	};
	struct Search
	{
		Draft draft;
		bool refresh{};
		bool automatic{};
	};
	struct Restore
	{
		Draft draft;
	};
	struct Page
	{
		std::uint64_t handle{};
		std::uint32_t offset{};
	};
	struct Prices
	{
		std::string league;
		std::string quote;
		std::vector<std::string> instruments;
		bool rates{};
	};
	struct Estimate
	{
		std::string league;
		std::string text;
		bool details{};
	};
	struct Option
	{
		std::string id;
		std::string label;
	};
	struct Choice
	{
		std::string id;
		std::string label;
		std::string group;
		std::string icon;
		bool numeric{};
		std::vector<Option> options;
	};
	struct Roll
	{
		double value{};
		double min{};
		double max{};
	};
	struct Modifier
	{
		std::string text;
		std::string section;
		std::string id;
		std::string resolution;
		std::optional<double> value;
		std::vector<Roll> rolls;
		std::string affix;
		std::string name;
		std::uint32_t tier{};
		std::vector<std::string> tags;
		std::uint32_t group{};
		bool selected{};
		Bounds fuzzy;
		std::uint32_t tiers{};
		std::vector<std::string> sources;
		std::uint32_t best_tier{};
		std::string warning;
		std::optional<double> warning_roll;
		std::optional<double> score;
		bool exact{};
		bool baseline{};
		std::vector<std::string> merged_into;
		std::string explicit_id{};
		Bounds all_mods;
		struct Preset
		{
			std::uint32_t id;
			bool enabled;
			Bounds bounds;
		};
		std::vector<Preset> presets;
		std::uint32_t broad_rank{};
	};
	struct Property
	{
		struct Value
		{
			unsigned start, end, kind;
		};
		std::string text;
		std::vector<Value> values{};
		std::optional<unsigned> modifier{};
	};
	struct Item
	{
		std::string base;
		std::string name;
		std::string rarity;
		std::string item_class;
		std::uint32_t level{};
		std::vector<Property> requirements;
		std::vector<Property> properties;
		std::vector<std::string> conditions;
		std::vector<Modifier> modifiers;
		std::string wiki;
		std::string instrument;
		std::vector<std::string> variants;
		std::string category;
		std::string unavailable;
		std::string ranking;
		std::string profile;
		bool base_required{};
		bool automatic{};
		bool prediction_available{};
		bool offer_exact{};
	};
	struct ExchangeOffer
	{
		std::string pay;
		double amount{};
		std::string receive;
		double lot{};
		std::uint32_t stock{};
		std::string pay_text, receive_text;
	};
	struct Listing
	{
		std::string id;
		std::string account;
		bool online{};
		std::uint64_t indexed_ms{};
		std::string method;
		std::optional<std::uint32_t> required_level, gem_level, sockets;
		std::uint32_t quality{};
		std::optional<double> dps;
		double amount{};
		std::string currency;
		std::vector<ExchangeOffer> offers;
		Item item;
		std::string icon;
		std::string whisper;
		std::vector<std::string> stat_ids;
	};
	struct Price
	{
		std::string id;
		std::string currency;
		double value{};
		std::vector<double> history;
		std::vector<std::uint64_t> timestamps;
		std::optional<double> low;
		std::optional<double> high;
		std::optional<double> confidence{};
		std::vector<std::string> suggested{}, lowering{};
	};
	struct Window
	{
		double usage{};
		std::uint64_t expires_ms{};
	};
	struct Reply
	{
		std::uint64_t revision{};
		std::string league;
		std::string status;
		std::uint64_t retry_ms{};
		std::uint64_t budget_observed_ns{};
		std::vector<Window> windows;
		std::vector<Choice> choices;
		std::optional<Item> item;
		std::uint64_t handle{};
		std::string search_id;
		std::string url;
		std::uint32_t total{};
		std::optional<std::uint32_t> next;
		std::vector<Listing> listings;
		std::optional<Draft> draft;
		std::vector<Price> prices;
		bool stale{};
		std::string share_code;
		Collection preview;
		struct Rate
		{
			std::string id;
			double factor;
		};
		std::vector<Rate> rates;
	};
	struct Link
	{
		std::variant<std::string, Draft> direction;
	};
	struct Request
	{
		std::uint64_t revision{};
		std::variant<Inspect, Catalog, Search, Restore, Page, Link, Prices, Estimate, Import, Export> operation;
	};
} // namespace retinue::service::trade
