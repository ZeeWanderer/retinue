module;
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <uv.h>

export module retinue.daemon.warframe.market;
export import retinue.operations;
import retinue.daemon.warframe.projections;
import retinue.daemon.warframe.collection;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.http;
import retinue.daemon.reads;
import retinue.daemon.warframe.catalog;

export namespace retinue::service
{
	class Market
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		using Query =
			std::variant<ReadRelics, ReadKiosk, ReadQuote, ReadMarketItems, ReadParts, ReadDataset, ReadAppraisals>;
		using Report = std::function<void(ReportHealth)>;
		using Send = std::function<void(std::uint64_t, Answer)>;
		Market();
		~Market();
		bool start(uv_loop_t&, Jobs&, Http&, Reads&, ItemSource&, Projections const&, Collection const&, RecipeSource&,
			std::uint64_t, Send, std::string, Report);
		void read(std::uint64_t, Query);
		void invalidate(KnowledgeSource);
		void cancel(std::uint64_t);
		void tick();
		ServiceStatus::Market status() const;
		void player_changed();
		void stop(std::move_only_function<void()> drained);
	};
} // namespace retinue::service

namespace retinue::service
{
	struct Listing
	{
		std::string path, name, image;
		unsigned ducats, mastery;
		bool set;
		std::string id;
		bool vaulted{};
		MarketVariant limits{};
		std::vector<std::string> subtypes{};
		std::string component_icon{};
		bool bulk_tradable{};
		OrderCategory category{};
		std::vector<std::string> tags{};
		bool has_ducats{};
		unsigned ordinal{};

		ListingInfo describe() const
		{
			return {id, name, image, limits, subtypes, bulk_tradable};
		}
		std::string const& component_image() const
		{
			return component_icon.empty() ? image : component_icon;
		}
	};
	using Listings = std::map<std::string, Listing, std::less<>>;
	using Items = std::shared_ptr<Listings const>;
	using Reward = RelicSelection::Reward;
	struct Variant
	{
		std::string name, era, family, grade, image;
		bool vaulted{};
		std::vector<Reward> rewards;
		std::string group() const
		{
			return name.substr(0, name.size() - grade.size()) + "Relic";
		}
	};
	struct RelicTable
	{
		std::map<std::string, Variant, std::less<>> variants;
		std::map<std::string, std::vector<std::string>, std::less<>> families;
	};
	using RelicIndex = std::shared_ptr<RelicTable const>;
	struct RelicSources
	{
		std::uint64_t listings{}, variants{}, drops{}, prior{};
		bool operator==(RelicSources const&) const = default;
	};
	struct RelicCatalog
	{
		RelicIndex entries;
		unsigned missing{}, unrepaired{}, remaining{};
		RelicSources sources;
	};
	struct Quote
	{
		std::optional<unsigned> platinum;
		std::uint64_t until;
		QuoteSummary summary{};
		std::uint64_t revision{};
		unsigned lifetime() const
		{
			return platinum ? 60000 : 15000;
		}
	};
	using Prices = std::map<std::string, Quote, std::less<>>;
	struct MarketObservation
	{
		std::shared_ptr<std::string const> raw;
		std::uint64_t source{}, observed{};
		std::shared_ptr<Prices> prices;
	};
	struct MarketArchive
	{
		std::string path;
		MarketObservation read() const;
		bool catalog(MarketObservation const&, bool unchanged) const;
		bool price(std::uint64_t source, std::string const& key, Quote const&) const;
	};
	std::uint64_t market_time();
	std::optional<std::string> query_suffix(Listing const&, MarketVariant const&);
	struct PriceRequest
	{
		std::string slug, suffix{};
		std::string key() const
		{
			return slug + suffix;
		}
		bool operator==(PriceRequest const&) const = default;
	};
	using PriceRequests = std::vector<PriceRequest>;
	struct Projection
	{
		Answer page;
		PriceRequests missing;
		bool needs_relics{};
	};
	struct MarketSource
	{
		Items items;
		std::shared_ptr<std::string const> raw;
		std::shared_ptr<Prices const> quotes;
		std::uint64_t stale_observed_ms{};
	};
	Answer query_market(compute::Team&, ReadDataset const&, Cursor, MarketSource const&, RelicIndex const&);
	MarketItems describe_listings(ReadMarketItems const&, Cursor, Listings const&, Stock const*);
	Result<Items> index_listings(std::string const&);
	Result<RelicCatalog> index_relics(std::string const&, Listings const&);
	RelicCatalog repair(RelicCatalog const&, Listings const&, std::string const&, std::string const&);
	// The source pins own every borrowed path and row. Build the parts vector to
	// completion before indexing its addresses. Neither stock nor quotes are cached here.
	struct IdentityGraph
	{
		using Row = Listings::value_type;
		struct Part
		{
			Row const* item;
			Row const* parent;
			std::string_view built;
			unsigned required;
			bool primary;
		};
		Items items;
		Catalog recipes;
		std::vector<Part> parts;
		std::map<Row const*, std::vector<Part const*>> families;
		std::map<std::string, Part const*, std::less<>> names;
		std::map<std::string_view, Part const*, std::less<>> slugs, paths;
		std::map<std::string_view, Row const*, std::less<>> roots;
		Part const* component(std::string_view path) const;
	};
	using Identities = std::shared_ptr<IdentityGraph const>;
	Projection recommend(
		RelicIndex const&, Stock const*, Prices const&, ReadRelics const&, std::uint64_t, Identities const&);
	Result<Identities> identify(Items, Catalog);
	Projection appraise(
		IdentityGraph const&, Stock const&, Arsenal const&, Prices const&, ReadAppraisals const&, std::uint64_t);
	Status reward_progress(IdentityGraph const&, Stock const&, RelicSelection::Row&);
	Projection project_items(Identities const&, Stock const&, Prices const&, ReadParts const*, std::uint64_t,
		ItemPin const&, RelicIndex const&);
	Result<PublicBook> order_book(std::string const&, Listing const&);
} // namespace retinue::service
