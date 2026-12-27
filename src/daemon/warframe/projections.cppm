module;
#include <cstdint>
#include <array>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <uv.h>

export module retinue.daemon.warframe.projections;
export import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.compute;
import retinue.daemon.http;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.world;

export namespace retinue::service
{
	struct Stock
	{
		// One pin per source revision, including a baseline shared by many
		// native updates. Only the checked compressed representation survives.
		class Source
		{
			mutable std::once_flag checked_;
			mutable std::string bytes_;
			std::string validate() const;

		public:
			explicit Source(std::string bytes);
			std::string const& packed() const;
			std::string unpack() const;
		};

		struct Facts
		{
			unsigned owned;
			std::uint64_t xp;
			bool subsumed, incarnon, shards;
		};
		using Equipment = std::map<std::string, Facts, std::less<>>;
		struct Upgrades
		{
			Cursor cursor;
			std::map<std::string, ObserveStock::Upgrade, std::less<>> rows;
			static std::string key(std::string const& path, std::optional<unsigned> rank)
			{
				return path + "#" + (rank ? std::to_string(*rank) : "?");
			}
		};
		struct Instances
		{
			Cursor cursor;
			std::map<std::string, GearInstance, std::less<>> rows;
		};
		std::uint64_t ingredient_count(std::string_view id) const;
		std::map<std::string, std::uint64_t, std::less<>> counts;
		std::uint64_t baseline{};
		Cursor cursor;
		std::shared_ptr<Equipment const> equipment;
		std::shared_ptr<Instances const> instances;
		std::shared_ptr<Upgrades const> upgrades;
		std::shared_ptr<PlayerProfile const> profile;
		std::shared_ptr<Source const> http, native;
		std::uint64_t observed_at_ms{};
		bool offline{};
	};

	struct RecipeTable : Recipes
	{
		// Query-only facts in source order, outside the Foundry wire projection.
		struct Details
		{
			std::optional<double> build_time, build_price, skip_build_time_price, result_count;
			std::optional<std::string> consume_on_use;
			std::uint64_t ingredients_count{};
			std::optional<std::uint64_t> secret_ingredients_count;
		};
		std::vector<Details> details;
		RecipeTable() = default;
		RecipeTable(RecipeTable const&) = delete;
		RecipeTable& operator=(RecipeTable const&) = delete;
		std::uint64_t revision{};
		// Borrow only from the finished immutable items and materials arrays.
		std::map<std::string_view, std::string_view, std::less<>> outputs;
		std::multimap<std::string_view, std::string_view, std::less<>> blueprints;
		std::set<std::string_view, std::less<>> ingredients;
	};
	using Catalog = std::shared_ptr<RecipeTable const>;
	Result<Catalog> parse_catalog(std::string const&, compute::Team&);

	class RecipeSource
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		RecipeSource();
		~RecipeSource();
		void start(uv_loop_t&, Jobs&, PublicExports&, std::string);
		compute::Product<Catalog> revalidate(
			compute::Graph&, compute::Product<ExportIndex>, std::function<void()> recipes);
		compute::Product<Catalog> acquire(compute::Graph&);
		void expire();
		void stop();
	};

	class Projections
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		using Send = PublishPage;
		Projections();
		~Projections();
		void start(uv_loop_t&, Jobs&, Reads&, RecipeSource&, std::uint64_t, Send, std::string, std::function<void()>,
			std::function<void(char const*)>);
		void stop();
		void watch(std::uint64_t, Cursor);
		void watch(std::uint64_t, WatchPlayer);
		std::expected<StockReceipt, Fault> observe(ObserveStock);
		std::shared_ptr<Stock const> stock() const;
		void demand(bool game, bool desktop);
		void request_inventory();
		bool restoring() const;
		bool storage_failed() const;
		std::shared_ptr<Stock const> inventory() const;
		void sources(std::string);
		struct Sources
		{
			Cursor cursor;
			std::shared_ptr<std::string const> data;
		};
		Sources sources() const;
		void cancel(std::uint64_t);
		void recipes_changed();
		void withdraw();
		void expire();
	};
	void query_player(Reads&, std::uint64_t, ReadDataset, Projections const&, RecipeSource&, std::uint64_t,
		World const&, PublicExports&, ItemSource&);
	// Preserve source order for deterministic equipment draws. The aggregated
	// stock index is sorted by item and cannot reproduce inventory order.
	using OwnedGear = std::array<std::vector<std::string>, 4>;
	std::optional<OwnedGear> ordered_gear(Stock const&);
	using ActiveConfigs = std::map<std::string, std::set<unsigned>, std::less<>>;
	std::optional<ActiveConfigs> active_configs(Stock const&);
} // namespace retinue::service

namespace retinue::service
{
	struct PlayerNames
	{
		AssetNamesPin nodes, official, community;
		std::string_view resolve(std::string_view id, bool mission) const;
	};
	Answer player_records(
		compute::Team&, ReadDataset const&, Stock const&, Projections::Sources const&, PlayerNames const&);
	Answer player_projection(compute::Team&, DatasetPage, WatchPlayer::View, Stock const*, std::string_view);
	struct Page
	{
		Cursor cursor;
		Catalog catalog;
		std::shared_ptr<std::vector<std::uint64_t> const> counts;
		Payload baseline, delta;
		Cursor base;
	};
	Result<Page> project(Catalog, Cursor, std::shared_ptr<Stock const> const&, Page const*, compute::Team&);
} // namespace retinue::service
