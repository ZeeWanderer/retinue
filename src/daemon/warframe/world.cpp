module;
#include <algorithm>
#include <charconv>
#include <chrono>
#include <array>
#include <string_view>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <functional>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>
#include <yyjson.h>

module retinue.daemon.warframe.world;
import retinue.protocol.warframe.alerts;
import retinue.daemon.warframe.alerts;
import retinue.daemon.reads;
import retinue.daemon.files;
import retinue.daemon.query;
import retinue.daemon.http;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.products;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.world_data_p;

namespace retinue::service
{
	Answer World::Edition::stamp(Answer answer) const
	{
		if (answer)
			if (auto* page = std::get_if<DatasetPage>(&*answer))
			{
				page->world_revision = world_revision;
				page->stale_observed_ms = stale_observed_ms;
			}
		return answer;
	}

	Answer World::Document::challenges(compute::Team& team, ReadDataset const& op, query::Scan& scan, yyjson_val* root,
		std::span<Loadout const> weeks) const
	{
		if (!labels) return std::unexpected(Fault::invalid);
		return world_data::activities(team, op, scan, root, labels->nodes, labels->terms, {}, {}, weeks);
	}

	namespace
	{
		constexpr unsigned world_limit = max_world_document, nodes_limit = 4u << 20;
		struct Refresh
		{
			Result<Observation> observed;
			unsigned delay;
			bool updated_nodes;
			std::uint64_t stale_observed_ms{};
		};
		struct PublicFeeds
		{
			std::string world = "https://api.warframe.com/cdn/worldState.php";
			std::string data = "https://raw.githubusercontent.com/WFCD/warframe-worldstate-data/master/data/";
			std::string trader = "https://content.warframe.com/dynamic/traderInventory.php";
			std::string nodes;

			PublicFeeds()
			{
				if (auto* mirror = std::getenv("RETINUE_WARFRAME_FEED"))
				{
					world = std::string(mirror) + "/worldState.php";
					trader = std::string(mirror) + "/traderInventory.php";
					data = std::string(mirror) + "/";
				}
				nodes = data + "solNodes.json";
			}
		};

		std::uint64_t utc_ms()
		{
			using namespace std::chrono;
			return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
		}

		struct Archive
		{
			std::shared_ptr<std::string const> bytes;
			std::uint64_t observed_ms{};
		};

		// Bind the saved observation to its provider, timestamp and exact bytes.
		// Only validated public documents get here, never HTTP headers or player inputs.
		bool save(std::string const& path, std::string_view bytes)
		{
			// Reserve the 20 decimal digits up front rather than copying a large response twice.
			auto record = std::format("{:020}\n{}\n{}", 0, utc_ms(), bytes);
			std::format_to(record.begin(), "{:020}", content_revision(std::string_view(record).substr(21)));
			return replace_cache(path, record);
		}

		Archive restore(std::string const& path, unsigned limit)
		{
			auto data = read_regular(path, limit + 48);
			std::string_view rest = data;
			auto number = [&]() -> std::uint64_t
			{
				std::uint64_t value{};
				auto end = rest.data() + rest.size();
				auto [p, ec] = std::from_chars(rest.data(), end, value);
				if (ec != std::errc{} || p == end || *p != '\n') return 0;
				rest.remove_prefix(p + 1 - rest.data());
				return value;
			};
			auto digest = number();
			if (!digest || digest != content_revision(rest)) return {};
			auto observed = number();
			if (!observed || observed > utc_ms() || rest.empty() || rest.size() > limit) return {};
			data.erase(0, data.size() - rest.size());
			return {std::make_shared<std::string const>(std::move(data)), observed};
		}

		bool valid_stock(std::string const& bytes)
		{
			auto data = world_data::parse(bytes);
			auto* rows = yyjson_doc_get_root(data.get());
			if (!yyjson_is_arr(rows) || yyjson_arr_size(rows) > 4096) return false;
			auto it = yyjson_arr_iter_with(rows);
			while (auto* entry = yyjson_arr_iter_next(&it))
				if (world_data::field(entry, "ItemType").empty()) return false;
			return true;
		}

		Answer records(compute::Team& team, ReadDataset const& op, World::Edition edition, std::string const& bytes,
			Nodes const& labels, world_data::Labels const& terms, ItemPin const& catalog, ModPin const& mods)
		{
			auto key = edition.cursor;
			if (catalog || mods)
				key.revision = content_revision(std::format(
					"{}:{}:{}", edition.cursor.revision, catalog ? catalog->revision : 0, mods ? mods->revision : 0));
			for (auto const& source : terms.sources)
				key.revision = content_revision(
					std::format("{}:{}:{}", key.revision, unsigned(source->vocabulary), source->revision));
			if (!op.language.empty() && op.language != "en")
				key.revision = content_revision(std::format("{}:language:{}", key.revision, op.language));
			return edition.stamp(world_records(team, op, key, bytes, labels, terms, catalog, mods));
		}

		Answer query_fissures(
			compute::Team& team, ReadDataset const& op, Cursor cursor, std::vector<Fissure> const& rows)
		{
			using query::Cell;
			return query::read(team, op, cursor, rows,
				[](Fissure const& row)
				{
					return std::array<Cell, 7>{
						row.id, row.tier, row.mission, row.node, row.code, row.expiry_ms, row.hard};
				});
		}

		Answer query_calendar(compute::Team& team, ReadDataset const& op, Calendar const& calendar)
		{
			using query::Cell;
			std::vector<Calendar::Entry const*> entries;
			for (auto& item : calendar.items)
				if ((item.kind == "cycle") == (op.dataset == "cycles")) entries.push_back(&item);
			return query::read(team, op, calendar.cursor, entries,
				[](auto* row)
				{
					return std::array<Cell, 7>{
						row->id, row->kind, row->name, row->phase, row->node, row->starts_ms, row->expiry_ms};
				});
		}
	} // namespace

	std::uint64_t project_calendar(Calendar& calendar, Schedule const& schedule, std::uint64_t now)
	{
		using namespace std::chrono;
		auto next = UINT64_MAX;
		std::vector<Calendar::Entry> items;
		auto cycle = [&](char const* id, char const* name, std::uint64_t anchor, unsigned first, unsigned second,
						 char const* a, char const* b)
		{
			auto period = first + second;
			auto offset = (now % period + period - anchor % period) % period;
			auto start = now - offset;
			bool initial = offset < first;
			auto end = start + (initial ? first : period);
			items.push_back({id, "cycle", name, initial ? a : b, {}, start + (initial ? 0 : first), end});
			next = std::min(next, end);
		};
		constexpr auto vallis = sys_days(2018y / November / 10) + 8h + 13min + 48s;
		cycle("earth", "Earth", 0, 14400000, 14400000, "day", "night");
		if (schedule.cetus) cycle("cetus", "Cetus", schedule.cetus, 6000000, 3000000, "day", "night");
		cycle("vallis", "Vallis", duration_cast<milliseconds>(vallis.time_since_epoch()).count(), 400000, 1200000,
			"warm", "cold");
		if (schedule.cetus) cycle("cambion", "Cambion", schedule.cetus, 6000000, 3000000, "fass", "vome");
		for (auto& row : schedule.windows)
		{
			if (row.expiry_ms <= now) continue;
			auto& item = items.emplace_back(row);
			bool upcoming = row.starts_ms > now;
			item.phase = upcoming ? "upcoming" : "active";
			next = std::min(next, upcoming ? row.starts_ms : row.expiry_ms);
		}
		if (!calendar.cursor.revision || calendar.items != items)
		{
			++calendar.cursor.revision;
			calendar.items = std::move(items);
		}
		return next;
	}

	struct World::State
	{
		uv_loop_t& loop;
		Jobs& jobs;
		Http& http;
		Reads& reads;
		ItemSource& items;
		Send send;
		Fissures current;
		Calendar calendar;
		Cursor document_cursor;
		std::shared_ptr<std::string const> document;
		std::optional<Schedule> schedule;
		std::uint64_t transition{};
		PublicFeeds feeds;
		std::string world_path, nodes_path, directory;
		ProductSource<Archive> trader;
		std::map<world_data::Vocabulary, ProductSource<world_data::DictionaryPin>> dictionaries;
		std::uint64_t stale_observed_ms{};
		Alerts delivery;
		Nodes nodes;
		std::uint64_t next{}, nodes_due{};
		Http::Ticket world_ticket{}, nodes_ticket{};
		std::optional<compute::Submission> running;
		std::map<std::uint64_t, Cursor> waiting;
		std::map<std::uint64_t, Cursor> calendars;
		struct Query
		{
			ReadDataset op;
			Projection project;
		};
		std::map<std::uint64_t, Query> queries;
		std::set<std::uint64_t> refreshes, node_requests;
		std::map<std::string, std::uint64_t> seen;
		std::vector<FissureFilter> filters;
		bool seeded{}, unavailable{}, stopped{}, withdrawn{};

		State(uv_loop_t& l, Jobs& j, Http& h, Reads& r, ItemSource& catalog, std::string const& path,
			std::uint64_t epoch, Send callback, std::function<void(char const*)> warn)
			: loop(l), jobs(j), http(h), reads(r), items(catalog), send(std::move(callback)), current{{epoch, 0}, {}},
			  calendar{{epoch, 0}, {}}, document_cursor{epoch, 0},
			  world_path(std::format("{}/world-{}", path, content_revision(feeds.world))),
			  nodes_path(std::format("{}/nodes-{}", path, content_revision(feeds.nodes))), directory(path),
			  trader(loop, jobs, 60000, [this](auto& graph) { return inventory(graph, false); })
		{
			delivery.start(loop, std::move(warn));
		}

		void release()
		{
			if (running)
			{
				withdrawn = true;
				running->stop.request_stop();
			}
			http.cancel(std::exchange(world_ticket, 0));
			http.cancel(std::exchange(nodes_ticket, 0));
		}

		bool needed() const
		{
			return !node_requests.empty() || !refreshes.empty() || !filters.empty() || !waiting.empty() ||
			       !calendars.empty() || !queries.empty();
		}

		void advance()
		{
			// Provider freshness controls network traffic, not a mission's lifetime.
			auto now = utc_ms();
			if (now >= transition && schedule) transition = project_calendar(calendar, *schedule, now);
			if (current.items.empty()) return;
			auto first = std::ranges::find_if(current.items, [&](auto& item) { return item.expiry_ms > now; });
			if (first == current.items.begin()) return;
			current.items.erase(current.items.begin(), first);
			++current.cursor.revision;
		}

		void observe()
		{
			if (filters.empty() || stale_observed_ms) return;
			auto now = uv_now(&loop);
			std::erase_if(seen, [now](auto& item) { return now - item.second >= 3 * 60 * 60 * 1000; });
			for (auto& item : current.items)
			{
				auto fresh = seen.insert_or_assign(item.id, now).second;
				if (seeded && fresh &&
					std::ranges::any_of(filters, [&](auto& filter) { return matches(item, filter); }))
					delivery.enqueue(alert_text(item));
			}
			seeded = true;
		}

		auto dictionary(
			compute::Graph& graph, world_data::Vocabulary vocabulary, std::string const& url, bool strict = false)
		{
			using namespace world_data;
			struct Local
			{
				DictionaryPin pin;
				bool fresh;
			};
			auto path = std::format("{}/labels-{}", directory, content_revision(url));
			constexpr auto limit = 4u << 20;
			auto archive =
				graph.blocking([path, strict](std::stop_token) { return strict ? Archive{} : restore(path, limit); });
			auto local = graph.produce(
				[vocabulary](compute::Team&, Archive const& cached)
				{
					auto pin = cached.bytes ? decode_dictionary(vocabulary, *cached.bytes) : DictionaryPin{};
					return Local{pin, pin && utc_ms() < cached.observed_ms + 86400000};
				},
				archive);
			auto source = jobs.reactor<HttpResponse>(
				graph,
				[this, url](auto done, Local const& local)
				{
					if (stopped) return;
					if (local.fresh) return done(HttpResponse{});
					http.read({Provider::wf_community, url, limit},
						[done = std::move(done)](HttpResponse response) mutable { done(std::move(response)); });
				},
				local);
			auto updated = graph.produce([vocabulary](compute::Team&, HttpResponse const& response)
				{ return response.status == 200 ? decode_dictionary(vocabulary, response.body()) : DictionaryPin{}; },
				source);
			return graph.blocking(
				[path, strict](std::stop_token stop, DictionaryPin const& pin, HttpResponse const& response,
					Local const& cached) -> Result<DictionaryPin>
				{
					if (!pin && !cached.pin) return fail(Errc::decode, "world labels unavailable");
					if (pin && !stop.stop_requested() && !save(path, response.body()) && strict)
						return fail(Errc::io, "cannot save world labels");
					return pin ? pin : cached.pin;
				},
				updated, source, local);
		}

		auto& labels_for(world_data::Vocabulary key, char const* file)
		{
			auto [it, _] = dictionaries.try_emplace(key, loop, jobs, 3600000,
				[this, key, url = feeds.data + file](compute::Graph& g) { return dictionary(g, key, url); });
			return it->second;
		}

		// Localized queries share their reference data across readers, not the
		// live observation's lifetime, publication deadline or failure status.
		auto vocabulary(compute::Graph& graph, std::string_view dataset, bool offline = false)
		{
			using namespace world_data;
			std::vector<compute::Product<DictionaryPin>> sources;
			auto add = [&](Vocabulary key, char const* file)
			{
				if (!offline) return sources.push_back(labels_for(key, file).optional(graph));
				auto path = std::format("{}/labels-{}", directory, content_revision(feeds.data + file));
				auto local = graph.blocking([path](std::stop_token) { return restore(path, 4u << 20); });
				sources.push_back(graph.produce([key](compute::Team&, Archive const& archive)
					{ return archive.bytes ? decode_dictionary(key, *archive.bytes) : DictionaryPin{}; }, local));
			};
			if (dataset == "sorties" || dataset == "lite-sorties") add(Vocabulary::sortie, "sortieData.json");
			if (dataset == "syndicate-missions") add(Vocabulary::syndicate, "syndicatesData.json");
			if (dataset == "global-upgrades") add(Vocabulary::upgrade, "upgradeTypes.json");
			if (dataset == "archimedea" || dataset == "invasions" || dataset == "alerts")
				add(Vocabulary::faction, "factionsData.json");
			if (dataset == "archimedea" || dataset == "invasions" || dataset == "alerts" ||
				dataset == "announcements" || dataset == "global-upgrades" || dataset == "calendar" ||
				dataset == "goals" || dataset == "in-game-market" || dataset == "library" || dataset == "descents" ||
				dataset == "daily-deals" || dataset == "flash-sales" || dataset == "prime-vault" ||
				dataset.ends_with("-items"))
				add(Vocabulary::language, "languages.json");
			if (sources.empty()) return graph.input(Labels{});
			return graph.gather<DictionaryPin>(sources,
				[](compute::Team&, compute::Reads<DictionaryPin> pins)
				{
					Labels labels;
					for (unsigned i = 0; i < pins.size(); ++i)
						if (pins[i]) labels.sources.push_back(pins[i]);
					return labels;
				});
		}

		compute::Product<Archive> inventory(compute::Graph& graph, bool strict)
		{
			auto source = jobs.reactor<HttpResponse>(graph,
				[this](auto done)
				{
					if (stopped) return;
					http.read({Provider::wf_world, feeds.trader, world_limit},
						[done = std::move(done)](HttpResponse value) mutable { done(std::move(value)); });
				});
			auto path = std::format("{}/trader-{}", directory, content_revision(feeds.trader));
			return graph.blocking(
				[path, strict](std::stop_token stop, HttpResponse const& data) -> Result<Archive>
				{
					if (data.status == 200 && valid_stock(data.body()))
					{
						if (!stop.stop_requested() && !save(path, data.body()) && strict)
							return fail(Errc::io, "cannot save trader inventory");
						return Archive{data.bytes, 0};
					}
					if (!strict)
					{
						auto prior = restore(path, world_limit);
						if (prior.bytes && valid_stock(*prior.bytes)) return prior;
					}
					return fail(Errc::decode, "trader inventory unavailable");
				},
				source);
		}

		void export_snapshot(std::uint64_t id, KnowledgeSource source)
		{
			compute::Graph graph;
			auto download = jobs.reactor<HttpResponse>(graph,
				[this, source](auto done)
				{
					if (stopped) return;
					http.read({Provider::wf_world, source == KnowledgeSource::trader ? feeds.trader : feeds.world,
								  world_limit},
						[done = std::move(done)](HttpResponse value) mutable { done(std::move(value)); });
				});
			auto receipt = graph.produce(
				[source](compute::Team&, HttpResponse const& response) -> Answer
				{
					if (response.status != 200 || !response.bytes) return std::unexpected(Fault::provider);
					if (source == KnowledgeSource::trader)
					{
						if (!valid_stock(*response.bytes)) return std::unexpected(Fault::provider);
					}
					else
					{
						auto world = decode_world(response.bytes);
						if (!world || !world->missions_valid || !world->schedule)
							return std::unexpected(Fault::provider);
					}
					return KnowledgeReceipt{source, *response.bytes};
				},
				download);
			reads.submit(id, std::move(graph), receipt);
		}

		// Only the combined projection needs mission labels. Archive queries may
		// reuse saved dictionaries, but must never demand an online refresh.
		auto personal(compute::Graph& graph, ReadDataset const& op, compute::Product<Document> document)
		{
			if (op.dataset != "archimedea-personal") return document;
			auto terms = vocabulary(graph, "archimedea", bool(op.snapshot));
			auto archive = op.snapshot ? graph.blocking([path = nodes_path](std::stop_token)
											 { return restore(path, nodes_limit); }) :
			                             graph.input(Archive{});
			return graph.produce(
				[current = op.snapshot ? Nodes{} : nodes](
					compute::Team&, Document const& source, world_data::Labels const& terms, Archive const& saved)
				{
					auto doc = source;
					auto& revision = doc.edition.cursor.revision;
					auto nodes = saved.bytes ? decode_nodes(*saved.bytes) : current;
					if (saved.bytes && nodes)
						revision = content_revision(std::format("{}:{}", revision, content_revision(*saved.bytes)));
					for (auto& dictionary : terms.sources)
						revision = content_revision(
							std::format("{}:{}:{}", revision, unsigned(dictionary->vocabulary), dictionary->revision));
					doc.labels = std::make_shared<ChallengeLabels const>(std::move(nodes), terms);
					return doc;
				},
				document, terms, archive);
		}

		// File-backed requests never join the alert stream or demand provider refreshes.
		// Carry the edition through the same graph as dependent player projections.
		void snapshot(std::uint64_t id, ReadDataset op, Projection project)
		{
			if (op.offset && !op.as_of_ms) return send(id, std::unexpected(Fault::invalid));
			if (!op.as_of_ms) op.as_of_ms = utc_ms();
			compute::Graph graph;
			auto file = graph.blocking(
				[path = op.snapshot->path](std::stop_token) -> Result<Archive>
				{
					struct stat info{};
					auto bytes = read_regular(path, world_limit, &info);
					if (bytes.empty()) return fail(Errc::io, "cannot read world snapshot");
					auto modified = info.st_mtim.tv_sec < 0 ?
					                    0 :
					                    std::uint64_t(info.st_mtim.tv_sec) * 1000 + info.st_mtim.tv_nsec / 1000000;
					return Archive{std::make_shared<std::string const>(std::move(bytes)), modified};
				});
			auto input = graph.produce(
				[epoch = document_cursor.epoch, file = *op.snapshot, at = op.as_of_ms,
					stock = op.dataset == "trader-items"](compute::Team&, Archive const& data)
				{
					auto time = data.observed_ms;
					bool expired = file.ttl_seconds && (time > at || at - time >= file.ttl_seconds * 1000ULL);
					auto revision = content_revision(std::format("snapshot:{}:{}:{}:{}:{}", stock,
						content_revision(file.path), content_revision(*data.bytes), time, expired));
					return Document{{{epoch, revision}, expired ? std::max<std::uint64_t>(1, time) : 0}, data.bytes};
				},
				file);
			if (project)
			{
				auto verified = graph.produce(
					[](compute::Team&, Document const& doc) -> Result<Document>
					{
						if (!decode_world(doc.bytes)) return fail(Errc::decode, "not a world snapshot");
						return doc;
					},
					input);
				auto selected = personal(graph, op, verified);
				return project(id, std::move(op), std::move(graph), selected);
			}
			auto labels =
				op.dataset == "trader-items" || op.dataset == "world" || op.dataset == "circuit" ?
					graph.input(Archive{}) :
					graph.blocking([path = nodes_path](std::stop_token) { return restore(path, nodes_limit); });
			auto terms = vocabulary(graph, op.dataset, true);
			auto page = graph.produce(
				[op = std::move(op)](compute::Team& team, Document const& doc, Archive const& labels,
					world_data::Labels const& terms) -> Answer
				{
					auto edition = doc.edition;
					auto nodes = labels.bytes ? decode_nodes(*labels.bytes) : Nodes{};
					if (nodes)
						edition.cursor.revision = content_revision(
							std::format("{}:{}", edition.cursor.revision, content_revision(*labels.bytes)));
					if (op.dataset == "trader-items")
					{
						if (!valid_stock(*doc.bytes)) return std::unexpected(Fault::provider);
					}
					else
					{
						auto observed = decode_world(doc.bytes, op.as_of_ms);
						if (!observed) return std::unexpected(Fault::provider);
						if (op.dataset == "fissures" || op.dataset == "cycles" || op.dataset == "events")
						{
							auto world = resolve_world(std::move(*observed), nodes);
							if (op.dataset == "fissures")
							{
								if (!world.missions_valid) return std::unexpected(Fault::provider);
								return edition.stamp(query_fissures(team, op, edition.cursor, world.items));
							}
							if (!world.schedule) return std::unexpected(Fault::provider);
							Calendar events;
							project_calendar(events, *world.schedule, op.as_of_ms);
							events.cursor = edition.cursor;
							return edition.stamp(query_calendar(team, op, events));
						}
					}
					return records(team, op, edition, *doc.bytes, nodes, terms, {}, {});
				},
				input, labels, terms);
			reads.submit(id, std::move(graph), page);
		}

		void stock(std::uint64_t id, ReadDataset op)
		{
			if (op.offset && !op.as_of_ms) return send(id, std::unexpected(Fault::invalid));
			if (!op.as_of_ms) op.as_of_ms = utc_ms();
			compute::Graph graph;
			auto labels = vocabulary(graph, op.dataset);
			auto page = graph.produce(
				[epoch = document_cursor.epoch, op = std::move(op)](compute::Team& team, Archive const& stock,
					ItemPin const& catalog, ModPin const& mods, world_data::Labels const& terms)
				{
					auto revision = std::format("{}:{}:{}:{}", content_revision(*stock.bytes), stock.observed_ms,
						catalog ? catalog->revision : 0, mods ? mods->revision : 0);
					for (auto& source : terms.sources) revision += ":" + std::to_string(source->revision);
					Edition edition{{epoch, content_revision(revision)}, stock.observed_ms};
					return edition.stamp(
						world_records(team, op, edition.cursor, *stock.bytes, {}, terms, catalog, mods));
				},
				trader.acquire(graph), items.names(graph), items.mod_names(graph), labels);
			reads.submit(id, std::move(graph), page);
		}

		void reload(std::uint64_t id, KnowledgeSource source)
		{
			compute::Graph graph;
			auto receipt = [source](compute::Team&, auto const&) -> Answer
			{
				return KnowledgeReceipt{source};
			};
			auto publish = [](auto const&, auto const*) {};
			if (source == KnowledgeSource::trader)
			{
				auto pin = trader.revalidate(graph, [this](auto& g) { return inventory(g, true); }, publish);
				auto result = graph.produce(receipt, pin);
				return reads.submit(id, std::move(graph), result);
			}
			constexpr auto language = world_data::Vocabulary::language;
			auto checked =
				labels_for(language, "languages.json")
					.revalidate(
						graph,
						[this](auto& g)
						{
							return dictionary(g, world_data::Vocabulary::language, feeds.data + "languages.json", true);
						},
						publish);
			auto result = graph.produce(receipt, checked);
			reads.submit(id, std::move(graph), result);
		}

		void reply()
		{
			for (auto id : std::exchange(refreshes, {}))
			{
				if (unavailable || stale_observed_ms) send(id, std::unexpected(Fault::provider));
				else send(id, KnowledgeReceipt{KnowledgeSource::world});
			}
			if (!queries.empty())
			{
				std::shared_ptr<Fissures const> pin;
				std::shared_ptr<Calendar const> events;
				for (auto& [id, request] : std::exchange(queries, {}))
				{
					auto& op = request.op;
					bool source = op.dataset != "fissures" && op.dataset != "cycles" && op.dataset != "events";
					if (source ? !document : (op.dataset == "fissures" ? unavailable : !schedule))
					{
						send(id, std::unexpected(Fault::provider));
						continue;
					}
					compute::Graph graph;
					if (source)
					{
						Edition edition{document_cursor, stale_observed_ms};
						// Phase, relative filters and weekly choices share the first page's clock.
						if (op.dataset != "world" && !op.as_of_ms)
						{
							if (op.offset)
							{
								send(id, std::unexpected(Fault::invalid));
								continue;
							}
							op.as_of_ms = utc_ms();
						}
						if (request.project)
						{
							auto input = personal(graph, op, graph.input(Document{edition, document}));
							request.project(id, std::move(op), std::move(graph), input);
							continue;
						}
						bool offers = op.dataset.ends_with("-items");
						bool store = offers || op.dataset == "daily-deals" || op.dataset == "flash-sales";
						bool rewards = op.dataset == "invasions" || op.dataset == "alerts" || op.dataset == "goals";
						auto names = store   ? items.names(graph) :
						             rewards ? items.reward_names(graph) :
						                       graph.input(ItemPin{});
						auto mods = offers ? items.mod_names(graph) : graph.input(ModPin{});
						auto terms = vocabulary(graph, op.dataset);
						auto page = graph.produce(
							[bytes = document, labels = nodes, edition, op = std::move(op)](compute::Team& team,
								ItemPin const& catalog, ModPin const& mods, world_data::Labels const& terms)
							{ return records(team, op, edition, *bytes, labels, terms, catalog, mods); },
							names, mods, terms);
						reads.submit(id, std::move(graph), page);
						continue;
					}
					if (op.dataset != "fissures")
					{
						if (!events) events = std::make_shared<Calendar const>(calendar);
						auto page = graph.produce(
							[events, edition = Edition{calendar.cursor, stale_observed_ms, document_cursor.revision},
								op = std::move(op)](compute::Team& team)
							{ return edition.stamp(query_calendar(team, op, *events)); });
						reads.submit(id, std::move(graph), page);
						continue;
					}
					if (!pin) pin = std::make_shared<Fissures const>(current);
					auto page = graph.produce(
						[pin, edition = Edition{current.cursor, stale_observed_ms, document_cursor.revision},
							op = std::move(op)](compute::Team& team)
						{ return edition.stamp(query_fissures(team, op, edition.cursor, pin->items)); });
					reads.submit(id, std::move(graph), page);
				}
			}
			auto publish = [this](auto& readers, auto const& page, bool failed)
			{
				for (auto it = readers.begin(); it != readers.end();)
				{
					auto [peer, cursor] = *it;
					if (!failed && cursor == page.cursor && cursor.revision)
					{
						++it;
						continue;
					}
					it = readers.erase(it);
					if (failed) send(peer, std::unexpected(Fault::provider));
					else send(peer, page);
				}
			};
			publish(waiting, current, unavailable || stale_observed_ms);
			publish(calendars, calendar, !schedule || stale_observed_ms);
		}

		void complete(Result<Refresh> value, bool requested_nodes)
		{
			running.reset();
			// A failed dependency also requests stop. Only an actual withdrawal
			// may skip provider backoff and restart for a new subscriber.
			if (std::exchange(withdrawn, false)) return pump();
			auto now = uv_now(&loop);
			if (requested_nodes) nodes_due = now + 60000;
			const bool valid = value && value->observed;
			auto stamp = valid ? value->stale_observed_ms : 0;
			if (stamp != stale_observed_ms)
			{
				// A continuation must not combine live and last-known rows, even
				// when the payload happens to be byte-identical.
				++document_cursor.revision;
				++current.cursor.revision;
				++calendar.cursor.revision;
				stale_observed_ms = stamp;
			}
			unavailable = !valid || !value->observed->missions_valid;
			next = now + 1000ULL * (value ? value->delay : 10u);
			if (!valid)
			{
				document.reset();
				schedule.reset();
			}
			else
			{
				auto& data = *value->observed;
				if (document != data.document || value->updated_nodes) ++document_cursor.revision;
				document = std::move(data.document);
				if (value->updated_nodes)
				{
					nodes = std::move(data.nodes);
					if (!stale_observed_ms) nodes_due = now + 24 * 60 * 60 * 1000;
				}
				if (!unavailable && (!current.cursor.revision || data.items != current.items))
				{
					current.items = std::move(data.items);
					++current.cursor.revision;
				}
				schedule = std::move(data.schedule);
				transition = 0;
				advance();
				if (!unavailable) observe();
			}
			reply();
		}

		auto fetch(
			compute::Graph& graph, Provider provider, std::string const& url, std::size_t limit, Http::Ticket& ticket)
		{
			return jobs.reactor<HttpResponse>(graph,
				[this, provider, &url, limit, &ticket](compute::Completion<HttpResponse> done)
				{
					ticket = http.read({provider, url, limit},
						[&ticket, done = std::move(done)](HttpResponse response) mutable
						{
							ticket = 0;
							done(std::move(response));
						});
				});
		}

		// Serialize explicit node checks with world polls, but never fetch or
		// advance the world clock as a side effect of a label-only request.
		void refresh_nodes()
		{
			compute::Graph graph;
			auto source = fetch(graph, Provider::wf_community, feeds.nodes, nodes_limit, nodes_ticket);
			auto updated = graph.produce(
				[bytes = document](compute::Team&, HttpResponse const& response) -> Result<Observation>
				{
					auto labels = response.status == 200 ? decode_nodes(response.body()) : Nodes{};
					if (!labels) return fail(Errc::decode, "invalid mission labels");
					if (!bytes) return resolve_world(Observation{}, labels);
					auto raw = decode_world(bytes);
					if (!raw) return std::unexpected(raw.error());
					return resolve_world(std::move(*raw), labels);
				},
				source);
			auto saved = graph.blocking(
				[path = nodes_path](std::stop_token stop, HttpResponse const& data, Observation const&) -> Result<bool>
				{
					if (stop.stop_requested() || !save(path, data.body()))
						return fail(Errc::io, "cannot save mission labels");
					return true;
				},
				source, updated);
			auto ready =
				graph.produce([](compute::Team&, Observation const& next, bool) { return next; }, updated, saved);
			auto finish = [this](Result<Observation> value)
			{
				running.reset();
				if (std::exchange(withdrawn, false)) return pump();
				if (value)
				{
					nodes = std::move(value->nodes);
					nodes_due = uv_now(&loop) + 86400000;
					if (document)
					{
						++document_cursor.revision;
						if (value->missions_valid && current.items != value->items)
						{
							current.items = std::move(value->items);
							++current.cursor.revision;
						}
						schedule = std::move(value->schedule);
						transition = 0;
						advance();
					}
				}
				for (auto id : std::exchange(node_requests, {}))
				{
					if (value) send(id, KnowledgeReceipt{KnowledgeSource::nodes});
					else send(id, std::unexpected(Fault::provider));
				}
				pump();
			};
			auto job = jobs.submit(std::move(graph), ready, finish);
			if (job) running = std::move(*job);
			else finish(std::unexpected(job.error()));
		}

		void pump()
		{
			if (stopped) return;
			if (!needed()) return release();
			if (running) return;
			if (!node_requests.empty()) return refresh_nodes();
			auto now = uv_now(&loop);
			if (now < next)
			{
				advance();
				return reply();
			}

			compute::Graph graph;
			auto world = fetch(graph, Provider::wf_world, feeds.world, world_limit, world_ticket);
			auto missions = graph.produce(
				[previous = document](compute::Team&, HttpResponse const& response)
				{
					// Keep the provider's retry deadline even when validation fails.
					struct Data
					{
						Result<Observation> entries;
						unsigned delay;
					};
					if (response.status == 200)
					{
						auto rows = decode_world(previous && *previous == response.body() ? previous : response.bytes);
						if (rows)
							return Data{std::move(rows), std::clamp(response.fresh_seconds.value_or(60), 1u, 60u)};
					}
					return Data{fail(Errc::decode, "invalid world response"), std::max(10u, response.retry_seconds)};
				},
				world);

			auto archive = graph.blocking(
				[path = world_path, previous = document](std::stop_token stop, auto const& data)
				{
					if (stop.stop_requested()) return Archive{};
					if (!data.entries) return restore(path, world_limit);
					auto& observation = *data.entries;
					if (observation.missions_valid && observation.schedule && observation.document != previous)
						save(path, *observation.document);
					return Archive{};
				},
				missions);

			auto labels = graph.input(nodes);
			bool requested_nodes = now >= nodes_due;
			if (requested_nodes)
			{
				auto source = fetch(graph, Provider::wf_community, feeds.nodes, nodes_limit, nodes_ticket);
				auto decoded = graph.produce(
					[previous = nodes](compute::Team&, HttpResponse const& response)
					{
						if (response.status == 200)
							if (auto updated = decode_nodes(response.body())) return updated;
						return previous;
					},
					source);
				auto saved = graph.blocking(
					[path = nodes_path, previous = nodes](
						std::stop_token stop, HttpResponse const& response, Nodes const& known)
					{
						if (stop.stop_requested()) return Archive{};
						if (!known) return restore(path, nodes_limit);
						if (known != previous) save(path, response.body());
						return Archive{};
					},
					source, decoded);
				labels = graph.produce([](compute::Team&, Nodes const& known, Archive const& fallback)
					{ return fallback.bytes ? decode_nodes(*fallback.bytes) : known; }, decoded, saved);
			}
			auto resolved = graph.produce(
				[previous = nodes](compute::Team&, auto const& world, Nodes const& known, Archive const& fallback)
				{
					if (fallback.bytes)
					{
						auto rows = decode_world(fallback.bytes);
						if (rows && rows->missions_valid && rows->schedule)
							return Refresh{resolve_world(std::move(*rows), known), world.delay, known != previous,
								fallback.observed_ms};
					}
					if (!world.entries) return Refresh{std::unexpected(world.entries.error()), world.delay, false};
					return Refresh{resolve_world(*world.entries, known), world.delay, known != previous};
				},
				missions, labels, archive);
			auto job = jobs.submit(std::move(graph), resolved,
				[this, requested_nodes](Result<Refresh> data) { complete(std::move(data), requested_nodes); });
			if (job) running = std::move(*job);
			else
			{
				unavailable = true;
				document.reset();
				schedule.reset();
				next = now + 1000;
				reply();
			}
		}
	};

	World::World() = default;
	World::~World() = default;
	void World::start(uv_loop_t& loop, Jobs& jobs, Http& http, Reads& reads, ItemSource& items, std::string const& path,
		std::uint64_t epoch, Send send, std::function<void(char const*)> warn)
	{
		state_ = std::make_unique<State>(loop, jobs, http, reads, items, path, epoch, std::move(send), std::move(warn));
	}
	void World::policy(Notifications const& settings, bool desktop)
	{
		auto& s = *state_;
		if (s.stopped) return;
		if (settings.mode == Mode::persistent || (settings.mode == Mode::session && desktop))
		{
			s.filters = settings.filters;
			if (!s.seeded && !s.unavailable && uv_now(&s.loop) < s.next) s.observe();
		}
		else
		{
			s.filters.clear();
			s.seen.clear();
			s.seeded = false;
			s.delivery.stop();
		}
		s.pump();
	}
	void World::read(std::uint64_t id, ReadDataset query, Projection project)
	{
		if (query.snapshot) return state_->snapshot(id, std::move(query), std::move(project));
		if (query.dataset == "trader-items") return state_->stock(id, std::move(query));
		if (query.dataset == "teshin")
		{
			// Teshin is a local rotation, not a subscriber to the world provider.
			if (query.offset && !query.as_of_ms) return state_->send(id, std::unexpected(Fault::invalid));
			if (!query.as_of_ms) query.as_of_ms = utc_ms();
			compute::Graph graph;
			auto page =
				graph.produce([epoch = state_->document_cursor.epoch, op = std::move(query)](compute::Team& team)
					{ return Edition{{epoch, 1}, 0}.stamp(world_data::teshin(team, op, {epoch, 1})); });
			state_->reads.submit(id, std::move(graph), page);
			return;
		}
		state_->queries.try_emplace(id, std::move(query), std::move(project));
		state_->pump();
	}
	compute::Product<AssetNamesPin> World::cached_nodes(compute::Graph& graph) const
	{
		auto saved = state_->nodes ? graph.input(Archive{}) :
		                             graph.blocking([path = state_->nodes_path](std::stop_token)
										 { return restore(path, nodes_limit); });
		return graph.produce(
			[current = state_->nodes](compute::Team&, Archive const& saved) -> AssetNamesPin
			{
				auto nodes = saved.bytes ? decode_nodes(*saved.bytes) : current;
				if (!nodes) return {};
				auto names = std::make_shared<AssetNames>();
				for (auto& [id, node] : *nodes) names->entries.try_emplace(AssetNames::key(id), node.name);
				names->seal();
				return names;
			},
			saved);
	}

	void World::refresh(std::uint64_t id, RefreshKnowledge request)
	{
		auto& s = *state_;
		auto source = request.source;
		if (request.export_snapshot) return s.export_snapshot(id, source);
		if (source == KnowledgeSource::trader || source == KnowledgeSource::languages) return s.reload(id, source);
		if (source == KnowledgeSource::nodes)
		{
			s.node_requests.insert(id);
			return s.pump();
		}
		s.refreshes.insert(id);
		if (!s.unavailable && !s.stale_observed_ms) s.next = 0;
		s.pump();
	}
	void World::watch(std::uint64_t id, Cursor applied)
	{
		state_->waiting.emplace(id, applied);
		state_->pump();
	}
	void World::calendar(std::uint64_t id, Cursor applied)
	{
		state_->calendars.emplace(id, applied);
		state_->pump();
	}
	void World::cancel(std::uint64_t id)
	{
		auto& s = *state_;
		if ((s.node_requests.erase(id) || s.refreshes.erase(id) || s.waiting.erase(id) || s.calendars.erase(id) ||
				s.queries.erase(id)) &&
			!s.needed())
			s.release();
	}
	void World::tick()
	{
		auto& s = *state_;
		s.delivery.tick();
		s.trader.retire();
		for (auto& [_, dictionary] : s.dictionaries) dictionary.retire();
		if (!s.needed()) return;
		s.pump();
	}
	void World::stop()
	{
		if (!state_) return;
		state_->stopped = true;
		state_->trader.stop();
		for (auto& [_, dictionary] : state_->dictionaries) dictionary.stop();
		state_->release();
		state_->delivery.stop();
	}
} // namespace retinue::service
