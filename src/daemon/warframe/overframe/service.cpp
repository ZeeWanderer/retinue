module;
#include <array>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <uv.h>
#include <curl/curl.h>

module retinue.daemon.warframe.overframe.service;
import :browser_p;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.http;
import retinue.daemon.reads;
import retinue.daemon.products;
import retinue.daemon.query;

namespace retinue::service
{
	using overframe::Equipment;
	using overframe::EquipmentPin;
	using overframe::Manifest;
	using overframe::UpgradePin;
	namespace
	{
		struct Page
		{
			unsigned item;
			std::string path;
		};

		Fault browser_error(long status)
		{
			if (status == 401 || status == 409) return Fault::expired;
			if (status == 429) return Fault::busy;
			return Fault::provider;
		}

		Result<Page> page(BrowseBuilds const& op, EquipmentPin const& items)
		{
			Page selection{};
			selection.path = "builds/?";
			if (!op.definition.empty())
			{
				auto found = items->by_definition.find(op.definition);
				if (found == items->by_definition.end()) return Page{};
				selection.item = found->second;
				selection.path += std::format("item_id={}&", selection.item);
			}
			else if (!op.account) return Page{};
			constexpr std::array order = {"Score", "Updated", "FormaAscending", "FormaDescending", "Created"};
			auto& path = selection.path;
			path += std::format("limit={}&offset={}&sort_by={}", op.limit, op.offset, order[unsigned(op.order)]);
			if (!op.title.empty())
			{
				std::unique_ptr<char, decltype(&curl_free)> escaped(
					curl_easy_escape(nullptr, op.title.data(), int(op.title.size())), curl_free);
				if (!escaped) return fail(Errc::decode, "build filter");
				path += "&title=";
				path += escaped.get();
			}
			if (op.scope == BrowseBuilds::Scope::mine) path += std::format("&author_id={}", op.account);
			if (op.scope == BrowseBuilds::Scope::favorites) path += "&favorites=true";
			return selection;
		}
	} // namespace

	struct Overframe::State
	{
		Jobs& jobs;
		Http& http;
		Reads& reads;
		Cursor cursor;
		overframe::Browser browser;
		std::string root = "https://overframe.gg", cdn = "https://static.overframe.gg";
		ProductSource<EquipmentPin> items;
		ProductSource<overframe::Catalog> catalog;

		State(uv_loop_t& loop, Jobs& j, Http& h, Reads& r, std::uint64_t epoch, std::string const& state)
			: jobs(j), http(h), reads(r), cursor{epoch, 0}, browser(loop, state),
			  items(loop, j, 3600000, [this](auto& graph) { return index(graph); }),
			  catalog(loop, j, 3600000, [this](auto& graph) { return expand(graph); })
		{
			if (auto* test = std::getenv("RETINUE_WARFRAME_FEED")) root = cdn = test;
		}

		void fetch(std::string path, unsigned limit, compute::Completion<HttpResponse> done)
		{
			http.read({Provider::wf_overframe, std::move(path), limit},
				[done = std::move(done)](HttpResponse r) mutable { done(std::move(r)); });
		}

		void source(
			std::uint64_t ticket, std::uint64_t account, std::string path, compute::Completion<HttpResponse> done)
		{
			if (!account) return fetch(root + "/api/v1/" + path, 4u << 20, std::move(done));
			browser.launch(ticket, std::format("read {} {}", account, path),
				[done = std::move(done)](HttpResponse r) mutable { done(std::move(r)); });
		}

		auto current(std::uint64_t account)
		{
			return [this, account, issued = browser.generation]
			{
				return !account || issued == browser.generation;
			};
		}

		compute::Product<EquipmentPin> index(compute::Graph& graph)
		{
			auto probe = jobs.reactor<HttpResponse>(graph,
				[this](auto done) { fetch(root + "/_next/static/chunks/webpack.js", 1u << 20, std::move(done)); });
			auto file =
				graph.produce([](compute::Team&, HttpResponse const& r) { return overframe::runtime(r); }, probe);
			auto script = jobs.reactor<HttpResponse>(
				graph, [this](auto done, std::string const& name) { fetch(cdn + name, 1u << 20, std::move(done)); },
				file);
			auto manifest =
				graph.produce([](compute::Team&, HttpResponse const& r) { return overframe::manifest(r); }, script);
			auto bytes = jobs.reactor<HttpResponse>(
				graph, [this](auto done, Manifest const& files)
				{ fetch(cdn + files.items, 20u << 20, std::move(done)); }, manifest);
			++cursor.revision;
			return graph.produce([mark = cursor](compute::Team& team, Manifest const& files, HttpResponse const& r)
				{ return equipment(team, files, mark, r); }, manifest, bytes);
		}

		compute::Product<overframe::Catalog> expand(compute::Graph& graph)
		{
			// Bind both chunks to the same item pin even if the site deploys between requests.
			auto equipment = items.acquire(graph);
			auto partition = [&](bool rivens)
			{
				auto raw = jobs.reactor<HttpResponse>(
					graph,
					[this, rivens](auto done, EquipmentPin const& data)
					{
						fetch(cdn + (rivens ? data->manifest.rivens : data->manifest.mods),
							rivens ? 2u << 20 : 12u << 20, std::move(done));
					},
					equipment);
				return graph.produce([rivens](compute::Team& team, HttpResponse const& bytes)
					{ return overframe::upgrades(team, bytes, rivens); }, raw);
			};
			auto mods = partition(false);
			auto rivens = partition(true);
			return graph.produce([](compute::Team&, EquipmentPin const& i, UpgradePin const& m, UpgradePin const& r)
				{ return overframe::Catalog{i, m, r}; }, equipment, mods, rivens);
		}
	};

	Overframe::Overframe() = default;
	Overframe::~Overframe() = default;
	void Overframe::start(
		uv_loop_t& loop, Jobs& jobs, Http& http, Reads& reads, std::uint64_t epoch, std::string const& state)
	{
		state_ = std::make_unique<State>(loop, jobs, http, reads, epoch, state);
	}
	void Overframe::cancel(std::uint64_t ticket)
	{
		state_->browser.cancel(ticket);
	}
	void Overframe::tick()
	{
		state_->catalog.retire();
		state_->items.retire();
	}
	void Overframe::stop()
	{
		if (state_)
		{
			state_->browser.stop();
			state_->catalog.stop();
			state_->items.stop();
		}
	}

	void Overframe::read(std::uint64_t ticket, ReadDataset op)
	{
		using query::Cell;
		auto& s = *state_;
		compute::Graph graph;
		auto out = graph.produce(
			[op = std::move(op)](compute::Team& team, EquipmentPin const& items)
			{
				return query::read(team, op, items->cursor, items->rows,
					[](auto& entry)
					{
						auto& r = entry.second;
						return std::array<Cell, 4>{r.definition, r.name, r.layout, std::uint64_t(entry.first)};
					});
			},
			s.items.acquire(graph));
		s.reads.submit(ticket, std::move(graph), out);
	}

	void Overframe::read(std::uint64_t ticket, OverframeSession op)
	{
		auto& s = *state_;
		compute::Graph graph;
		auto raw = s.jobs.reactor<HttpResponse>(graph,
			[&s, ticket, op](auto done)
			{
				using Action = OverframeSession::Action;
				if (op.action != Action::status) ++s.browser.generation;
				auto command = op.action == Action::sign_in  ? "login" :
				               op.action == Action::sign_out ? std::format("logout {}", op.account) :
				                                               std::string("status");
				s.browser.launch(ticket, std::move(command),
					[done = std::move(done)](HttpResponse r) mutable { done(std::move(r)); });
			});
		auto out = graph.produce(
			[](compute::Team&, HttpResponse const& r) -> Answer
			{
				if (r.status == 499) return OverframeProfile{};
				if (r.status != 200) return std::unexpected(browser_error(r.status));
				return overframe::profile(r);
			},
			raw);
		s.reads.submit(ticket, std::move(graph), out);
	}

	void Overframe::read(std::uint64_t ticket, BrowseBuilds op)
	{
		auto& s = *state_;
		compute::Graph graph;
		auto items = s.items.acquire(graph);
		auto limit = op.limit;
		auto account = op.account;
		auto author = op.scope == BrowseBuilds::Scope::mine ? account : 0;
		auto ref =
			graph.produce([op = std::move(op)](compute::Team&, EquipmentPin const& i) { return page(op, i); }, items);
		auto raw = s.jobs.reactor<HttpResponse>(
			graph,
			[&s, ticket, account](auto done, Page const& p)
			{
				if (p.path.empty()) return done(HttpResponse{});
				s.source(ticket, account, p.path, std::move(done));
			},
			ref);
		auto out = graph.produce(
			[limit, account, author](
				compute::Team&, EquipmentPin const& i, Page const& p, HttpResponse const& r) -> Answer
			{
				if (p.path.empty()) return std::unexpected(Fault::invalid);
				if (account && r.status != 200) return std::unexpected(browser_error(r.status));
				return browse(r, p.item, *i, limit, author);
			},
			items, ref, raw);
		s.reads.submit(ticket, std::move(graph), out, s.current(account));
	}

	void Overframe::read(std::uint64_t ticket, PreviewBuild op)
	{
		auto& s = *state_;
		compute::Graph graph;
		auto raw = s.jobs.reactor<HttpResponse>(graph, [&s, ticket, op](auto done)
			{ s.source(ticket, op.account, std::format("builds/{}/", op.id), std::move(done)); });
		auto out = graph.produce(
			[op](compute::Team&, HttpResponse const& r, overframe::Catalog const& data) -> Answer
			{
				if (op.account && r.status != 200) return std::unexpected(browser_error(r.status));
				return preview(r, op.id, data);
			},
			raw, s.catalog.acquire(graph));
		s.reads.submit(ticket, std::move(graph), out, s.current(op.account));
	}
} // namespace retinue::service
