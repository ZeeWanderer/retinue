module;
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <stop_token>
#include <utility>
#include <variant>
#include <uv.h>

export module retinue.daemon.warframe.service;
import retinue.operations;
import retinue.compute;
import retinue.datasets;
import retinue.daemon.jobs;
import retinue.daemon.files;
import retinue.daemon.reads;
import retinue.daemon.sessions;
import retinue.daemon.http;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;
import retinue.daemon.warframe.account.service;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.collection;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.gear;
import retinue.daemon.warframe.projections;
import retinue.daemon.warframe.reference;
import retinue.daemon.warframe.market;
import retinue.daemon.warframe.mastery_p;
import retinue.daemon.warframe.overframe.service;
import retinue.daemon.warframe.planner.service;
import retinue.daemon.warframe.stats.service;
import retinue.daemon.warframe.world;

export namespace retinue::service
{
	class Warframe
	{
		using Ticket = std::uint64_t;
		Reads& reads_;
		Writes& writes_;
		Jobs& jobs_;
		Sessions const& sessions_;
		Publish publish_;
		std::uint64_t epoch_;
		Cursor build_cursor_{epoch_, 1};
		std::set<Ticket> build_waiters_;
		ItemSource items_;
		PublicExports exports_;
		ReferenceData reference_;
		RecipeSource recipes_;
		Projections player_;
		Gear gear_{reads_, player_, items_, publish_};
		Collection collection_;
		std::optional<mastery::Progress> progress_;
		Market market_;
		MarketAccounts accounts_;
		bool desktop_{}, game_{};
		std::map<Ticket, std::variant<ReadDataset, ReadGear, ReadStats, PlanBuild>> pending_queries_;
		bool awaiting_inventory(Ticket id, auto& op)
		{
			player_.request_inventory();
			if (!player_.restoring()) return false;
			pending_queries_.emplace(id, std::move(op));
			return true;
		}
		std::string pools_;
		std::string daemon_log_, companion_log_;
		void log_paths(std::string const& state_root, bool managed);
		void logs(Ticket, ReadDataset);
		void warning(char const* event, char const* message);
		void report(ReportHealth);
		std::optional<Rotation> rotation_;
		std::uint64_t rotation_generation_{};
		Overframe imports_;
		Statistics statistics_;
		std::optional<Planner> planner_;
		void builds_changed();
		World world_;
		auto current_loadout() const
		{
			return [this, stock = player_.inventory(), generation = rotation_generation_, live = game_]
			{
				return player_.inventory() == stock && rotation_generation_ == generation && game_ == live;
			};
		}
		void records(Ticket, ReadDataset);
		void diagnostics(Ticket, ReadDataset);
		std::map<Ticket, ReadDataset> diagnostic_waiters_;
		std::optional<compute::Submission> auditing_;
		std::uint64_t diagnostic_generation_{};
		std::map<Ticket, ReadDataset> diagnostic_pages_;
		void resolution_page(ResolutionAudit, std::shared_ptr<Stock const>, std::uint64_t generation);
		void loadouts(Ticket, ReadDataset, compute::Graph, compute::Product<World::Document>);

	public:
		Warframe(
			Reads& reads, Writes& writes, Jobs& jobs, Sessions const& sessions, std::uint64_t epoch, Publish publish)
			: reads_(reads), writes_(writes), jobs_(jobs), sessions_(sessions), publish_(std::move(publish)),
			  epoch_(epoch)
		{
		}

		bool start(uv_loop_t& loop, Jobs& jobs, Http& http, std::string const& path, std::string const& state,
			bool managed, PublishPage page, std::string const& state_root)
		{
			pools_ = path + "/equipment.pb";
			log_paths(state_root, managed);
			accounts_.start(loop, jobs, http, writes_, state, managed, epoch_, publish_,
				state_root + "/games/warframe/market-presence.json");
			items_.start(loop, jobs, http, path + "/items", [this] { planner_->inputs_changed(); });
			planner_.emplace(jobs, writes_, publish_, items_, gear_, path + "/items", [this] { builds_changed(); });
			imports_.start(loop, jobs, http, reads_, epoch_, state);
			exports_.start(loop, jobs, http, managed, path + "/exports");
			reference_.start(loop, jobs, reads_, items_, exports_, epoch_);
			statistics_.start(loop, jobs, reads_, writes_, player_, exports_);
			recipes_.start(loop, jobs, exports_, path + "/ExportRecipes_en.json");
			player_.start(
				loop, jobs, reads_, recipes_, epoch_, page, path + "/inventory.pb",
				[this]
				{
					collection_.changed();
					planner_->inputs_changed();
					market_.player_changed();
					if (!player_.restoring())
					{
						for (auto& [id, op] : std::exchange(pending_queries_, {}))
							std::visit([&](auto& value) { request(id, std::move(value)); }, op);
					}
				},
				[this](char const* message) { warning("service.inventory", message); });
			collection_.start(loop, jobs, reads_, player_, items_, recipes_, epoch_, std::move(page));
			progress_.emplace(loop, jobs, http, path + "/mastery-regions.json");
			world_.start(loop, jobs, http, reads_, items_, path, epoch_, publish_,
				[this](char const* message) { warning("service.notification", message); });
			return market_.start(loop, jobs, http, reads_, items_, player_, collection_, recipes_, epoch_, publish_,
				path, [this](ReportHealth health) { report(std::move(health)); });
		}
		void stop(std::move_only_function<void()> drained)
		{
			diagnostic_waiters_.clear();
			diagnostic_pages_.clear();
			if (auditing_) auditing_->stop.request_stop();
			++diagnostic_generation_;
			accounts_.stop();
			if (planner_) planner_->stop();
			imports_.stop();
			statistics_.stop();
			world_.stop();
			collection_.stop();
			if (progress_) progress_->stop();
			player_.stop();
			reference_.stop();
			items_.stop();
			recipes_.stop();
			exports_.stop();
			market_.stop(std::move(drained));
		}
		void tick()
		{
			items_.tick();
			reference_.retire();
			imports_.tick();
			statistics_.tick();
			recipes_.expire();
			exports_.retire();
			player_.expire();
			collection_.expire();
			progress_->expire();
			world_.tick();
			market_.tick();
			accounts_.tick();
		}
		void policy(Notifications const& settings, bool desktop)
		{
			world_.policy(settings, desktop);
			desktop_ = desktop;
			player_.demand(game_, desktop_);
			accounts_.demand(desktop_, game_);
		}
		void game(bool connected)
		{
			game_ = connected;
			player_.demand(game_, desktop_);
			accounts_.demand(desktop_, game_);
		}
		bool idle() const
		{
			return accounts_.idle();
		}
		void withdraw()
		{
			rotation_.reset();
			++rotation_generation_;
			player_.withdraw();
			game_ = false;
			accounts_.demand(desktop_, false);
		}
		ServiceStatus::Market market_status() const
		{
			return market_.status();
		}

		void sources(std::string json)
		{
			player_.sources(std::move(json));
		}
		void fetched(ReadImage const&, Answer const&);
		void decoded(Ticket, bool companion, ReportArtwork);
		void observe(Ticket id, ObserveStock update)
		{
			auto result = player_.observe(std::move(update));
			if (result && result->published)
			{
				collection_.changed();
				planner_->inputs_changed();
			}
			publish_(id, Answer(result));
		}

		void request(Ticket id, Rotation update)
		{
			if (!game_) return publish_(id, std::unexpected(Fault::expired));
			if (rotation_ && rotation_->build != update.build) return publish_(id, std::unexpected(Fault::conflict));
			++rotation_generation_;
			// Only public executable data belongs in the cache. The private seed
			// is withdrawn with the producer even if a disk write finishes late.
			rotation_ = Rotation{update.build, update.seed, {}};
			if (!update.pools) return publish_(id, Receipt{});
			compute::Graph graph;
			auto saved = graph.blocking(
				[path = pools_, pools = std::move(*update.pools)](std::stop_token) -> Answer
				{
					if (!replace_cache(path, encode_pools(pools))) return std::unexpected(Fault::storage);
					return Receipt{};
				});
			reads_.submit(id, std::move(graph), saved);
		}
		void request(Ticket id, ReadRotation op)
		{
			const bool current = op.build.empty();
			if (current && !rotation_) return publish_(id, std::unexpected(Fault::expired));
			auto value = current ? *rotation_ : Rotation{std::move(op.build), {}, {}};
			compute::Graph graph;
			auto data = graph.blocking(
				[path = pools_, value = std::move(value)](std::stop_token) mutable -> Answer
				{
					value.pools = decode_pools(read_regular(path, max_request), value.build);
					return std::move(value);
				});
			reads_.submit(id, std::move(graph), data, [this, current, revision = rotation_generation_]
				{ return !current || revision == rotation_generation_; });
		}
		void request(Ticket id, WatchArsenal watch)
		{
			player_.request_inventory();
			collection_.watch(id, watch.applied);
		}
		void request(Ticket id, ReadMastery op)
		{
			auto page = collection_.snapshot(op.arsenal);
			auto stock = player_.inventory();
			if (!page || !stock) return publish_(id, std::unexpected(Fault::conflict));
			compute::Graph graph;
			auto summary = progress_->query(graph, page, stock);
			reads_.submit(
				id, std::move(graph), summary, [this, page] { return collection_.snapshot(page->cursor) == page; });
		}
		void request(Ticket id, ReadUpgrades read)
		{
			collection_.read(id, read);
		}
		void request(Ticket id, ReadUpgradeCards read)
		{
			collection_.read(id, std::move(read));
		}
		void request(Ticket id, MarketRequest op)
		{
			accounts_.request(id, std::move(op));
		}
		void request(Ticket id, ReadGear op)
		{
			if (awaiting_inventory(id, op)) return;
			gear_.read(id, std::move(op));
		}
		void request(Ticket id, WatchFoundry watch)
		{
			player_.watch(id, watch.applied);
		}
		void request(Ticket id, WatchPlayer watch)
		{
			player_.watch(id, watch);
		}
		void request(Ticket id, WatchFissures watch)
		{
			world_.watch(id, watch.applied);
		}
		void request(Ticket id, WatchCalendar watch)
		{
			world_.calendar(id, watch.applied);
		}
		void request(Ticket id, ReadRelics op)
		{
			market_.read(id, std::move(op));
		}
		void request(Ticket id, ReadKiosk op)
		{
			market_.read(id, op);
		}
		void request(Ticket id, ReadQuote op)
		{
			market_.read(id, std::move(op));
		}
		void request(Ticket id, ReadMarketItems op)
		{
			market_.read(id, std::move(op));
		}
		void request(Ticket id, ReadParts op)
		{
			market_.read(id, std::move(op));
		}
		void request(Ticket id, ReadAppraisals op)
		{
			market_.read(id, std::move(op));
		}
		void request(Ticket id, PlanBuild op)
		{
			if (!std::holds_alternative<FormaLoadout>(op.input) && awaiting_inventory(id, op)) return;
			planner_->read(id, std::move(op));
		}
		void request(Ticket id, OverframeSession op)
		{
			imports_.read(id, op);
		}
		void request(Ticket id, BrowseBuilds op)
		{
			imports_.read(id, std::move(op));
		}
		void request(Ticket id, PreviewBuild op)
		{
			imports_.read(id, op);
		}
		void request(Ticket id, ReadStats op)
		{
			if (op.uses_inventory() && awaiting_inventory(id, op)) return;
			statistics_.read(id, std::move(op));
		}
		void request(Ticket id, RefreshKnowledge op)
		{
			using enum KnowledgeSource;
			if (op.source == world || op.source == nodes || op.source == languages || op.source == trader)
				return world_.refresh(id, op);
			compute::Graph graph;
			auto receipt = [source = op.source](compute::Team&, auto const&) -> Answer
			{
				return KnowledgeReceipt{source};
			};
			if (op.source == star_chart)
			{
				auto output = graph.produce(receipt, progress_->refresh(graph));
				return reads_.submit(id, std::move(graph), output);
			}
			if (op.source == community || op.source == wfcd)
			{
				auto release = items_.revalidate(graph, op.source == wfcd,
					[this]
					{
						reference_.invalidate(KnowledgeSource::community);
						++diagnostic_generation_;
						market_.invalidate(KnowledgeSource::community);
						collection_.catalog_changed();
					});
				auto output = graph.produce(receipt, release);
				return reads_.submit(id, std::move(graph), output);
			}
			auto index = exports_.check(
				graph, op.source,
				[this, source = op.source](auto& g, auto index)
				{
					if (source == KnowledgeSource::recipes)
						return g.produce([](compute::Team&, ExportIndex const&) { return true; }, index);
					return cache_exports(g, exports_, index, source);
				},
				[this]
				{
					reference_.invalidate(KnowledgeSource::exports);
					statistics_.invalidate();
				});
			if (op.source != exports && op.source != recipes)
			{
				auto output = graph.produce(receipt, index);
				return reads_.submit(id, std::move(graph), output);
			}
			auto catalog = recipes_.revalidate(graph, index,
				[this]
				{
					market_.invalidate(KnowledgeSource::exports);
					player_.recipes_changed();
					collection_.catalog_changed();
				});
			auto output = graph.produce(receipt, catalog);
			reads_.submit(id, std::move(graph), output);
		}
		void request(Ticket id, ReadDataset op)
		{
			auto* table = query::dataset(op.dataset);
			if (!table) return publish_(id, std::unexpected(Fault::invalid));
			using enum query::Source;
			using Access = query::Access;
			bool required = table->access == Access::inventory || table->access == Access::equipment ||
			                table->access == Access::instances;
			if (required || table->source == captures)
			{
				if (awaiting_inventory(id, op)) return;
				if (required && player_.storage_failed()) return publish_(id, std::unexpected(Fault::storage));
			}
			switch (table->source)
			{
			case captures:
			case incidents: return records(id, std::move(op));
			case query::Source::logs: return this->logs(id, std::move(op));
			case query::Source::diagnostics: return this->diagnostics(id, std::move(op));
			case query::Source::reference: return reference_.read(id, std::move(op));
			case overframe: return imports_.read(id, std::move(op));
			case market: return market_.read(id, std::move(op));
			case world:
				if (table->access == Access::inventory)
					return world_.read(id, std::move(op),
						[this, current = current_loadout()](Ticket ticket, ReadDataset query, compute::Graph graph,
							compute::Product<World::Document> document)
						{
							if (!current()) return publish_(ticket, std::unexpected(Fault::conflict));
							loadouts(ticket, std::move(query), std::move(graph), document);
						});
				return world_.read(id, std::move(op));
			case gear: return gear_.read(id, std::move(op));
			case collection:
				if (table->access == Access::personal) player_.request_inventory();
				return collection_.read(id, std::move(op));
			case player:
			case recipes:
				return query_player(reads_, id, std::move(op), player_, recipes_, epoch_, world_, exports_, items_);
			}
		}
		void request(Ticket, ReadBuilds);
		void request(Ticket, EditBuild);
		void cancel(Ticket id)
		{
			build_waiters_.erase(id);
			pending_queries_.erase(id);
			diagnostic_waiters_.erase(id);
			diagnostic_pages_.erase(id);
			accounts_.cancel(id);
			imports_.cancel(id);
			planner_->cancel(id);
			world_.cancel(id);
			market_.cancel(id);
			player_.cancel(id);
			collection_.cancel(id);
			reads_.cancel(id);
		}
	};
} // namespace retinue::service
