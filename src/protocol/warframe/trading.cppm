module;
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.protocol.warframe.trading;
export import retinue.protocol.common;

export namespace retinue::service
{
	enum class AppraisalScope
	{
		stacks = 1,
		sets,
		mastery,
		upgrades
	};
	struct ReadAppraisals
	{
		Cursor arsenal;
		AppraisalScope scope;
		std::string focus{};
	};
	struct Appraisals
	{
		struct Component
		{
			std::string item, slug, name, image;
			unsigned required;
			std::uint64_t owned;
		};
		struct Row
		{
			std::string item, slug, name;
			unsigned ducats{};
			std::optional<std::uint64_t> platinum;
			unsigned valid_for_ms{};
			std::optional<bool> mastered, vaulted;
			std::optional<std::uint64_t> sets;
			std::string subtype{}, image{};
			std::optional<unsigned> bid{};
			std::vector<Component> components{};
		};
		Cursor arsenal;
		AppraisalScope scope;
		std::vector<Row> items;
	};
	struct ReadKiosk
	{
	};
	struct MarketVariant
	{
		std::optional<unsigned> rank, charges, amber_stars, cyan_stars;
		std::string subtype;
		bool operator==(MarketVariant const&) const = default;
		bool valid() const
		{
			return rank.value_or(0) <= 100 && charges.value_or(0) <= 1000000 && amber_stars.value_or(0) <= 100 &&
			       cyan_stars.value_or(0) <= 100 && subtype.size() <= 128 &&
			       subtype.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
			           std::string::npos;
		}
	};
	struct ReadMarketItems
	{
		static constexpr unsigned limit = 128;
		std::vector<std::string> item_ids;
	};
	struct ListingInfo
	{
		std::string item_id, name, image;
		MarketVariant limits;
		std::vector<std::string> subtypes;
		bool bulk_tradable{};
		bool operator==(ListingInfo const&) const = default;
	};
	enum class OrderCategory
	{
		misc,
		parts,
		sets,
		mods,
		arcanes,
		relics
	};
	struct MarketItems
	{
		struct Entry
		{
			std::string slug;
			ListingInfo item;
			OrderCategory category{};
			std::optional<std::uint64_t> owned{};
			std::vector<std::uint64_t> by_rank{};
		};
		Cursor cursor;
		std::vector<Entry> entries;
	};
	struct PublicBook
	{
		struct Offer
		{
			std::string user, status;
			unsigned platinum{}, quantity{}, per_trade{};
			MarketVariant variant;
		};
		ListingInfo item;
		std::vector<Offer> sell, buy;
	};
	struct ReadQuote
	{
		std::string slug;
		bool prefetch{};
		std::optional<MarketVariant> book{};
		std::string component{};
		bool refresh{};
		std::optional<unsigned> summary_ttl{};
	};
	struct QuoteSummary
	{
		std::uint64_t quoted_at{};
		std::optional<unsigned> bid{};
		unsigned sellers{}, buyers{};
		bool cached{};
	};
	struct Sale
	{
		std::string slug;
		std::optional<unsigned> platinum;
		unsigned valid_for_ms;
		std::shared_ptr<PublicBook const> book{};
		std::string component{};
		std::optional<QuoteSummary> summary{};
	};
	struct ReadParts
	{
		std::vector<std::string> labels;
		bool fetch_prices{};
	};
	struct Parts
	{
		struct Component
		{
			std::string slug, name, image;
			unsigned required;
			std::uint64_t owned;
		};
		struct Match
		{
			std::string label, slug, name, set_slug;
			unsigned ducats{};
			std::optional<bool> crafted;
			std::vector<Component> components;
			std::optional<Sale> part, set_price;
			bool vaulted{};
		};
		std::vector<Match> items;
		bool needs_prices{};
		std::optional<std::uint64_t> platinum{}, ducats{}, forma_blueprints{};
	};
	struct KioskInventory
	{
		struct Badges
		{
			bool owned, mastered, subsumed;
		};
		struct Row
		{
			std::string name;
			unsigned ducats;
			std::string slug;
			std::optional<Badges> parent;
			std::optional<Sale> quote;
		};
		std::vector<Row> items;
	};
	inline bool valid_slug(std::string_view value)
	{
		return !value.empty() && value.size() <= 100 &&
		       value.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
	}
	struct ReadRelics
	{
		std::string era;
		bool fetch_prices{}, planner{}, include_unowned{};
		unsigned squad_size{4};
		std::string focus{};
	};
	struct RelicSelection
	{
		struct Reward
		{
			std::string name, slug, item, image, rarity;
			double chance{};
			std::uint64_t owned{};
			unsigned ducats{};
			std::optional<unsigned> platinum;
			bool forma{};
			std::string equipment{};
			std::optional<bool> equipment_complete{};
			std::optional<unsigned> required{};
		};
		struct Refinement
		{
			std::string item, grade;
			std::uint64_t owned{};
			std::optional<unsigned> platinum, ducats;
			std::optional<double> platinum_gain{}, ducat_gain{};
		};
		struct Row
		{
			std::string name;
			std::uint64_t owned{};
			bool vaulted{};
			std::optional<unsigned> platinum, ducats;
			std::string item, family, image;
			std::vector<Reward> rewards;
			std::vector<Refinement> refinements;
			std::optional<unsigned> valid_for_ms{};
			std::optional<bool> all_parts{}, all_equipment{};
			std::optional<unsigned> missing_for_mastery{};
		};
		std::uint64_t traces{};
		std::vector<Row> items;
		bool needs_prices{};
		bool planner{}, observed{};
	};
} // namespace retinue::service
