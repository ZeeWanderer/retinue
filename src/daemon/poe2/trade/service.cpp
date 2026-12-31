module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service;
import retinue.compute;
import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.http;
import :admission_p;
import :json_p;

namespace retinue::service::trade
{
	namespace
	{
		using Time = std::uint64_t;
		struct Endpoints
		{
			std::string trade = "https://www.pathofexile.com/api/trade2/";
			std::string enrichment = "https://repoe-fork.github.io/poe2/";
			std::string history = "https://cdn1.poeoverlay.com";
			std::string prediction = "https://prediction.poeoverlay.com/api/item/price";
		};

		Endpoints endpoints(bool managed)
		{
			auto* test = managed ? nullptr : std::getenv("RETINUE_TEST_POE2_PORT");
			if (!test) return {};
			unsigned port{};
			auto s = std::string_view(test);
			auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), port);
			if (error != std::errc{} || end != s.data() + s.size() || !port || port > 65535) return {"", "", "", ""};
			auto root = "http://127.0.0.1:" + std::to_string(port);
			return {root + "/api/trade2/", root + "/poe2/", root, root + "/api/item/price"};
		}

		struct Source
		{
			Pin pin;
			Time expiry{}, used{};
			std::vector<compute::Completion<Pin>> waiters;
			std::optional<compute::Submission> job;
		};

		using Row = std::shared_ptr<Listing const>;
		constexpr Time comparison_lifetime = 60000;
		enum class Origin
		{
			evaluate,
			market
		};
		std::string check_name(Origin origin, std::string_view stage)
		{
			std::string name = origin == Origin::evaluate ? "service.trade.evaluate." : "service.trade.market.";
			return name.append(stage);
		}
		struct SearchSlot
		{
			Time observed{};
			std::string key;
			ResultPin result;
			bool fresh{};
			bool automatic{};
			// A vanished listing consumes an offset too. Pin only consecutive,
			// successfully delivered pages, up to one reply, without copying rows.
			std::vector<Row> prefix;
			// Share the result and listings, but keep the feature that will
			// request each page. Identical queries can come from both panels.
			std::array<Time, 2> handles{};

			Time handle(Origin origin, Time& serial)
			{
				auto& value = handles[unsigned(origin)];
				if (!value)
				{
					if (!++serial) ++serial;
					value = serial;
				}
				return value;
			}
		};
		using Rows = std::map<std::string, Row>;
		struct Batch
		{
			std::string league;
			Time observed{};
			Rows rows;
		};
		struct PagePlan
		{
			Origin origin{};
			Reply reply;
			std::vector<std::string> ids;
			Rows found;
			std::string missing;
			bool automatic{};
		};
		struct SearchResult
		{
			ResultPin pin;
			Time handle{};
			std::vector<Row> prefix;
		};
		using Remote = std::variant<std::monostate, ProviderResponse, SearchResult>;
		struct SearchFlight
		{
			bool fresh{}, automatic{true}, exchange{};
			std::map<Origin, std::vector<compute::Completion<Remote>>> readers;
			std::optional<compute::Submission> job;
		};
		struct Delivered
		{
			Reply reply;
			Rows fetched;
			std::vector<Row> page;
			std::string problem;
			char const* check{};
			Attempt attempt;
		};
		using QueryPin = std::shared_ptr<Query const>;
		using DeliveryPin = std::shared_ptr<Delivered>;

		std::string error(HttpResponse const& r)
		{
			if (r.status == 429) return "rate_limited";
			if (r.status == 409 && !r.issued) return "manual_search_required";
			if (r.status == 200) return {};
			return "provider_unavailable";
		}

		std::string provider_problem(HttpResponse const& response)
		{
			auto reason = response.failure();
			auto& bytes = response.body();
			if (reason.empty() || bytes.empty() || bytes.size() > 8192) return reason;
			auto doc = document(bytes);
			if (!doc) return reason;
			auto cause = field(yyjson_doc_get_root(doc.get()), "error");
			auto code = field(cause, "code");
			if (yyjson_is_int(code) && yyjson_get_sint(code) >= -9999 && yyjson_get_sint(code) <= 9999)
				reason += "; provider code " + std::to_string(yyjson_get_sint(code));
			// A provider may echo a submitted filter, account or item in its
			// message. Preserve known classifications, never arbitrary text.
			auto message = str(cause, "message", 64);
			for (auto known : {"Invalid query", "Invalid input", "Invalid request", "Invalid filter", "Invalid filters",
					 "Invalid league", "Not found", "Forbidden", "Internal error", "Service unavailable"})
				if (message == known) reason.append("; ").append(known);
			return reason;
		}

		void done(compute::Completion<Answer> complete, Reply reply)
		{
			complete(Answer(std::move(reply)));
		}

		std::set<Section> required(Intent const& intent)
		{
			auto& input = intent.input.operation;
			if (!intent.error.empty()) return {};
			if (auto* q = std::get_if<Inspect>(&input))
			{
				if (!q->evaluate) return {Section::stats};
				if (q->text.contains("Rarity: Currency"))
					return {Section::leagues, Section::filters, Section::currencies};
				return {Section::leagues, Section::filters, Section::items, Section::stats};
			}
			if (auto* q = std::get_if<Catalog>(&input))
			{
				auto section = section_for(q->section);
				if (!section) return {};
				if (!q->ids.empty()) return {*section};
				return {Section::leagues, *section};
			}
			if (auto* q = std::get_if<Prices>(&input))
			{
				if (q->rates) return {Section::leagues, Section::currencies};
				return {Section::leagues};
			}
			if (std::holds_alternative<Estimate>(input)) return {Section::leagues, Section::items, Section::stats};
			if (auto* tree = intent.collection())
			{
				std::set<Section> demand;
				for (auto& row : *tree)
				{
					if (!row.draft) continue;
					if (!row.draft->want.empty()) return {Section::currencies};
					demand.insert(Section::items);
					demand.insert(Section::filters);
					if (!row.draft->groups.empty()) demand.insert(Section::stats);
				}
				return demand;
			}
			auto* draft = intent.comparison();
			if (!draft && intent.imported) draft = &*intent.imported;
			if (!draft) return {};
			if (!draft->want.empty() || draft->copied_item.contains("Rarity: Currency"))
				return {Section::leagues, Section::currencies};
			if (draft->groups.empty() && draft->copied_item.empty())
				return {Section::leagues, Section::items, Section::filters};
			return {Section::leagues, Section::items, Section::stats, Section::filters};
		}

		struct SourceResult
		{
			Pin data;
			unsigned lifetime;
			std::string status, problem;
		};
		constexpr std::array section_names = {"leagues", "filters", "items", "stats", "static"};
		struct CachedBody
		{
			HttpResponse data;
			Time until;
		};
	} // namespace

	struct Engine
	{
		uv_loop_t& loop;
		Jobs& jobs;
		Http& http;
		Reads& reads;
		Time serial;
		Endpoints paths;
		Admission admission;
		Ranking ranking;
		Trade::Report report;
		std::array<Source, unsigned(Section::count)> sources;
		std::deque<SearchSlot> searches;
		std::map<std::string, SearchFlight> flights;
		std::deque<Batch> recent;
		std::map<std::string, CachedBody> prices;
		std::map<std::string, std::vector<Reader>> pending;
		bool stopped{};

		Engine(uv_loop_t& loop, Jobs& jobs, Http& http, Reads& reads, Time epoch, std::string cache, bool managed,
			Trade::Report publish)
			: loop(loop), jobs(jobs), http(http), reads(reads), serial(epoch), paths(endpoints(managed)),
			  admission(loop, http), ranking(loop, jobs, http, std::move(cache), paths.enrichment),
			  report(std::move(publish))
		{
		}

		void provider_check(std::string name, std::string const& status, std::string_view problem)
		{
			if (status == "manual_search_required" || status == "rate_limited") return;
			auto detail = status;
			if (!detail.empty() && !problem.empty()) detail.append(": ").append(problem);
			report({std::move(name), status.empty(), std::move(detail)});
		}

		Time now() const
		{
			return uv_now(&loop);
		}

		void complete(Section section, Result<SourceResult> parsed)
		{
			auto& source = sources[unsigned(section)];
			source.job.reset();
			if (stopped) return;
			auto check = std::string("service.trade.catalog.") + section_names[unsigned(section)];
			if (parsed) provider_check(std::move(check), parsed->status, parsed->problem);
			else report({std::move(check), false, "Could not process trade catalog"});
			Pin value;
			if (parsed && parsed->data)
			{
				value = parsed->data;
				source.expiry = now() + 1000ULL * parsed->lifetime;
				source.pin = parsed->lifetime ? value : Pin{};
			}
			else
			{
				source.pin.reset();
				source.expiry = now() + 5000;
			}
			auto batch = std::exchange(source.waiters, {});
			for (auto& waiter : batch) waiter(value);
		}

		void acquire(Section section, bool cached, compute::Completion<Pin> reader)
		{
			if (stopped) return;
			auto& source = sources[unsigned(section)];
			source.used = now();
			if (cached || source.expiry > now()) return reader(source.pin);
			source.waiters.push_back(std::move(reader));
			if (source.job) return;
			compute::Graph graph;
			auto response = jobs.reactor<HttpResponse>(graph,
				[this, section](auto done)
				{
					admission.read(Route::metadata,
						{Provider::poe_trade, paths.trade + "data/" + section_names[unsigned(section)], 8u << 20},
						false, [done = std::move(done)](ProviderResponse r) mutable { done(std::move(r.data)); });
				});
			auto out = graph.produce(
				[section](compute::Team&, HttpResponse const& r)
				{
					SourceResult result{r.status == 200 ? index(section, r.body()) : Pin{},
						std::min(86400u, r.fresh_seconds.value_or(300)), error(r), provider_problem(r)};
					if (result.status.empty() && !result.data) result.status = "invalid_response";
					return result;
				},
				response);
			auto job = jobs.submit(std::move(graph), out,
				[this, section](Result<SourceResult> result) { complete(section, std::move(result)); });
			if (job) source.job = std::move(*job);
			else complete(section, std::unexpected(job.error()));
		}

		void price(PublicRead read, std::string key, Reader done)
		{
			auto hit = prices.find(key);
			if (hit != prices.end() && hit->second.until > now()) return done({hit->second.data, {}});
			auto& waiters = pending[key];
			waiters.push_back(std::move(done));
			if (waiters.size() > 1) return;
			auto ttl = read.provider == Provider::poe_prices ? 300u : 120u;
			if (!http.read(std::move(read),
					[this, key, ttl](HttpResponse response)
					{
						if (stopped) return;
						auto seconds = std::min(ttl, response.fresh_seconds.value_or(ttl));
						if (response.status == 200 && seconds)
						{
							std::size_t size = response.body().size();
							for (auto& [_, entry] : prices) size += entry.data.body().size();
							while (!prices.empty() && (prices.size() >= 32 || size > (8u << 20)))
							{
								auto old =
									std::ranges::min_element(prices, {}, [](auto& it) { return it.second.until; });
								size -= old->second.data.body().size();
								prices.erase(old);
							}
							prices[key] = {response, now() + seconds * 1000};
						}
						auto batch = pending.extract(key);
						distribute(batch.mapped(), std::move(response));
					}))
			{
				auto batch = pending.extract(key);
				distribute(batch.mapped(), {});
			}
		}

		void complete_search(std::string const& key, Result<ResultPin> result)
		{
			if (stopped) return;
			auto flight = flights.extract(key);
			auto& group = flight.mapped();
			SearchSlot* slot{};
			if (result && (*result)->reply.status.empty())
			{
				// Retire pre-split checks only on a fresh success of their route.
				report({group.exchange ? "service.trade.exchange" : "service.trade.search", true, {}});
				while (searches.size() >= 10) searches.pop_front();
				slot = &searches.emplace_back(
					SearchSlot{now(), std::move(flight.key()), *result, group.fresh, group.automatic, {}});
			}
			for (auto& [origin, readers] : group.readers)
			{
				auto check = check_name(origin, group.exchange ? "exchange" : "search");
				if (result) provider_check(std::move(check), (*result)->reply.status, (*result)->problem);
				else report({std::move(check), false, "Could not process trade response"});
				auto handle = slot ? slot->handle(origin, serial) : 0;
				for (auto& reader : readers)
				{
					if (result) reader(Remote{SearchResult{*result, handle, {}}});
					else reader(std::unexpected(result.error()));
				}
			}
		}

		// The shared product owns the decode, not the first reader. Its reservation
		// ends only when the result is published or all readers receive a failure.
		void search(QueryPin const& query, Origin origin, bool restore, compute::Completion<Remote> output)
		{
			auto path =
				paths.trade + (query->exchange ? "exchange/" : "search/") + "poe2/" + escape(query->reply.league);
			auto key = path + "\n" + query->body;
			if (!query->refresh)
			{
				for (auto it = searches.rbegin(); it != searches.rend(); ++it)
				{
					auto& info = *it;
					if (info.key != key || now() - info.observed >= comparison_lifetime) continue;
					SearchResult hit{info.result, info.handle(origin, serial), {}};
					if (restore)
					{
						// A newer explicit refresh supersedes older rows even before
						// its first page arrives. Never turn an ID into a fetch here.
						if (!info.result->ids.empty() && info.prefix.empty()) break;
						hit.prefix = info.prefix;
					}
					return output(Remote{std::move(hit)});
				}
			}
			if (restore) return output(Remote{});
			auto [it, first] = flights.try_emplace(key);
			auto& group = it->second;
			group.fresh |= query->refresh;
			group.automatic &= query->automatic;
			group.readers[origin].push_back(std::move(output));
			if (!first)
			{
				if (!query->automatic) admission.promote(path, query->body);
				return;
			}

			group.exchange = query->exchange;
			admission.read(Route::search, {Provider::poe_trade, std::move(path), 8u << 20, query->body},
				query->automatic,
				[this, key = std::move(key), query](ProviderResponse response)
				{
					auto& r = response.data;
					if (r.status != 200)
					{
						auto result = std::make_shared<Results>();
						result->reply.league = query->reply.league;
						result->reply.status = error(r);
						result->problem = provider_problem(r);
						return complete_search(key, ResultPin(std::move(result)));
					}
					compute::Graph graph;
					auto decoded = graph.produce([query, bytes = std::move(r.bytes)](compute::Team&) -> ResultPin
						{ return std::make_shared<Results>(results(*query, *bytes)); });
					auto job = jobs.submit(std::move(graph), decoded,
						[this, key](Result<ResultPin> result) { complete_search(key, std::move(result)); });
					if (job) flights.find(key)->second.job = std::move(*job);
					else complete_search(key, std::unexpected(job.error()));
				});
		}

		void issue(Request const& request, QueryPin const& prepared, compute::Completion<Remote> output)
		{
			if (stopped) return;
			auto& query = *prepared;
			if (auto* search = std::get_if<Search>(&request.operation))
			{
				// Only query construction exercised these filters. A catalog
				// outage or a missing league says nothing about their validity.
				auto& status = query.reply.status;
				if (status.empty() || status == "invalid_filters" || status == "invalid_query")
				{
					auto& d = search->draft;
					auto name = !d.copied_item.empty() ? "service.trade.evaluate_filters" :
					            !d.want.empty()        ? "service.trade.exchange_filters" :
					                                     "service.trade.market_filters";
					report({name, status.empty(), status});
				}
			}
			if (!query.reply.status.empty()) return output(Remote{});
			bool history = std::holds_alternative<Prices>(request.operation);
			if (history || std::holds_alternative<Estimate>(request.operation))
			{
				PublicRead read = history ? PublicRead{Provider::poe_prices,
												paths.history + history_path(query.reply.league), 4u << 20} :
				                            PublicRead{Provider::poe_estimate, paths.prediction, 65536, query.body};
				auto key = read.url + "\n" + query.body;
				return price(std::move(read), std::move(key),
					[output = std::move(output)](ProviderResponse r) mutable { output(Remote{std::move(r)}); });
			}
			if (query.body.empty()) return output(Remote{});
			auto* restore = std::get_if<Restore>(&request.operation);
			auto& draft = restore ? restore->draft : std::get<Search>(request.operation).draft;
			search(prepared, draft.copied_item.empty() ? Origin::market : Origin::evaluate, restore != nullptr,
				std::move(output));
		}

		static DeliveryPin decode(Request const& op, Query const& query, Remote const& input)
		{
			auto data = std::make_shared<Delivered>();
			auto& reply = data->reply;
			if (auto* search = std::get_if<SearchResult>(&input))
			{
				reply = search->pin->reply;
				reply.revision = op.revision;
				reply.handle = search->handle;
				if (!search->prefix.empty())
				{
					for (auto& row : search->prefix)
						if (row) reply.listings.push_back(*row);
					reply.next.reset();
					if (search->prefix.size() < search->pin->ids.size()) reply.next = search->prefix.size();
				}
				return data;
			}
			if (std::holds_alternative<Restore>(op.operation))
			{
				reply.revision = op.revision;
				return data;
			}
			reply = query.reply;
			if (auto* response = std::get_if<ProviderResponse>(&input))
			{
				data->attempt = response->attempt;
				data->check =
					std::holds_alternative<Prices>(op.operation) ? "service.trade.prices" : "service.trade.estimate";
				reply.status = error(response->data);
				if (!reply.status.empty())
				{
					data->problem = response->data.failure();
					return data;
				}
				auto& bytes = response->data.body();
				if (auto* q = std::get_if<Prices>(&op.operation)) price_rows(reply, *q, bytes, query.currencies.get());
				else estimate(reply, bytes, query.factors);
			}
			return data;
		}

		auto slot_for(Time handle)
		{
			return std::ranges::find_if(
				searches, [handle](auto& slot) { return handle && std::ranges::contains(slot.handles, handle); });
		}

		void page(Time ticket, Time revision, Page const& op)
		{
			compute::Graph graph;
			auto plan = std::make_shared<PagePlan>();
			plan->reply.revision = revision;
			plan->reply.handle = op.handle;
			auto hit = slot_for(op.handle);
			if (hit == searches.end() || now() - hit->observed >= 300000) plan->reply.status = "search_expired";
			else
			{
				auto& slot = *hit;
				plan->origin =
					slot.handles[unsigned(Origin::evaluate)] == op.handle ? Origin::evaluate : Origin::market;
				auto& input = *slot.result;
				plan->reply.search_id = input.reply.search_id;
				plan->reply.league = input.reply.league;
				plan->reply.total = input.reply.total;
				plan->automatic = slot.automatic && op.offset == 0;
				if (op.offset >= input.ids.size()) plan->reply.status = "invalid_offset";
				else
				{
					auto end = std::min<std::size_t>(input.ids.size(), op.offset + 10);
					if (end < input.ids.size()) plan->reply.next = end;
					for (auto i = op.offset; i < end; ++i)
					{
						auto& id = input.ids[i];
						plan->ids.push_back(id);
						for (auto& batch : recent)
						{
							if (batch.league != plan->reply.league || now() - batch.observed >= 60000 ||
								(slot.fresh && batch.observed < slot.observed))
								continue;
							auto known = batch.rows.find(id);
							if (known == batch.rows.end()) continue;
							if (known->second) plan->found.emplace(id, known->second);
							break;
						}
						if (!plan->found.contains(id))
						{
							if (!plan->missing.empty()) plan->missing += ',';
							plan->missing += id;
						}
					}
				}
			}
			auto body = jobs.reactor<ProviderResponse>(graph,
				[this, plan](auto complete)
				{
					if (stopped) return;
					if (plan->missing.empty()) return complete(ProviderResponse{});
					auto url =
						paths.trade + "fetch/" + plan->missing + "?query=" + plan->reply.search_id + "&realm=poe2";
					admission.read(Route::fetch, {Provider::poe_trade, std::move(url), 8u << 20}, plan->automatic,
						[complete = std::move(complete)](ProviderResponse response) mutable
						{ complete(std::move(response)); });
				});
			auto rows = graph.produce(
				[plan](compute::Team&, ProviderResponse const& response)
				{
					auto out = std::make_shared<Delivered>();
					auto& r = response.data;
					out->attempt = response.attempt;
					out->reply = plan->reply;
					if (!plan->missing.empty())
					{
						out->reply.status = error(r);
						if (!out->reply.status.empty())
						{
							out->problem = provider_problem(r);
							return out;
						}
						bool valid{};
						auto data = listings(r.body(), valid);
						if (!valid)
						{
							out->reply.status = "invalid_response";
							out->problem = "Invalid listing page";
							return out;
						}
						for (auto& id : plan->ids)
							if (!plan->found.contains(id)) out->fetched.emplace(id, nullptr);
						for (auto& value : data)
						{
							auto it = out->fetched.find(value.id);
							if (it != out->fetched.end()) it->second = std::make_shared<Listing>(std::move(value));
						}
					}
					for (auto& id : plan->ids)
					{
						auto found = plan->found.find(id);
						auto pin = found == plan->found.end() ? out->fetched[id] : found->second;
						if (pin) out->reply.listings.push_back(*pin);
						out->page.push_back(std::move(pin));
					}
					return out;
				},
				body);
			auto out = jobs.reactor<Answer>(
				graph,
				[this, plan, offset = op.offset](auto finish, DeliveryPin const& data)
				{
					if (stopped) return;
					auto hit = slot_for(data->reply.handle);
					if (hit != searches.end() && !data->page.empty() && now() - hit->observed < comparison_lifetime)
					{
						auto& prefix = hit->prefix;
						if (prefix.size() == offset && prefix.size() + data->page.size() <= listing_limit)
							prefix.append_range(data->page);
					}
					if (!plan->missing.empty())
					{
						auto name = check_name(plan->origin, "fetch");
						if (data->attempt.claim(name))
						{
							if (data->reply.status.empty()) report({"service.trade.fetch", true, {}});
							provider_check(std::move(name), data->reply.status, data->problem);
						}
					}
					if (!data->fetched.empty())
					{
						recent.push_front({data->reply.league, now(), std::move(data->fetched)});
						if (recent.size() > 4) recent.pop_back();
					}
					admission.annotate(data->reply);
					done(std::move(finish), std::move(data->reply));
				},
				rows);
			reads.submit(ticket, std::move(graph), out);
		}

		void read(Time ticket, Request request, std::string observed)
		{
			if (auto* op = std::get_if<Page>(&request.operation)) return page(ticket, request.revision, *op);
			auto input = std::make_shared<Intent>(std::move(request), std::move(observed));
			bool cached = std::holds_alternative<Restore>(input->input.operation);
			if (auto* q = std::get_if<Inspect>(&input->input.operation)) cached = q->cached_only || !q->evaluate;
			compute::Graph graph;
			auto details = jobs.reactor<Enrichment>(graph,
				[this, input](auto finish)
				{
					auto& operation = input->input.operation;
					auto* inspect = std::get_if<Inspect>(&operation);
					auto* draft = input->comparison();
					bool required = draft && !draft->copied_item.empty() &&
					                std::ranges::any_of(draft->groups,
										[](auto& group)
										{
											return std::ranges::any_of(
												group.filters, [](auto& f) { return f.id.starts_with("pseudo."); });
										});
					if (!inspect && !required) return finish(Enrichment{});
					if (std::holds_alternative<Restore>(operation))
						return ranking.acquire(false, false, std::move(finish));
					bool refresh =
						required || (inspect && !inspect->cached_only &&
										(inspect->evaluate || inspect->text.starts_with("Item Class: Waystones")));
					ranking.acquire(refresh, required || (inspect && inspect->wait_for_details), std::move(finish));
				});
			auto needs = graph.produce(
				[input](compute::Team&)
				{
					if (auto* link = std::get_if<Link>(&input->input.operation))
					{
						if (auto* url = std::get_if<std::string>(&link->direction)) input->imported = decode_link(*url);
						else input->imported = std::get<Draft>(link->direction);
						if (!input->imported) input->error = "invalid_link";
					}
					if (auto* share = std::get_if<Import>(&input->input.operation))
						input->decoded = decode_share(share->code);
					if (auto* tree = input->collection(); tree && !valid_collection(*tree))
						input->error = "invalid_share";
					return required(*input);
				});
			std::vector<compute::Product<Pin>> indexes;
			for (unsigned i = 0; i < unsigned(Section::count); ++i)
			{
				indexes.push_back(jobs.reactor<Pin>(
					graph,
					[this, cached, section = Section(i)](auto complete, auto& required)
					{
						if (required.contains(section)) acquire(section, cached, std::move(complete));
						else complete(Pin{});
					},
					needs));
			}
			auto catalog = graph.gather<Pin>(indexes,
				[](compute::Team&, compute::Reads<Pin> values)
				{
					Book book;
					for (unsigned i = 0; i < values.size(); ++i) book.pins[i] = values[i];
					return book;
				});
			auto query = graph.produce(
				[input](compute::Team&, Book const& data, auto& required, Enrichment const& enrichment) -> QueryPin
				{
					auto book = data;
					book.details = enrichment;
					for (auto section : required)
						if (!book.pins[unsigned(section)]) book.incomplete = true;
					return std::make_shared<Query>(prepare(*input, book));
				},
				catalog, needs, details);
			auto remote = jobs.reactor<Remote>(
				graph, [this, input](auto finish, QueryPin const& prepared)
				{ issue(input->input, prepared, std::move(finish)); }, query);
			auto data = graph.produce([input](compute::Team&, QueryPin const& prepared, Remote const& result)
				{ return decode(input->input, *prepared, result); }, query, remote);
			auto out = jobs.reactor<Answer>(
				graph,
				[this](auto finish, DeliveryPin const& data)
				{
					if (stopped) return;
					if (data->check && data->reply.status != "ineligible" && data->reply.status != "unknown_currency" &&
						data->attempt.claim(data->check))
						provider_check(data->check, data->reply.status, data->problem);
					admission.annotate(data->reply);
					done(std::move(finish), std::move(data->reply));
				},
				data);
			reads.submit(ticket, std::move(graph), out);
		}

		void retire()
		{
			ranking.retire();
			auto t = now();
			std::erase_if(prices, [t](auto& entry) { return entry.second.until <= t; });
			std::erase_if(searches, [t](auto& slot) { return t - slot.observed >= 300000; });
			for (auto& slot : searches)
				if (t - slot.observed >= comparison_lifetime) slot.prefix.clear();
			while (!recent.empty() && t - recent.back().observed >= 60000) recent.pop_back();
			for (auto& source : sources)
				if (!source.job && t - source.used >= 60000)
				{
					source.pin.reset();
					source.expiry = 0;
				}
		}
		void stop()
		{
			stopped = true;
			for (auto& source : sources)
			{
				if (source.job) source.job->stop.request_stop();
				source.waiters.clear();
			}
			ranking.stop();
			admission.stop();
			for (auto& [_, flight] : flights)
				if (flight.job) flight.job->stop.request_stop();
			flights.clear();
			pending.clear();
		}
	};
} // namespace retinue::service::trade

namespace retinue::service
{
	struct Trade::State : trade::Engine
	{
		using Engine::Engine;
	};
	Trade::Trade() = default;
	Trade::~Trade() = default;
	void Trade::start(uv_loop_t& loop, Jobs& jobs, Http& http, Reads& reads, std::uint64_t epoch, std::string cache,
		bool managed, Report report)
	{
		state_ = std::make_unique<State>(loop, jobs, http, reads, epoch, std::move(cache), managed, std::move(report));
	}
	void Trade::read(std::uint64_t ticket, trade::Request request, std::string observed)
	{
		state_->read(ticket, std::move(request), std::move(observed));
	}
	void Trade::tick()
	{
		state_->retire();
	}
	void Trade::stop()
	{
		if (state_) state_->stop();
	}
} // namespace retinue::service
