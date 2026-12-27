module;
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.tools.builds;
import retinue.document;
import retinue.operations;

namespace retinue::tools
{
	using namespace service;
	using json::Object;

	export std::string_view name(FormaPlan::Status status)
	{
		using enum FormaPlan::Status;
		switch (status)
		{
		case optimal: return "optimal";
		case feasible: return "feasible";
		case impossible: return "impossible";
		case limit: return "limit";
		case incomplete: return "incomplete";
		}
		std::unreachable();
	}

	export std::string_view name(FormaPlan::Basis basis)
	{
		switch (basis)
		{
		case FormaPlan::Basis::authored: return "authored";
		case FormaPlan::Basis::snapshot: return "snapshot";
		case FormaPlan::Basis::owned: return "owned";
		}
		std::unreachable();
	}

	export std::string_view name(BuildStats::Mode mode)
	{
		using enum BuildStats::Mode;
		switch (mode)
		{
		case selected: return "selected";
		case inactive: return "inactive";
		case lower: return "lower";
		case upper: return "upper";
		}
		std::unreachable();
	}

	void key(Object out, BuildReceipt const& receipt)
	{
		out.text("id", receipt.id);
		out.number("revision", receipt.revision);
	}

	export void write(Object out, Builds const& data)
	{
		auto* groups = out.array("groups");
		for (auto& group : data.groups)
		{
			auto row = out.add(groups);
			row.text("id", group.id);
			row.number("revision", group.revision);
			row.number("plan_stamp", group.plan_stamp);
			row.text("name", group.name);
			row.text("definition", group.definition);
			row.number("members", group.members);
			if (!group.document.empty())
			{
				std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
					yyjson_read(group.document.data(), group.document.size(), 0), yyjson_doc_free);
				if (doc)
					yyjson_mut_obj_add_val(row.doc(), row.node, "document",
						yyjson_val_mut_copy(row.doc(), yyjson_doc_get_root(doc.get())));
				else row.text("invalid_document", group.document);
			}
		}
		if (!data.next.empty()) out.text("after", data.next);
	}

	export void write(Object out, FormaPlan const& plan)
	{
		out.text("status", name(plan.status));
		out.text("detail", plan.detail);
		out.number("plan_stamp", plan.plan_stamp);
		out.text("basis", name(plan.basis));
		if (!plan.item.empty()) out.text("item", plan.item);
		auto* polarities = out.array("slots");
		for (auto& slot : plan.slots)
		{
			auto row = out.add(polarities);
			row.text("id", slot.id);
			row.text("before", slot.before);
			row.text("after", slot.after);
		}
		auto* warnings = out.array("warnings");
		for (auto& w : plan.warnings) yyjson_mut_arr_add_strcpy(out.doc(), warnings, w.c_str());
		if (plan.saved) key(out.object("saved"), *plan.saved);
		if (!plan.builds.empty()) out.number("cost", plan.cost);
		auto* actions = out.array("operations");
		for (auto& action : plan.operations)
		{
			auto row = out.add(actions);
			row.text("slot", action.slot);
			if (!action.swap_with.empty()) row.text("swap_with", action.swap_with);
			row.text("polarity", action.polarity);
		}
		auto* fits = out.array("builds");
		for (auto& fit : plan.builds)
		{
			auto row = out.add(fits);
			row.text("member", fit.member);
			if (!fit.title.empty()) row.text("title", fit.title);
			auto* arcanes = row.array("arcanes");
			for (auto& arcane : fit.arcanes)
			{
				auto item = row.add(arcanes);
				item.text("name", arcane.name);
				if (arcane.rank) item.number("rank", *arcane.rank);
			}
			auto* abilities = row.array("ability_override");
			for (auto& a : fit.ability_override) yyjson_mut_arr_add_strcpy(out.doc(), abilities, a.c_str());
			row.number("capacity", fit.capacity);
			row.number("used", fit.used);
			auto* slots = row.array("assignments");
			for (auto& mod : fit.assignments)
			{
				auto item = row.add(slots);
				if (!mod.source.empty()) item.text("source", mod.source);
				if (!mod.name.empty()) item.text("name", mod.name);
				if (mod.rank) item.number("rank", *mod.rank);
				item.text("slot", mod.slot);
				item.text("polarity", mod.polarity);
				item.number("drain", mod.drain);
			}
		}
	}

	export void write(Object out, BuildStats const& stats)
	{
		out.text("target", stats.target);
		out.text("profile", stats.profile);
		out.text("rules", stats.rules);
		out.text("source_digest", stats.source_digest);
		auto* bindings = out.array("bindings");
		for (auto& selected : stats.bindings)
		{
			auto row = out.add(bindings);
			row.text("slot", selected.slot);
			row.text("definition", selected.definition);
			if (!selected.instance.empty()) row.text("instance", selected.instance);
			if (selected.config) row.number("config", *selected.config);
			row.flag("unmodded", selected.unmodded);
		}
		if (stats.equipment)
		{
			auto data = out.object("equipment");
			data.number("epoch", stats.equipment->epoch);
			data.number("revision", stats.equipment->revision);
		}
		auto* groups = out.array("groups");
		for (auto& group : stats.groups) key(out.add(groups), group);
		auto* excluded = out.array("excluded");
		for (auto& note : stats.excluded) yyjson_mut_arr_add_strncpy(out.doc(), excluded, note.data(), note.size());
		auto* effects = out.array("conditions");
		for (auto& effect : stats.conditions)
		{
			auto row = out.add(effects);
			row.text("key", effect.key);
			row.number("limit", effect.limit);
			row.number("selected", effect.selected);
			row.flag("enabled", effect.enabled);
			row.flag("automatic", effect.automatic);
		}
		auto* states = out.array("states");
		for (auto& state : stats.states)
		{
			auto row = out.add(states);
			row.text("mode", name(state.mode));
			auto metrics = [](Object obj, auto& values)
			{
				auto* list = obj.array("metrics");
				for (auto& metric : values)
				{
					auto item = obj.add(list);
					item.text("name", metric.name);
					yyjson_mut_obj_add_real(item.doc(), item.node, "value", metric.value);
				}
			};
			metrics(row, state.metrics);
			auto* sources = row.array("sources");
			for (auto& source : state.sources)
			{
				auto entry = row.add(sources);
				entry.text("key", source.key);
				auto* keys = entry.array("depends_on");
				for (auto& id : source.depends_on) yyjson_mut_arr_add_strcpy(out.doc(), keys, id.c_str());
				metrics(entry, source.metrics);
			}
			auto* outcomes = row.array("outcomes");
			for (auto& outcome : state.outcomes)
			{
				auto item = row.add(outcomes);
				item.number("tier", outcome.tier);
				item.number("health", outcome.health);
				yyjson_mut_obj_add_real(item.doc(), item.node, "probability", outcome.probability);
				yyjson_mut_obj_add_real(item.doc(), item.node, "raw", outcome.raw);
			}
		}
	}
} // namespace retinue::tools
