module;
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>
#include <uv.h>

#include <variant>

module retinue.daemon.warframe.market;
import retinue.compute;
import retinue.daemon.http;
import retinue.daemon.reads;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.projections;
import retinue.daemon.warframe.collection;
import retinue.daemon.jobs;
import retinue.daemon.files;
import retinue.daemon.products;

namespace retinue::service
{
	// A missing filter and an explicit zero have different provider semantics.
	// The wire decoder constrains subtype to URL-safe characters.
	std::optional<std::string> query_suffix(Listing const& item, MarketVariant const& filter)
	{
		std::string result;
		auto parameter = [&](char const* name, std::string const& value)
		{
			result += result.empty() ? '?' : '&';
			result += name;
			result += '=';
			result += value;
		};
		auto numeric = [&](char const* name, std::optional<unsigned> value, std::optional<unsigned> limit)
		{
			if (!value) return true;
			if (!limit || *value > *limit) return false;
			parameter(name, std::to_string(*value));
			return true;
		};
		if (!filter.valid() || !numeric("rank", filter.rank, item.limits.rank) ||
			!numeric("charges", filter.charges, item.limits.charges) ||
			!numeric("amberStars", filter.amber_stars, item.limits.amber_stars) ||
			!numeric("cyanStars", filter.cyan_stars, item.limits.cyan_stars))
			return {};
		if (!filter.subtype.empty())
		{
			if (std::ranges::find(item.subtypes, filter.subtype) == item.subtypes.end()) return {};
			parameter("subtype", filter.subtype);
		}
		return result;
	}

	struct Market::State
	{
		struct Interest
		{
			Query query;
			std::shared_ptr<Stock const> stock;
			PriceRequests missing;
			bool refreshed{};
			std::uint64_t minimum_book{};
			std::uint64_t admitted_at{};
			bool needs_relics{};
		};
		uv_loop_t& loop;
		Jobs& jobs;
		Http& http;
		Reads& reads;
		ItemSource& source;
		Cursor listings_cursor, relic_cursor;
		std::uint64_t market_revision{};
		RelicSources relic_sources;
		std::uint64_t listing_source{}, catalog_observed{}, stale_catalog{};
		Projections const& player;
		Collection const& collection;
		RecipeSource& recipes;
		Send send;
		std::string cache, drop_url = "https://drops.warframestat.us/data/relics.json";
		Report report;
		std::string market = "https://api.warframe.market/v2";
		MarketArchive archive;
		using Save = std::move_only_function<bool(MarketArchive const&)>;
		static constexpr unsigned archive_capacity = 32;
		std::deque<Save> saves;
		bool saving{};
		std::move_only_function<void()> drained;
		bool restored{}, catalog_failed{};
		std::optional<bool> archive_healthy;
		std::optional<bool> catalog_healthy, orders_healthy;
		uv_timer_t timer{};
		std::uint64_t catalog_due{}, variants_due{}, last_read{}, variants_generation{}, parts_generation{},
			identity_retry{};
		std::map<std::uint64_t, Interest> waiting;
		Items items;
		std::shared_ptr<std::string const> raw_listings;
		Identities identities;
		RelicIndex catalog;
		std::shared_ptr<Prices> prices = std::make_shared<Prices>();
		struct Book
		{
			std::shared_ptr<PublicBook const> data;
			Quote quote;
		};
		std::uint64_t book_revision{};
		std::map<std::string, Book, std::less<>> books;
		std::map<std::string, std::uint64_t, std::less<>> unavailable;
		Http::Ticket market_ticket{}, drop_ticket{};
		std::optional<compute::Submission> loading, indexing, joining, pricing, projecting;
		bool stopped{};

		State(uv_loop_t& l, Jobs& j, Http& h, Reads& scans, ItemSource& catalog_source, Projections const& p,
			Collection const& inventory, RecipeSource& r, std::uint64_t epoch, Send callback, std::string directory,
			Report check)
			: loop(l), jobs(j), http(h), reads(scans), source(catalog_source), listings_cursor{epoch, 0},
			  relic_cursor{epoch, 0}, player(p), collection(inventory), recipes(r), send(std::move(callback)),
			  cache(directory + "/items/relic-drops.json"), report(std::move(check))
		{
			if (auto* mirror = std::getenv("RETINUE_WARFRAME_FEED"))
			{
				market = std::string(mirror) + "/v2";
				drop_url = std::string(mirror) + "/data/relics.json";
			}
			archive.path = directory + "/market-" + std::to_string(content_revision(market)) + ".db";
		}

		static bool desktop_query(Query const& query)
		{
			auto* read = std::get_if<ReadRelics>(&query);
			return (read && read->planner) || std::holds_alternative<ReadAppraisals>(query) ||
			       std::holds_alternative<ReadMarketItems>(query);
		}
		auto inventory(Query const& query) const
		{
			return desktop_query(query) ? player.inventory() : player.stock();
		}
		static bool uses_stock(Query const& query)
		{
			return std::holds_alternative<ReadParts>(query) || std::holds_alternative<ReadKiosk>(query) ||
			       std::holds_alternative<ReadAppraisals>(query);
		}
		static bool parts(Query const& query)
		{
			auto* book = std::get_if<ReadQuote>(&query);
			return uses_stock(query) || (book && !book->component.empty());
		}
		bool expired(Query const& query) const
		{
			auto* op = std::get_if<ReadAppraisals>(&query);
			return op && !collection.snapshot(op->arsenal);
		}
		static bool planner_baseline(Query const& query)
		{
			auto* read = std::get_if<ReadRelics>(&query);
			return read && read->planner && read->focus.empty();
		}

		void finish(std::uint64_t id, Answer value)
		{
			if (waiting.erase(id)) send(id, std::move(value));
		}

		void reject(Fault fault, auto matches)
		{
			std::vector<std::uint64_t> failed;
			for (auto& [id, read] : waiting)
				if (matches(read.query)) failed.push_back(id);
			for (auto id : failed) finish(id, std::unexpected(fault));
		}

		auto fetch(compute::Graph& graph, Provider provider, std::string url, std::size_t limit, Http::Ticket& ticket)
		{
			return jobs.reactor<HttpResponse>(graph,
				[this, provider, url = std::move(url), limit, &ticket](compute::Completion<HttpResponse> done) mutable
				{
					ticket = http.read({provider, std::move(url), limit},
						[&ticket, done = std::move(done)](HttpResponse response) mutable
						{
							ticket = 0;
							done(std::move(response));
						});
				});
		}

		template <class T>
		struct MarketRead
		{
			std::optional<T> data;
			std::string failure;
		};

		template <class T>
		std::optional<T> observed_read(char const* name, std::optional<bool>& last, Result<MarketRead<T>> result)
		{
			bool passed = result && result->data.has_value();
			if (!passed || last != true)
			{
				last = passed;
				report(ReportHealth{RETINUE_VERSION, false, false,
					{{name, passed, result ? std::move(result->failure) : std::string(result.error().operation)}}});
			}
			return result ? std::move(result->data) : std::nullopt;
		}

		void storage(bool saved)
		{
			if (archive_healthy == saved) return;
			archive_healthy = saved;
			ReportHealth health{RETINUE_VERSION, false, false, {}};
			health.checks.emplace_back("service.market_cache", saved, saved ? "" : "Cannot save public Market data");
			report(std::move(health));
		}

		// Public observations are ready on validation, not on disk commit. Keep
		// catalog replacements and their summaries in order, apart from state.db.
		void save_next()
		{
			if (saving) return;
			while (!saves.empty())
			{
				compute::Graph graph;
				auto receipt = graph.blocking([store = archive, save = std::move(saves.front())](
												  std::stop_token) mutable { return save(store); });
				auto job = jobs.submit(std::move(graph), receipt,
					[this](Result<bool> result)
					{
						saving = false;
						saves.pop_front();
						storage(result.value_or(false));
						save_next();
						if (!stopped) pump();
					});
				if (job)
				{
					saving = true;
					return;
				}
				saves.pop_front();
				storage(false);
			}
			if (drained) std::exchange(drained, {})();
		}

		void provenance(std::uint64_t stale)
		{
			if (stale_catalog != stale) ++market_revision;
			stale_catalog = stale;
		}

		struct Release
		{
			MarketObservation observation;
			Items items;
		};

		static constexpr std::uint64_t catalog_lifetime = 86400000;

		void install(Release release)
		{
			auto& data = release.observation;
			if (listing_source != data.source || !items)
			{
				listing_source = data.source;
				++listings_cursor.revision;
				++market_revision;
				identities.reset();
				identity_retry = 0;
				catalog.reset();
				variants_due = 0;
				books.clear();
				prices = std::make_shared<Prices>();
				unavailable.clear();
			}
			if (data.prices) prices = std::move(data.prices);
			items = std::move(release.items);
			raw_listings = std::move(data.raw);
			catalog_observed = data.observed;
			auto age = market_time() - catalog_observed;
			catalog_due = uv_now(&loop) + catalog_lifetime - std::min(catalog_lifetime, age);
			provenance(age >= catalog_lifetime ? catalog_observed : 0);
		}

		void restore_items()
		{
			compute::Graph graph;
			auto read = graph.blocking([store = archive](std::stop_token) { return store.read(); });
			auto output = graph.produce(
				[now = uv_now(&loop)](compute::Team&, MarketObservation data) -> Result<Release>
				{
					if (!data.raw || content_revision(*data.raw) != data.source)
						return fail(Errc::io, "no valid Market archive");
					auto index = index_listings(*data.raw);
					if (!index) return std::unexpected(index.error());
					// A saved quote has no local completion revision and cannot
					// satisfy a request for a new book. Only rebase its remaining TTL.
					auto wall = market_time();
					for (auto& [_, quote] : *data.prices)
					{
						auto age = wall - quote.summary.quoted_at;
						if (age < quote.lifetime()) quote.until = now + quote.lifetime() - age;
					}
					return Release{std::move(data), std::move(*index)};
				},
				read);
			auto job = jobs.submit(std::move(graph), output,
				[this](Result<Release> result)
				{
					loading.reset();
					if (stopped) return;
					restored = true;
					if (result) install(std::move(*result));
					pump();
				});
			if (job) loading = std::move(*job);
			else reject(Fault::busy, [](auto&) { return true; });
		}

		void acquire_items()
		{
			compute::Graph graph;
			auto data = fetch(graph, Provider::wf_market, market + "/items", 8u << 20, market_ticket);
			auto decoded = graph.produce(
				[prior = items, key = listing_source](
					compute::Team&, HttpResponse const& response) -> MarketRead<Release>
				{
					if (response.status != 200) return {{}, response.failure()};
					MarketObservation value{response.bytes, content_revision(response.body()), market_time(), {}};
					if (prior && value.source == key) return {Release{std::move(value), prior}, {}};
					auto index = index_listings(response.body());
					if (!index) return {{}, std::string(index.error().operation)};
					return {Release{std::move(value), std::move(*index)}, {}};
				},
				data);
			auto job = jobs.submit(std::move(graph), decoded,
				[this](Result<MarketRead<Release>> observation)
				{
					loading.reset();
					if (stopped) return;
					auto result = observed_read("service.market.catalog", catalog_healthy, std::move(observation));
					catalog_failed = !result;
					if (result)
					{
						saves.emplace_back(
							[data = result->observation, prior = items ? listing_source : 0](MarketArchive const& store)
							{ return store.catalog(data, prior == data.source); });
						install(std::move(*result));
						save_next();
					}
					else
					{
						catalog_due = uv_now(&loop) + 10000;
						provenance(items ? catalog_observed : 0);
					}
					pump();
				});
			if (job) loading = std::move(*job);
			else reject(Fault::busy, [](auto&) { return true; });
		}

		static bool variants_needed(Query const& query)
		{
			if (auto* op = std::get_if<ReadDataset>(&query)) return op->dataset != "market";
			return std::holds_alternative<ReadRelics>(query);
		}

		static bool uses_community(Query const& query)
		{
			return variants_needed(query) || std::holds_alternative<ReadParts>(query) ||
			       std::holds_alternative<ReadKiosk>(query);
		}

		void publish_variants(RelicCatalog value)
		{
			if (stopped) return;
			ReportHealth health{RETINUE_VERSION, false, false, {}};
			auto detail = [](unsigned missing) -> std::string
			{
				if (!missing) return {};
				return "Missing rewards for " + std::to_string(missing) + " relic variants";
			};
			health.checks.emplace_back("service.relic_catalog", value.entries && !value.missing,
				value.entries ? detail(value.missing) : "Relic catalog unavailable");
			if (value.missing)
				health.checks.emplace_back("service.relic_drop_fallback", !value.unrepaired, detail(value.unrepaired));
			report(std::move(health));
			if (value.entries && value.remaining < value.entries->variants.size())
			{
				catalog = std::move(value.entries);
				value.sources.listings = listing_source;
				if (relic_sources != value.sources) ++relic_cursor.revision;
				relic_sources = value.sources;
				variants_due = uv_now(&loop) + (value.unrepaired ? 300000 : 86400000);
			}
			else variants_due = uv_now(&loop) + 10000;
			pump();
		}

		void acquire_drops(RelicCatalog primary)
		{
			compute::Graph graph;
			constexpr auto limit = 16u << 20;
			auto prior = graph.blocking([path = cache](std::stop_token) { return read_regular(path, limit); });
			auto data = jobs.reactor<HttpResponse>(graph,
				[this](compute::Completion<HttpResponse> done)
				{
					// Refused admission still permits the disk copy and partial primary.
					auto reply = std::make_shared<compute::Completion<HttpResponse>>(std::move(done));
					drop_ticket = http.read({Provider::wf_community, drop_url, limit},
						[this, reply](HttpResponse value)
						{
							drop_ticket = 0;
							(*reply)(std::move(value));
						});
					if (!drop_ticket) (*reply)(HttpResponse{});
				});
			auto repaired = graph.produce(
				[base = primary, pin = items](compute::Team&, HttpResponse const& data, std::string const& prior)
				{
					static const std::string unavailable;
					return repair(base, *pin, data.status == 200 ? data.body() : unavailable, prior);
				},
				data, prior);
			auto output = graph.blocking(
				[path = cache](std::stop_token, RelicCatalog const& value, HttpResponse const& data)
				{
					if (!value.unrepaired) replace_cache(path, data.body());
					return value;
				},
				repaired, data);
			auto job = jobs.submit(std::move(graph), output,
				[this, primary, mark = variants_generation](Result<RelicCatalog> result) mutable
				{
					indexing.reset();
					if (mark != variants_generation) return pump();
					publish_variants(result ? std::move(*result) : std::move(primary));
				});
			if (job) indexing = std::move(*job);
			else publish_variants(std::move(primary));
		}

		void acquire_variants()
		{
			compute::Graph graph;
			auto data = source.relics(graph);
			auto output = graph.produce([pin = items](compute::Team&, VerifiedFile const& file)
				{ return index_relics(*file.bytes, *pin); }, data);
			auto job = jobs.submit(std::move(graph), output,
				[this, mark = variants_generation](Result<RelicCatalog> result)
				{
					indexing.reset();
					if (mark != variants_generation) return pump();
					if (stopped) return;
					if (result && result->missing) return acquire_drops(std::move(*result));
					publish_variants(result ? std::move(*result) : RelicCatalog{});
				});
			if (job) indexing = std::move(*job);
			else
			{
				variants_due = uv_now(&loop) + 10000;
				reject(Fault::busy, variants_needed);
			}
		}

		void acquire_identities()
		{
			compute::Graph graph;
			auto output = graph.produce([source = items](compute::Team&, Catalog const& data)
				{ return identify(source, data); }, recipes.acquire(graph));
			auto job = jobs.submit(std::move(graph), output,
				[this, mark = parts_generation](Result<Identities> result)
				{
					joining.reset();
					if (mark != parts_generation) return pump();
					if (result)
					{
						identities = std::move(*result);
						identity_retry = 0;
					}
					else
					{
						identity_retry = uv_now(&loop) + 10000;
						reject(Fault::provider, parts);
					}
					pump();
				});
			if (job) joining = std::move(*job);
			else
			{
				identity_retry = uv_now(&loop) + 10000;
				reject(Fault::busy, parts);
			}
		}

		void quote(std::string slug, std::string suffix)
		{
			struct ObservedBook
			{
				std::shared_ptr<PublicBook const> book;
				Quote price;
			};
			compute::Graph graph;
			auto response = fetch(
				graph, Provider::wf_market, market + "/orders/item/" + slug + "/top" + suffix, 1u << 20, market_ticket);
			auto observed = graph.produce(
				[item = items->at(slug)](compute::Team&, HttpResponse const& data) -> MarketRead<ObservedBook>
				{
					if (data.status != 200) return {{}, data.failure()};
					auto result = order_book(data.body(), item);
					if (!result) return {{}, std::string(result.error().operation)};
					Quote price{};
					if (!result->sell.empty()) price.platinum = result->sell.front().platinum;
					if (!result->buy.empty()) price.summary.bid = result->buy.front().platinum;
					price.summary.sellers = unsigned(result->sell.size());
					price.summary.buyers = unsigned(result->buy.size());
					price.summary.quoted_at = market_time();
					return {ObservedBook{std::make_shared<PublicBook const>(std::move(*result)), price}, {}};
				},
				response);
			auto job = jobs.submit(std::move(graph), observed,
				[this, key = slug + suffix](Result<MarketRead<ObservedBook>> observation)
				{
					pricing.reset();
					if (stopped) return;
					auto result = observed_read("service.market.orders", orders_healthy, std::move(observation));
					auto now = uv_now(&loop);
					std::erase_if(books, [now](auto& entry) { return entry.second.quote.until <= now; });
					std::erase_if(unavailable, [now](auto& entry) { return entry.second <= now; });
					if (result)
					{
						auto& quote = result->price;
						saves.emplace_back([key, source = listing_source, quote](MarketArchive const& store)
							{ return store.price(source, key, quote); });
						save_next();
						quote.until = now + quote.lifetime();
						quote.revision = ++book_revision;
						// The reactor is the sole publisher. Readers pin the old map until their graph finishes.
						if (prices.use_count() != 1) prices = std::make_shared<Prices>(*prices);
						(*prices)[key] = quote;
						if (!key.contains('?')) ++market_revision;
						books[key] = {std::move(result->book), quote};
						unavailable.erase(key);
					}
					else unavailable[key] = now + 10000;
					pump();
				});
			if (job) pricing = std::move(*job);
			else reject(Fault::busy, [](auto&) { return true; });
		}

		void project(std::uint64_t id, Interest const& read, std::uint64_t now)
		{
			compute::Graph graph;
			using Missing = PriceRequests;
			struct NeedVaultEvidence
			{
			};
			using Prepared = std::variant<Missing, Delivery, NeedVaultEvidence>;
			auto gear = std::holds_alternative<ReadKiosk>(read.query) || std::holds_alternative<ReadParts>(read.query) ?
			                source.names(graph) :
			                graph.input(ItemPin{});
			auto* request = std::get_if<ReadAppraisals>(&read.query);
			auto pin = request ? collection.snapshot(request->arsenal) : nullptr;
			auto output = graph.produce(
				[relics = catalog, parts = identities, stock = read.stock, arsenal = std::move(pin),
					refreshed = read.refreshed, query = read.query, quotes = std::shared_ptr<Prices const>(prices), now,
					attempted = read.needs_relics](compute::Team&, ItemPin const& equipment) -> Prepared
				{
					auto* selection = std::get_if<ReadRelics>(&query);
					auto* labels = std::get_if<ReadParts>(&query);
					auto* values = std::get_if<ReadAppraisals>(&query);
					auto result = selection ? recommend(relics, stock.get(), *quotes, *selection, now, parts) :
					              values    ? appraise(*parts, *stock, *arsenal, *quotes, *values, now) :
					                          project_items(parts, *stock, *quotes, labels, now, equipment, relics);
					if (!attempted && result.needs_relics) return NeedVaultEvidence{};
					bool fetch = (selection && selection->fetch_prices) || (labels && labels->fetch_prices) ||
					             (values && !values->focus.empty());
					if (fetch && !refreshed && !result.missing.empty()) return std::move(result.missing);
					if (refreshed && result.page)
					{
						if (auto* page = std::get_if<RelicSelection>(&*result.page)) page->needs_prices = false;
						if (auto* page = std::get_if<Parts>(&*result.page)) page->needs_prices = false;
					}
					return Reads::encode(result.page);
				},
				gear);
			auto job = jobs.submit(std::move(graph), output,
				[this, id, pin = read.stock, recipes_mark = parts_generation, relic_mark = variants_generation](
					Result<Prepared> result)
				{
					projecting.reset();
					auto it = waiting.find(id);
					if (it != waiting.end() && !expired(it->second.query) && pin == inventory(it->second.query) &&
						(recipes_mark == parts_generation ||
							!(parts(it->second.query) || planner_baseline(it->second.query))) &&
						(relic_mark == variants_generation || !uses_community(it->second.query)))
					{
						if (!result) finish(id, std::unexpected(Fault::busy));
						else if (std::holds_alternative<NeedVaultEvidence>(*result)) it->second.needs_relics = true;
						else if (auto* missing = std::get_if<Missing>(&*result))
						{
							it->second.missing = std::move(*missing);
							it->second.refreshed = true;
						}
						else
						{
							waiting.erase(it);
							reads.publish(id, std::move(std::get<Delivery>(*result)));
						}
					}
					pump();
				});
			if (job) projecting = std::move(*job);
			else finish(id, std::unexpected(Fault::busy));
		}

		void wake(std::uint64_t delay)
		{
			uv_timer_start(&timer, [](uv_timer_t* t) { static_cast<State*>(t->data)->pump(); }, delay, 0);
		}

		void pump()
		{
			if (stopped || waiting.empty()) return;
			auto now = last_read = uv_now(&loop);
			reject(Fault::expired, [this](auto& q) { return expired(q); });
			reject(Fault::busy,
				[this](auto& q)
				{
					if (inventory(q) || (desktop_query(q) && player.restoring())) return false;
					auto* relics = std::get_if<ReadRelics>(&q);
					return uses_stock(q) || (relics && !relics->include_unowned);
				});
			if (waiting.empty() || loading) return;
			if (!restored) return restore_items();
			if (!items && now < catalog_due)
			{
				// Kiosk ownership comes from inventory and equipment, not a Market listing.
				reject(Fault::provider, [](auto& q) { return !std::holds_alternative<ReadKiosk>(q); });
				if (waiting.empty()) return;
			}
			else if (!items || (now >= catalog_due && !indexing && !joining && !pricing && !projecting))
			{
				if (auto delay = http.delay(Provider::wf_market))
				{
					if (!items) return wake(delay);
					provenance(catalog_observed);
				}
				else if (saves.size() < archive_capacity) return acquire_items();
				else if (!items) return;
			}
			auto wants = [&](auto predicate)
			{
				return std::ranges::any_of(waiting, [&](auto& row) { return predicate(row.second.query); });
			};
			auto selection = [](auto& q)
			{
				return std::holds_alternative<ReadRelics>(q);
			};
			// Recipe availability enriches an observed planner but is mandatory
			// for component identity reads. Direct slug reads need neither.
			bool enrich = player.inventory() && now >= identity_retry && wants(planner_baseline);
			if (!identities && !joining && (wants(parts) || enrich)) acquire_identities();
			bool vault_lookup =
				!catalog && std::ranges::any_of(waiting, [](auto const& row) { return row.second.needs_relics; });
			if (!indexing && (wants(variants_needed) || vault_lookup))
			{
				if (now >= variants_due) acquire_variants();
				else if (!catalog) reject(Fault::provider, variants_needed);
			}

			// Readers hold interests, not queued HTTP requests. Re-evaluate them
			// at each admission so cancelled or superseded work costs no quota.
			std::string candidate, suffix;
			unsigned priority = 4;
			auto request = [&](std::string const& key, unsigned rank, std::string parameters = {})
			{
				if (rank < priority)
				{
					candidate = key;
					suffix = std::move(parameters);
					priority = rank;
				}
			};
			for (auto it = waiting.begin(); it != waiting.end();)
			{
				auto& [id, read] = *it++;
				if (player.restoring() && desktop_query(read.query)) continue;
				auto stock = inventory(read.query);
				auto failed = [&](std::string const& slug)
				{
					auto found = unavailable.find(slug);
					return found != unavailable.end() && found->second > now;
				};
				if (auto* query = std::get_if<ReadMarketItems>(&read.query))
				{
					compute::Graph graph;
					auto page = graph.produce(
						[items = items, op = std::move(*query), cursor = listings_cursor, stock](
							compute::Team&) -> Answer { return describe_listings(op, cursor, *items, stock.get()); });
					auto ticket = id;
					waiting.erase(ticket);
					reads.submit(ticket, std::move(graph), page, [this, stock] { return player.inventory() == stock; });
					continue;
				}
				if (auto* query = std::get_if<ReadDataset>(&read.query))
				{
					bool variants = variants_needed(read.query);
					if (variants && !catalog) continue;
					compute::Graph graph;
					auto cursor = variants ? relic_cursor : Cursor{listings_cursor.epoch, market_revision};
					MarketSource snapshot{
						items, variants ? nullptr : raw_listings, variants ? nullptr : prices, stale_catalog};
					auto page = graph.produce(
						[snapshot = std::move(snapshot), relics = catalog, op = std::move(*query), cursor](
							compute::Team& team) { return query_market(team, op, cursor, snapshot, relics); });
					auto ticket = id;
					waiting.erase(ticket);
					reads.submit(ticket, std::move(graph), page);
					continue;
				}
				if (auto* quote = std::get_if<ReadQuote>(&read.query))
				{
					if (!quote->component.empty() && !identities) continue;
					auto* part = quote->component.empty() ? nullptr : identities->component(quote->component);
					auto& key = part ? part->item->first : quote->slug;
					auto item = items->find(key);
					if (item == items->end())
					{
						finish(id, std::unexpected(Fault::invalid));
						continue;
					}
					if (quote->book)
					{
						auto parameters = query_suffix(item->second, *quote->book);
						if (!parameters)
						{
							finish(id, std::unexpected(Fault::invalid));
							continue;
						}
						auto index = key + *parameters;
						auto found = books.find(index);
						if (found != books.end() && found->second.quote.until > now &&
							found->second.quote.revision >= read.minimum_book)
						{
							auto& book = found->second;
							finish(id, Sale{key, book.quote.platinum, unsigned(book.quote.until - now), book.data,
										   quote->component});
						}
						else if (failed(index)) finish(id, std::unexpected(Fault::provider));
						else request(key, quote->prefetch ? 3 : 0, std::move(*parameters));
						continue;
					}
					auto price = prices->find(key);
					if (price != prices->end() && price->second.revision >= read.minimum_book &&
						(quote->summary_ttl ?
								market_time() - price->second.summary.quoted_at < 1000ull * *quote->summary_ttl :
								price->second.until > now))
					{
						auto& cached = price->second;
						Sale sale{key, cached.platinum, unsigned(cached.until - std::min(now, cached.until))};
						if (quote->summary_ttl)
						{
							sale.summary = cached.summary;
							sale.summary->cached = cached.revision <= read.admitted_at;
						}
						finish(id, std::move(sale));
					}
					else if (failed(key)) finish(id, std::unexpected(Fault::provider));
					else request(key, quote->prefetch ? 3 : 0);
					continue;
				}
				if (selection(read.query) ? !catalog : !identities) continue;
				if (stock && joining && planner_baseline(read.query)) continue;
				if (read.needs_relics && !catalog && indexing) continue;
				if (read.stock != stock)
				{
					read.stock = stock;
					read.missing.clear();
					read.refreshed = false;
				}
				auto pending = std::ranges::find_if(read.missing,
					[&](auto& book)
					{
						auto key = book.key();
						auto found = prices->find(key);
						return (found == prices->end() || found->second.until <= now) && items->contains(book.slug) &&
						       !failed(key);
					});
				if (pending != read.missing.end())
					request(pending->slug,
						std::holds_alternative<ReadAppraisals>(read.query) ? 3 :
						selection(read.query)                              ? 2 :
																			 1,
						pending->suffix);
				else if (!projecting) project(id, read, now);
			}
			// Only one catalog or book fetch can be in flight. Backpressure
			// applies to new fetches, never to readers of a published snapshot.
			if (candidate.empty() || pricing || saves.size() >= archive_capacity) return;
			if (auto delay = http.delay(Provider::wf_market)) return wake(delay);
			quote(std::move(candidate), std::move(suffix));
		}

		void release()
		{
			uv_timer_stop(&timer);
			for (auto* job : {&loading, &indexing, &joining, &pricing, &projecting})
				if (*job) (*job)->stop.request_stop();
			http.cancel(std::exchange(market_ticket, 0));
			http.cancel(std::exchange(drop_ticket, 0));
		}
	};

	Market::Market() = default;
	Market::~Market() = default;
	bool Market::start(uv_loop_t& loop, Jobs& jobs, Http& http, Reads& reads, ItemSource& source,
		Projections const& stock, Collection const& collection, RecipeSource& recipes, std::uint64_t epoch, Send send,
		std::string cache, Report report)
	{
		auto s = std::make_unique<State>(loop, jobs, http, reads, source, stock, collection, recipes, epoch,
			std::move(send), std::move(cache), std::move(report));
		if (uv_timer_init(&loop, &s->timer)) return false;
		s->timer.data = s.get();
		state_ = std::move(s);
		return true;
	}
	void Market::read(std::uint64_t id, Query query)
	{
		auto& s = *state_;
		// Concurrent refreshes accept the same completion. Keep the last valid
		// book available to passive readers, even if the provider fails.
		auto* quote = std::get_if<ReadQuote>(&query);
		auto minimum = quote && quote->refresh ? s.book_revision + 1 : 0;
		s.waiting.emplace(id, State::Interest{std::move(query), {}, {}, false, minimum, s.book_revision});
		s.pump();
	}
	void Market::cancel(std::uint64_t id)
	{
		auto& s = *state_;
		if (s.waiting.erase(id) && s.waiting.empty())
		{
			// Finish any already admitted public fetch. No further admissions
			// are made without a reader, and cached results have no reply address.
			uv_timer_stop(&s.timer);
		}
	}
	void Market::invalidate(KnowledgeSource source)
	{
		auto& s = *state_;
		if (source == KnowledgeSource::exports)
		{
			++s.parts_generation;
			s.identities.reset();
			s.identity_retry = 0;
		}
		else if (source == KnowledgeSource::community)
		{
			++s.variants_generation;
			s.catalog.reset();
			s.variants_due = 0;
		}
		else return;
		for (auto& [_, read] : s.waiting)
		{
			if (source == KnowledgeSource::exports ? State::parts(read.query) : State::uses_community(read.query))
			{
				read.missing.clear();
				read.needs_relics = false;
				read.refreshed = false;
			}
		}
		s.pump();
	}
	void Market::player_changed()
	{
		state_->pump();
	}
	ServiceStatus::Market Market::status() const
	{
		auto const& s = *state_;
		auto now = market_time();
		auto observed = s.items ? s.catalog_observed : 0;
		auto age = observed ? now - std::min(now, observed) : 0;
		auto clock = uv_now(&s.loop);
		auto failed = std::ranges::count_if(s.unavailable, [clock](auto const& p) { return p.second > clock; });
		return {unsigned(s.waiting.size()), s.items ? unsigned(s.items->size()) : 0u, unsigned(s.prices->size()),
			unsigned(s.books.size()), unsigned(failed), observed, age,
			bool(observed && (s.stale_catalog || age >= State::catalog_lifetime)), s.catalog_failed,
			s.archive_healthy == false, bool(s.loading), bool(s.pricing)};
	}
	void Market::tick()
	{
		auto& s = *state_;
		auto now = uv_now(&s.loop);
		if (!s.indexing && !s.loading && !s.joining && !s.pricing && !s.projecting && s.waiting.empty() && !s.saving &&
			now - s.last_read >= (s.player.stock() ? 3600000u : 60000u))
		{
			s.identities.reset();
			s.catalog.reset();
			s.variants_due = 0;
			s.items.reset();
			s.raw_listings.reset();
			s.restored = false;
			s.catalog_due = 0;
			if (!s.prices->empty())
			{
				++s.market_revision;
				s.prices = std::make_shared<Prices>();
			}
			s.books.clear();
			s.unavailable.clear();
		}
	}
	void Market::stop(std::move_only_function<void()> drained)
	{
		if (!state_) return drained();
		state_->stopped = true;
		state_->waiting.clear();
		state_->release();
		uv_close(reinterpret_cast<uv_handle_t*>(&state_->timer), nullptr);
		state_->drained = std::move(drained);
		state_->save_next();
	}
} // namespace retinue::service
