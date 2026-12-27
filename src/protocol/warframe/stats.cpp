module;
#include <cmath>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	void write(wire::Request& out, ReadStats const& request)
	{
		auto& msg = *out.mutable_read_stats();
		msg.set_armor(request.armor);
		msg.set_bounds(request.bounds);
		for (auto& e : request.effects)
		{
			auto* effect = msg.add_effects();
			effect->set_key(e.key);
			effect->set_count(e.count);
		}
		for (auto& s : request.selections)
		{
			auto* entry = msg.add_selections();
			entry->set_role(static_cast<wire::ReadStats::Role>(s.role));
			entry->set_slot(s.slot);
			if (auto* item = std::get_if<ReadStats::Item>(&s.source))
			{
				auto* dst = entry->mutable_item();
				dst->set_selector(item->selector);
				dst->set_unmodded(item->unmodded);
				if (item->config) dst->set_config(*item->config);
			}
			else if (auto* live = std::get_if<ReadGear>(&s.source))
			{
				auto* dst = entry->mutable_gear();
				write_cursor(dst->mutable_expected(), live->expected);
				dst->set_instance(live->instance);
				if (live->snapshot) dst->set_snapshot(*live->snapshot);
			}
			else if (auto* saved = std::get_if<ReadStats::Member>(&s.source))
			{
				auto* dst = entry->mutable_saved();
				dst->set_id(saved->id);
				dst->mutable_group()->set_id(saved->group.id);
				dst->mutable_group()->set_revision(saved->group.revision);
			}
			else
			{
				auto& data = std::get<ReadStats::Loadout>(s.source);
				auto* dst = entry->mutable_loadout();
				dst->set_definition(data.definition);
				if (data.rank) dst->set_rank(*data.rank);
				dst->set_evolutions(data.evolutions);
				for (auto& item : data.upgrades)
				{
					auto* mod = dst->add_upgrades();
					mod->set_slot(item.slot);
					mod->set_item(item.item);
					if (item.rank) mod->set_rank(*item.rank);
					mod->set_instance(item.instance);
				}
				for (auto& value : data.shards) dst->add_shards(value);
				for (auto& value : data.abilities) dst->add_abilities(value);
				if (data.replaced_slot) dst->set_replaced_slot(*data.replaced_slot);
				for (auto& [name, rank] : data.ability_ranks) (*dst->mutable_ability_ranks())[name] = rank;
				for (auto& [slot, id] : data.upgrade_slots) (*dst->mutable_upgrade_slots())[slot] = id;
				for (auto& id : data.shard_slots) dst->add_shard_slots(id);
			}
		}
	}

	std::expected<Request, Response> stats_request(wire::Request& in)
	{
		auto reject = std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
		auto& q = in.read_stats();
		if (!q.selections_size() || q.selections_size() > 16 || q.effects_size() > 128 || q.armor() > INT32_MAX ||
			q.selections(0).role() == wire::ReadStats::MELEE ||
			(q.selections(0).role() == wire::ReadStats::FRAME && q.armor()))
			return reject;
		ReadStats op;
		op.armor = q.armor();
		op.bounds = q.bounds();
		std::set<std::string> effects, instances, slots;
		for (auto& e : q.effects())
		{
			if (e.key().empty() || !bounded(e.key(), 384) || !effects.insert(e.key()).second || e.count() > 10000)
				return reject;
			op.effects.emplace_back(e.key(), e.count());
		}
		std::optional<Cursor> live;
		for (auto& r : q.selections())
		{
			if (!wire::ReadStats::Role_IsValid(r.role()) || (!r.role() && !r.has_item()) || !bounded(r.slot(), 256) ||
				(!r.slot().empty() && !slots.insert(r.slot()).second))
				return reject;
			auto role = ReadStats::Role(r.role());
			if (r.has_item())
			{
				auto& i = r.item();
				if (i.selector().empty() || !bounded(i.selector(), 1024) || i.config() > 99 ||
					(i.unmodded() && i.has_config()))
					return reject;
				ReadStats::Item source{i.selector(), {}, i.unmodded()};
				if (i.has_config()) source.config = i.config();
				op.selections.emplace_back(role, std::move(source));
			}
			else if (r.has_gear())
			{
				auto& g = r.gear();
				auto mark = cursor(g.expected());
				if (!mark.epoch || !mark.revision || (live && *live != mark) || !g.has_snapshot() ||
					g.snapshot() >= 32 || g.instance().empty() || !bounded(g.instance(), 256) ||
					!instances.insert(g.instance()).second)
					return reject;
				live = mark;
				op.selections.emplace_back(role, ReadGear{mark, g.instance(), g.snapshot()});
			}
			else if (r.has_saved())
			{
				auto& g = r.saved().group();
				if (g.id().empty() || !bounded(g.id(), 256) || !g.revision() || g.revision() > INT64_MAX ||
					r.saved().id().empty() || !bounded(r.saved().id(), 512))
					return reject;
				op.selections.emplace_back(role, ReadStats::Member{{g.id(), g.revision()}, r.saved().id()});
			}
			else
			{
				auto& src = r.loadout();
				if (src.definition().empty() || !bounded(src.definition(), 1024) || src.rank() > 256 ||
					src.upgrades_size() > 32 || src.shards_size() > 5 || src.abilities_size() > 4 ||
					!bounded(src.evolutions(), 64) || src.ability_ranks_size() > 5 ||
					(src.has_replaced_slot() && (src.replaced_slot() >= 4 || src.abilities_size() != 1)) ||
					(src.shard_slots_size() && src.shard_slots_size() != src.shards_size()) ||
					src.upgrade_slots_size() > src.upgrades_size())
					return reject;
				ReadStats::Loadout data;
				data.definition = src.definition();
				if (src.has_rank()) data.rank = src.rank();
				data.evolutions = src.evolutions();
				std::set<unsigned> used;
				for (auto& m : src.upgrades())
				{
					if (m.slot() >= 32 || !used.insert(m.slot()).second || m.item().empty() ||
						!bounded(m.item(), 1024) || m.rank() > 128 || !bounded(m.instance(), 256))
						return reject;
					auto& mod = data.upgrades.emplace_back(m.slot(), m.item(), std::nullopt, m.instance());
					if (m.has_rank()) mod.rank = m.rank();
				}
				for (auto& v : src.shards())
				{
					if (v.empty() || !bounded(v, 1024)) return reject;
					data.shards.push_back(v);
				}
				for (auto& v : src.abilities())
				{
					if (v.empty() || !bounded(v, 1024)) return reject;
					data.abilities.push_back(v);
				}
				if (src.has_replaced_slot()) data.replaced_slot = src.replaced_slot();
				for (auto& [name, rank] : src.ability_ranks())
				{
					if (name.empty() || !bounded(name, 1024) || rank > 3) return reject;
					data.ability_ranks.emplace(name, rank);
				}
				std::set<std::string> ids;
				for (auto& [slot, id] : src.upgrade_slots())
				{
					if (!used.contains(slot) || id.empty() || !bounded(id, 256) || !ids.insert(id).second)
						return reject;
					data.upgrade_slots.emplace(slot, id);
				}
				for (auto& id : src.shard_slots())
				{
					if (id.empty() || !bounded(id, 256) || !ids.insert(id).second) return reject;
					data.shard_slots.push_back(id);
				}
				op.selections.emplace_back(role, std::move(data));
			}
			op.selections.back().slot = r.slot();
		}
		return Request{in.id(), std::move(op)};
	}

	void write(wire::Response& out, BuildStats const& data)
	{
		auto& dst = *out.mutable_build_stats();
		dst.set_selection_error(data.selection_error);
		for (auto& row : data.bindings)
		{
			auto* binding = dst.add_bindings();
			binding->set_slot(row.slot);
			binding->set_definition(row.definition);
			binding->set_instance(row.instance);
			if (row.config) binding->set_config(*row.config);
			binding->set_unmodded(row.unmodded);
		}
		dst.set_target(data.target);
		dst.set_profile(data.profile);
		dst.set_rules(data.rules);
		dst.set_source_digest(data.source_digest);
		for (auto& v : data.excluded) dst.add_excluded(v);
		if (data.equipment) write_cursor(dst.mutable_equipment(), *data.equipment);
		for (auto& group : data.groups)
		{
			auto* g = dst.add_groups();
			g->set_id(group.id);
			g->set_revision(group.revision);
		}
		for (auto& e : data.conditions)
		{
			auto* c = dst.add_conditions();
			c->set_key(e.key);
			c->set_limit(e.limit);
			c->set_selected(e.selected);
			c->set_enabled(e.enabled);
			c->set_automatic(e.automatic);
		}
		for (auto& row : data.states)
		{
			auto* state = dst.add_states();
			state->set_mode(static_cast<wire::BuildStats::Mode>(row.mode));
			auto metrics = [](auto* output, auto& values)
			{
				for (auto& m : values)
				{
					auto* v = output->add_metrics();
					v->set_name(m.name);
					v->set_value(m.value);
				}
			};
			metrics(state, row.metrics);
			for (auto& source : row.sources)
			{
				auto* entry = state->add_sources();
				entry->set_key(source.key);
				for (auto& key : source.depends_on) entry->add_depends_on(key);
				metrics(entry, source.metrics);
			}
			for (auto& o : row.outcomes)
			{
				auto* v = state->add_outcomes();
				v->set_tier(o.tier);
				v->set_probability(o.probability);
				v->set_raw(o.raw);
				v->set_health(o.health);
			}
		}
	}

	Result<Response> stats_response(wire::Response& in)
	{
		auto invalid = []
		{
			return fail(Errc::decode, "invalid statistics");
		};
		auto& src = in.build_stats();
		BuildStats data;
		if (!src.selection_error().empty())
		{
			if (src.states_size() || !bounded(src.selection_error(), 8192)) return invalid();
			data.selection_error = src.selection_error();
			return Response{in.id(), std::move(data)};
		}
		if (src.target().empty() || src.rules().empty() || src.groups_size() > 16 || src.excluded_size() > 1024 ||
			src.bindings_size() > 16 || src.conditions_size() > 64 ||
			(src.states_size() != 1 && src.states_size() != 4 && (src.states_size() || !src.excluded_size())))
			return invalid();
		for (auto& b : src.bindings())
		{
			if (b.definition().empty() || b.slot().empty() || b.config() > 99) return invalid();
			auto& binding =
				data.bindings.emplace_back(b.slot(), b.definition(), b.instance(), std::nullopt, b.unmodded());
			if (b.has_config()) binding.config = b.config();
		}
		data.target = src.target();
		data.profile = src.profile();
		data.rules = src.rules();
		data.source_digest = src.source_digest();
		if (src.has_equipment()) data.equipment = cursor(src.equipment());
		for (auto& g : src.groups()) data.groups.emplace_back(g.id(), g.revision());
		for (auto& text : src.excluded()) data.excluded.push_back(text);
		for (auto& e : src.conditions())
		{
			if (e.key().empty() || e.selected() > e.limit() || (!e.enabled() && e.selected())) return invalid();
			data.conditions.emplace_back(e.key(), e.limit(), e.selected(), e.enabled(), e.automatic());
		}
		for (auto& row : src.states())
		{
			if (int(row.mode()) != int(data.states.size()) || !row.metrics_size() || row.metrics_size() > 128 ||
				row.outcomes_size() > 2 || row.sources_size() > 160)
				return invalid();
			auto& state = data.states.emplace_back();
			state.mode = BuildStats::Mode(row.mode());
			auto metrics = [](auto& values, auto& output)
			{
				for (auto& m : values)
				{
					if (m.name().empty() || !bounded(m.name(), 128) || !std::isfinite(m.value())) return false;
					output.emplace_back(m.name(), m.value());
				}
				return true;
			};
			if (!metrics(row.metrics(), state.metrics)) return invalid();
			std::set<std::string> seen;
			for (auto& source : row.sources())
			{
				if (source.key().empty() || !bounded(source.key(), 513) || source.depends_on_size() > 64 ||
					source.metrics_size() > 64)
					return invalid();
				auto& dst = state.sources.emplace_back(source.key());
				for (auto& key : source.depends_on())
				{
					if (!seen.contains(key)) return invalid();
					dst.depends_on.push_back(key);
				}
				if (!seen.insert(source.key()).second || !metrics(source.metrics(), dst.metrics)) return invalid();
			}
			for (auto& o : row.outcomes())
			{
				if (!std::isfinite(o.raw()) || !(o.probability() > 0 && o.probability() <= 1)) return invalid();
				state.outcomes.emplace_back(o.tier(), o.probability(), o.raw(), o.health());
			}
		}
		return Response{in.id(), std::move(data)};
	}
} // namespace retinue::service
