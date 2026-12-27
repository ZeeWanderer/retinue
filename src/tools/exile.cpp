module;
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.tools.output;

namespace retinue::tools
{
	using namespace service;
	using json::Object;

	namespace
	{
		using Doc = yyjson_mut_doc;
		using Node = yyjson_mut_val;

		void text(Doc* d, Node* obj, char const* name, std::string_view s)
		{
			yyjson_mut_obj_add_strn(d, obj, name, s.data(), s.size());
		}

		void maybe_text(Doc* d, Node* obj, char const* name, std::optional<std::string> const& value)
		{
			if (value) text(d, obj, name, *value);
			else yyjson_mut_obj_add_null(d, obj, name);
		}

		void maybe_number(Doc* d, Node* obj, char const* name, auto const& value)
		{
			if (value) yyjson_mut_obj_add_sint(d, obj, name, *value);
			else yyjson_mut_obj_add_null(d, obj, name);
		}

		void identity(Doc* d, Node* obj, auto const& id)
		{
			text(d, obj, "character", id.character);
			text(d, obj, "account", id.account);
		}

	} // namespace
	void write(Object out, poe2::state::Snapshot const& s)
	{
		auto d = out.doc();
		auto obj = out.node;
		text(d, obj, "scene", s.scene);
		auto states = yyjson_mut_obj_add_arr(d, obj, "states");
		for (auto const& name : s.states) yyjson_mut_arr_add_strn(d, states, name.data(), name.size());
		if (auto& p = s.player)
		{
			auto n = yyjson_mut_obj_add_obj(d, obj, "player");
			text(d, n, "name", p->name);
			maybe_text(d, n, "class", p->profession);
			yyjson_mut_obj_add_uint(d, n, "level", p->level);
			if (p->experience) yyjson_mut_obj_add_uint(d, n, "experience", *p->experience);
			maybe_number(d, n, "gold", p->gold);
			maybe_number(d, n, "life", p->life);
		}
		else yyjson_mut_obj_add_null(d, obj, "player");
		if (auto& a = s.area)
		{
			auto n = yyjson_mut_obj_add_obj(d, obj, "area");
			text(d, n, "name", a->name);
			yyjson_mut_obj_add_bool(d, n, "in_town", a->town);
			yyjson_mut_obj_add_uint(d, n, "change_key", a->key);
		}
		else yyjson_mut_obj_add_null(d, obj, "area");
		auto panels = yyjson_mut_obj_add_obj(d, obj, "panels");
		for (auto& [name, visible] : s.panels)
		{
			if (visible) yyjson_mut_obj_add_bool(d, panels, name.c_str(), *visible);
			else yyjson_mut_obj_add_null(d, panels, name.c_str());
		}
		if (auto& social = s.social)
		{
			auto n = yyjson_mut_obj_add_obj(d, obj, "social");
			if (auto& local = social->local)
			{
				auto p = yyjson_mut_obj_add_obj(d, n, "local");
				identity(d, p, *local);
				text(d, p, "league", local->league);
			}
			else yyjson_mut_obj_add_null(d, n, "local");
			auto party = yyjson_mut_obj_add_arr(d, n, "party");
			for (auto& member : social->members)
			{
				auto p = yyjson_mut_arr_add_obj(d, party);
				identity(d, p, member);
				maybe_text(d, p, "league", member.league);
				maybe_number(d, p, "class_id", member.profession);
				maybe_number(d, p, "level", member.level);
			}
		}
		else yyjson_mut_obj_add_null(d, obj, "social");
		if (auto& e = s.entities)
		{
			auto n = yyjson_mut_obj_add_obj(d, obj, "entities");
			yyjson_mut_obj_add_uint(d, n, "tree", e->tree);
			yyjson_mut_obj_add_uint(d, n, "area_key", e->area);
			yyjson_mut_obj_add_uint(d, n, "count", e->count);
			auto unique = yyjson_mut_obj_add_arr(d, n, "unique_monsters");
			for (auto& monster : e->unique)
			{
				auto m = yyjson_mut_arr_add_obj(d, unique);
				yyjson_mut_obj_add_uint(d, m, "id", monster.id);
				yyjson_mut_obj_add_uint(d, m, "address", monster.address);
				text(d, m, "name", monster.name);
				yyjson_mut_obj_add_sint(d, m, "life", monster.life);
			}
		}
		else yyjson_mut_obj_add_null(d, obj, "entities");
		auto issues = yyjson_mut_obj_add_arr(d, obj, "issues");
		for (auto& i : s.issues)
		{
			auto issue = yyjson_mut_arr_add_obj(d, issues);
			text(d, issue, "field", i.field);
			text(d, issue, "reason", i.reason);
		}
	}

	namespace
	{
		void area(Object row, poe2::state::Zone const& zone)
		{
			row.text("name", zone.name);
			row.flag("in_town", zone.town);
			row.number("change_key", zone.key);
		}

		void totals(Object row, ExileProgress::Totals const& value)
		{
			row.number("elapsed_ms", value.elapsed_ms);
			row.number("deaths", value.deaths);
			maybe_number(row.doc(), row.node, "net_xp", value.net_xp);
			maybe_number(row.doc(), row.node, "net_gold", value.net_gold);
		}

		void visit(Object row, ExileProgress::Visit const& visit)
		{
			area(row.object("area"), visit.area);
			totals(row.object("totals"), visit.totals);
		}

		void event_value(Object row, char const* key, ExileEvent::Value const& value)
		{
			std::visit(
				[&]<class T>(T const& v)
				{
					if constexpr (std::is_same_v<T, std::monostate>) yyjson_mut_obj_add_null(row.doc(), row.node, key);
					else if constexpr (std::is_same_v<T, bool>) row.flag(key, v);
					else if constexpr (std::is_same_v<T, std::int64_t>)
						yyjson_mut_obj_add_sint(row.doc(), row.node, key, v);
					else if constexpr (std::is_same_v<T, std::string>) row.text(key, v);
					else area(row.object(key), v);
				},
				value);
		}
	} // namespace

	std::string_view name(ExileEvent::Kind kind)
	{
		using enum ExileEvent::Kind;
		switch (kind)
		{
		case scene: return "scene";
		case character: return "character";
		case area: return "area";
		case panel: return "panel";
		case level: return "level";
		case xp: return "xp";
		case gold: return "gold";
		case death: return "death";
		case unique_death: return "unique_death";
		}
		std::unreachable();
	}

	static void write_events(Object out, std::vector<ExileEvent> const& events)
	{
		auto* list = out.array("events");
		for (auto& item : events)
		{
			auto row = out.add(list);
			row.number("sequence", item.sequence);
			row.number("observed_ms", item.observed_ms);
			row.text("kind", name(item.kind));
			if (!item.subject.empty()) row.text("subject", item.subject);
			event_value(row, "before", item.before);
			event_value(row, "after", item.after);
			if (item.kind == ExileEvent::Kind::unique_death)
			{
				row.number("entity", item.entity);
				row.number("address", item.address);
				row.number("tree", item.tree);
				row.number("area_key", item.area);
			}
		}
	}

	void write(Object out, ExileSession const& session, bool include_events)
	{
		out.flag("connected", session.lease.has_value());
		out.flag("historical", session.historical);
		out.flag("gap", session.gap);
		if (auto& local = session.identity)
		{
			auto row = out.object("identity");
			identity(row.doc(), row.node, *local);
			row.text("league", local->league);
		}
		if (auto& sample = session.latest)
		{
			out.number("sequence", sample->sequence);
			out.number("observed_ms", sample->observed_ms);
			if (auto& origin = sample->process)
			{
				auto process = out.object("process");
				process.number("pid", origin->pid);
				process.number("started", origin->started);
				process.text("executable", origin->executable);
				process.number("image_base", origin->image_base);
			}
			if (auto* model = std::get_if<poe2::state::Snapshot>(&sample->reading))
				write(out.object("snapshot"), *model);
			else out.text("error", std::get<std::string>(sample->reading));
		}
		if (auto& progress = session.progress)
		{
			auto row = out.object("progress");
			totals(row.object("session"), progress->session);
			if (progress->current) visit(row.object("current"), *progress->current);
			auto* recent = row.array("recent");
			for (auto& item : progress->recent) visit(row.add(recent), item);
			row.number("completed", progress->completed);
			row.number("town_ms", progress->town_ms);
			row.number("field_ms", progress->field_ms);
			if (progress->xp_per_hour) row.number("xp_per_hour", *progress->xp_per_hour);
			if (progress->eta_seconds) row.number("eta_seconds", *progress->eta_seconds);
		}
		if (include_events) write_events(out, session.events);
	}

	void write(Object out, Events const& events)
	{
		out.flag("connected", events.connected);
		out.flag("historical", events.offline_at_ms != 0);
		if (events.offline_at_ms) out.number("observed_ms", events.offline_at_ms);
		out.flag("gap", events.gap);
		write_events(out, events.items);
	}
} // namespace retinue::tools
