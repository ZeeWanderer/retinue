module;
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

export module retinue.tools.output;
export import retinue.tools;
export import retinue.document;

namespace retinue::tools
{
	using namespace service;
	using json::Object;

	export std::string_view description(query::Dataset const& table)
	{
		using enum query::Source;
		switch (table.source)
		{
		case recipes: return "Foundry recipes and ingredient requirements from the equipment catalog.";
		case player: return "Latest saved player observation, also available after the game exits.";
		case gear: return "Owned equipment copies and their saved configurations.";
		case collection: return "Collection progress derived from the inventory and equipment catalog.";
		case market:
			return table.name == "market" ? "Public market items with cached quotes, not live orders." :
			                                "Relic and reward catalog with cached market data.";
		case overframe: return "Equipment definitions from Overframe, not personal builds.";
		case world:
			return table.name == "trader-items" ?
			           "Baro inventory from the trader snapshot." :
			           "World state and scheduled activities from the current or bound snapshot.";
		case incidents: return "Recorded health failures and their resolution history.";
		case logs: return "Retained daemon and Warframe companion log events.";
		case captures: return "Collector, capture and equipment cache observations.";
		case diagnostics: return "Current unresolved item identities, metadata and artwork failures.";
		case reference:
			return table.name == "enemies" || table.name == "drops" ? "Enemy and drop records from community data." :
			                                                          "Item and mod definitions from Public Export.";
		}
		std::unreachable();
	}

	export void write(Object out, query::Dataset const& table)
	{
		out.text("name", table.name);
		out.text("description", description(table));
		out.text("requires", query::prerequisite(table.access));
		out.flag("personal", table.access != query::Access::catalog);
		if (table.source == query::Source::world)
		{
			out.text("source", "world");
			if (!table.section.empty()) out.text("section", table.section);
		}
		auto* fields = out.array("fields");
		for (auto& field : table.fields)
		{
			auto row = out.add(fields);
			row.text("name", field.name);
			row.text("type", query::name(field.type));
			row.flag("nullable", field.nullable);
			row.flag("search", field.search);
			row.flag("default", field.selected);
			row.text("colon", field.substring ? "contains" : "equals");
		}
	}

	export void write(Object out, KnowledgeReceipt const& receipt)
	{
		out.text("refreshed", source(receipt.source).name);
	}

	export std::string_view watch_state(CollectorReport::Job::State state)
	{
		using enum CollectorReport::Job::State;
		switch (state)
		{
		case running: return "running";
		case completed: return "completed";
		case cancelled: return "cancelled";
		case interrupted: return "interrupted";
		}
		return "unknown";
	}

	export void write(Object out, CollectorReport const& report)
	{
		auto job = [](Object row, CollectorReport::Job const& j)
		{
			row.text("id", j.id);
			row.text("state", watch_state(j.state));
			row.number("started_ms", j.started_ms);
			row.number("expires_ms", j.expires_ms);
			row.number("samples", j.samples);
			row.number("skipped", j.skipped);
		};
		if (report.watch) job(out.object("watch"), *report.watch);
		else
		{
			auto* list = out.array("jobs");
			for (auto const& j : report.jobs) job(out.add(list), j);
		}
		if (!report.sample) return;
		auto const& s = *report.sample;
		auto sample = out.object("sample");
		auto queue = [](Object row, CollectorSample::Queue const& q)
		{
			row.number("items", q.items);
			row.number("bytes", q.bytes);
			row.number("peak_items", q.peak_items);
			row.number("peak_bytes", q.peak_bytes);
			row.number("dropped_items", q.dropped_items);
		};
		auto timing = [](Object row, CollectorSample::Timing const& t)
		{
			row.number("count", t.count);
			row.number("total_us", t.total_us);
			row.number("max_us", t.max_us);
		};
		sample.number("observed_ms", s.observed_ms);
		sample.flag("active", s.active);
		sample.number("updates", s.updates);
		sample.number("read_errors", s.read_errors);
		sample.number("candidates", s.candidates);
		sample.number("candidate_bytes", s.candidate_bytes);
		queue(sample.object("queue"), s.queue);
		timing(sample.object("interval"), s.interval);
		timing(sample.object("work"), s.work);
		timing(sample.object("delay"), s.delay);
		timing(sample.object("decode"), s.decode);
		sample.flag("debug_active", s.debug_active);
		sample.number("debug_lines", s.debug_lines);
		queue(sample.object("debug_queue"), s.debug_queue);
	}

	export void write(Object out, ServiceStatus const& state)
	{
		out.number("protocol", protocol_version);
		out.number("epoch", state.epoch);
		out.text("build", state.build);
		out.number("pending_requests", state.pending_requests);
		out.number("active_graphs", state.active_graphs);
		out.number("desktops", state.desktops);
		out.number("uptime_ms", state.uptime_ms);
		if (state.lifetime)
		{
			auto lifetime = out.object("lifetime");
			lifetime.number("unit_seconds", state.lifetime->unit_seconds);
			lifetime.number("idle_seconds", state.lifetime->seconds());
			lifetime.flag("overridden", state.lifetime->override_seconds.has_value());
		}
		auto http = out.object("http");
		http.number("queued", state.http_queued);
		http.number("active", state.http_active);
		auto market = out.object("market");
		auto const& m = state.market;
		market.number("waiting", m.waiting);
		market.number("items", m.items);
		market.number("prices", m.prices);
		market.number("books", m.books);
		market.number("failed_books", m.failed_books);
		if (m.observed_ms) market.number("observed_ms", m.observed_ms);
		if (m.observed_ms) market.number("age_ms", m.age_ms);
		market.flag("stale", m.stale);
		market.flag("catalog_failed", m.catalog_failed);
		market.flag("cache_write_failed", m.cache_write_failed);
		market.flag("loading", m.loading);
		market.flag("pricing", m.pricing);
		auto* list = out.array("games");
		for (auto game : state.games)
		{
			auto id = name(game);
			yyjson_mut_arr_add_strn(out.doc(), list, id.data(), id.size());
		}
	}

	export void write(Object out, Session const& current)
	{
		out.text("game", name(current.game));
		out.flag("connected", current.process.pid > 0);
		if (current.process.pid)
		{
			out.number("pid", current.process.pid);
			out.number("start_ticks", current.process.started);
		}
		if (!current.health) return;
		auto& report = *current.health;
		out.text("build", report.build);
		out.flag("hud", report.hud);
		out.flag("overlay", report.overlay);
		if (report.capture)
		{
			auto& value = *report.capture;
			auto capture = out.object("capture");
			capture.text("job", value.job);
			capture.text("state", value.state);
			capture.text("directory", value.directory);
			if (!value.error.empty()) capture.text("error", value.error);
			capture.number("elapsed_ms", value.elapsed_ms);
			capture.number("read_bytes", value.read_bytes);
			capture.number("written_bytes", value.written_bytes);
			if (value.expires_ms) capture.number("expires_ms", value.expires_ms);
		}
		auto* checks = out.array("checks");
		for (auto& check : report.checks)
		{
			auto row = out.add(checks);
			row.text("name", check.name);
			if (check.passed) row.flag("passed", *check.passed);
			else yyjson_mut_obj_add_null(row.doc(), row.node, "passed");
			row.text("detail", check.detail);
		}
	}

	export void write(Object out, Incidents const& report)
	{
		auto* list = out.array("issues");
		for (auto& issue : report.issues)
		{
			auto row = out.add(list);
			row.text("name", issue.name);
			row.text("build", issue.build);
			row.text("detail", issue.detail);
			row.number("first", issue.first);
			row.number("last", issue.last);
			row.number("count", issue.count);
			if (!report.history) continue;
			row.text("application", issue.name.starts_with("service.") ? "daemon" : "companion");
			row.flag("resolved", issue.resolved.has_value());
			if (issue.resolved) row.number("resolved_at", *issue.resolved);
			auto previous = row.array("previous");
			for (auto& sample : issue.previous)
			{
				auto prior = row.add(previous);
				prior.number("report", sample.report);
				prior.number("last", sample.last);
				prior.text("build", sample.build);
				prior.text("detail", sample.detail);
			}
		}
	}

	export void write(Object out, Sale const& sale)
	{
		out.text("slug", sale.slug);
		out.number("valid_for_ms", sale.valid_for_ms);
		if (sale.platinum) out.number("platinum", *sale.platinum);
		else yyjson_mut_obj_add_null(out.doc(), out.node, "platinum");
	}

	export void write(Object out, DatasetPage::Json const& document)
	{
		out.out.put("data", yyjson_mut_rawn(out.doc(), document.bytes.data(), document.bytes.size()));
	}

	export void write_rows(Object out, DatasetPage const& page)
	{
		out.number("total", page.total);
		auto* fields = out.array("fields");
		for (auto& field : page.fields) yyjson_mut_arr_add_strcpy(out.doc(), fields, field.c_str());
		auto* rows = out.array("rows");
		for (auto& values : page.rows)
		{
			auto row = out.add(rows);
			for (unsigned i = 0; i < values.size(); ++i)
			{
				// Keys must outlive a temporary service reply (e.g. in a doctor report).
				auto* key = yyjson_mut_strcpy(out.doc(), page.fields[i].c_str());
				auto* cell = std::visit(
					[&]<class T>(T const& v)
					{
						if constexpr (std::is_same_v<T, std::monostate>) return yyjson_mut_null(out.doc());
						else if constexpr (std::is_same_v<T, std::string>)
							return yyjson_mut_strncpy(out.doc(), v.data(), v.size());
						else if constexpr (std::is_same_v<T, DatasetPage::Json>)
							return yyjson_mut_rawncpy(out.doc(), v.bytes.data(), v.bytes.size());
						else if constexpr (std::is_same_v<T, bool>) return yyjson_mut_bool(out.doc(), v);
						else if constexpr (std::is_same_v<T, double>) return yyjson_mut_real(out.doc(), v);
						else if constexpr (std::is_signed_v<T>) return yyjson_mut_sint(out.doc(), v);
						else return yyjson_mut_uint(out.doc(), v);
					},
					values[i]);
				yyjson_mut_obj_add(row.node, key, cell);
			}
		}
	}

	export void write(Object out, DatasetPage const& page)
	{
		out.number("epoch", page.cursor.epoch);
		out.number("revision", page.cursor.revision);
		if (page.as_of_ms) out.number("as_of_ms", page.as_of_ms);
		if (page.world_revision) out.number("world_revision", page.world_revision);
		if (page.stale_observed_ms) out.number("stale_observed_ms", page.stale_observed_ms);
		write_rows(out, page);
	}

	export void write(Object root, Notifications const& state)
	{
		auto policy = root.object("fissures");
		auto* filters = policy.array("filters");
		for (auto& filter : state.filters)
		{
			auto row = policy.add(filters);
			row.text("location", filter.location);
			row.text("mode", filter.mode);
			row.text("steelPath", filter.steel_path);
			row.text("type", filter.type);
		}
		policy.text("mode", state.mode == Mode::off        ? "off" :
							state.mode == Mode::persistent ? "persistent" :
															 "session");
	}

	export void write(Object row, FoundryView const& view, bool delta)
	{
		row.number("revision", view.cursor.revision);
		row.flag("delta", delta);
		row.number("recipes", view.catalog->items.size());
		row.number("materials", view.catalog->materials.size());
		row.flag("observed", view.counts.has_value());
		if (view.offline_at_ms) row.number("offline_at_ms", view.offline_at_ms);
		if (view.covered) row.number("covered", *view.covered);
	}

	export void write(Object out, Fissures const& state)
	{
		auto* list = out.array("fissures");
		for (auto& item : state.items)
		{
			auto row = out.add(list);
			row.text("id", item.id);
			row.text("tier", item.tier);
			row.text("mission", item.mission);
			row.text("node", item.node);
			row.text("code", item.code);
			row.number("expiry_ms", item.expiry_ms);
			row.flag("hard", item.hard);
		}
	}

	export void write(Object out, Calendar const& calendar)
	{
		auto* list = out.array("calendar");
		for (auto& item : calendar.items)
		{
			auto row = out.add(list);
			row.text("id", item.id);
			row.text("kind", item.kind);
			row.text("name", item.name);
			row.text("phase", item.phase);
			row.text("node", item.node);
			row.number("starts_ms", item.starts_ms);
			row.number("expiry_ms", item.expiry_ms);
		}
	}

	export std::string_view name(ExileEvent::Kind);
	export void write(Object, poe2::state::Snapshot const&);
	export void write(Object, ExileSession const&, bool include_events = false);
	export void write(Object, Events const&);

	export void write(Object out, Update const& update, bool delta)
	{
		std::visit(
			[&]<class T>(T const& value)
			{
				out.number("epoch", value.cursor.epoch);
				if constexpr (std::is_same_v<T, FoundryView>) write(out, value, delta);
				else
				{
					out.number("revision", value.cursor.revision);
					if constexpr (std::is_same_v<T, DatasetPage>)
					{
						auto& row = value.rows.front();
						out.text("source", std::get<std::string>(row[0]));
						if (auto* at = std::get_if<std::uint64_t>(&row[1])) out.number("updated_at", *at);
						else yyjson_mut_obj_add_null(out.doc(), out.node, "updated_at");
						if (row.size() == 3)
						{
							auto& data = std::get<DatasetPage::Json>(row[2]).bytes;
							yyjson_mut_obj_add_val(
								out.doc(), out.node, "data", yyjson_mut_rawn(out.doc(), data.data(), data.size()));
						}
					}
					else write(out, value);
				}
			},
			update);
	}
} // namespace retinue::tools
