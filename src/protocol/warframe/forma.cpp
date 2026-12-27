module;
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		void save_key(wire::BuildReceipt& msg, BuildReceipt const& key)
		{
			msg.set_id(key.id);
			msg.set_revision(key.revision);
		}
		bool key_ok(wire::BuildReceipt const& msg)
		{
			return !msg.id().empty() && bounded(msg.id(), 256) && msg.revision() && msg.revision() <= INT64_MAX;
		}

		void labels(auto& dst, auto const& src)
		{
			dst.set_title(src.title);
			for (auto& a : src.arcanes)
			{
				auto* row = dst.add_arcanes();
				row->set_name(a.name);
				if (a.rank) row->set_rank(*a.rank);
			}
			for (auto& name : src.ability_override) dst.add_ability_override(name);
		}

		bool read_labels(auto& dst, auto const& src)
		{
			if (!bounded(src.title(), 1024) || src.arcanes_size() > 16 || src.ability_override_size() > 16)
				return false;
			dst.title = src.title();
			for (auto& a : src.arcanes())
			{
				if (a.name().empty() || !bounded(a.name(), 1024) || a.rank() > 128) return false;
				auto& row = dst.arcanes.emplace_back();
				row.name = a.name();
				if (a.has_rank()) row.rank = a.rank();
			}
			for (auto& name : src.ability_override())
			{
				if (!bounded(name, 1024)) return false;
				dst.ability_override.push_back(name);
			}
			return true;
		}
	} // namespace

	void write(wire::Request& out, PlanBuild const& request)
	{
		auto& plan = *out.mutable_plan_build();
		if (auto* saved = std::get_if<BuildReceipt>(&request.input)) return save_key(*plan.mutable_saved(), *saved);
		if (auto* read = std::get_if<ReadPlan>(&request.input))
		{
			auto* stored = plan.mutable_stored();
			save_key(*stored->mutable_group(), read->group);
			stored->set_stamp(read->stamp);
			return;
		}
		auto& src = std::get<FormaLoadout>(request.input);
		auto& dst = *plan.mutable_loadout();
		dst.set_item(src.item);
		dst.set_capacity(src.capacity);
		dst.set_needs_unlock(src.needs_unlock);
		dst.set_allow_omni(src.allow_omni);
		dst.set_allow_umbral(src.allow_umbral);
		dst.set_prefer_omni(src.prefer_omni);
		if (src.max_cost) dst.set_max_cost(*src.max_cost);
		for (auto& s : src.slots)
		{
			auto* row = dst.add_slots();
			row->set_id(s.id);
			row->set_role(s.role);
			row->set_polarity(s.polarity);
			row->set_swap_locked(s.swap_locked);
		}
		for (auto& member : src.members)
		{
			auto* row = dst.add_members();
			row->set_id(member.id);
			labels(*row, member);
			for (auto& e : member.elemental_order) row->add_elemental_order(e);
			for (auto& mod : member.mods)
			{
				auto* m = row->add_mods();
				m->set_slot(mod.slot);
				m->set_polarity(mod.polarity);
				if (mod.drain) m->set_drain(*mod.drain);
				m->set_name(mod.name);
				if (mod.rank) m->set_rank(*mod.rank);
				m->set_fixed(mod.fixed);
				for (auto& element : mod.elements) m->add_elements(element);
			}
		}
	}

	std::expected<Request, Response> plan_request(wire::Request& in)
	{
		auto reject = std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
		auto& plan = in.plan_build();
		if (plan.has_saved())
		{
			if (!key_ok(plan.saved())) return reject;
			return Request{in.id(), PlanBuild{BuildReceipt{plan.saved().id(), plan.saved().revision()}}};
		}
		if (plan.has_stored())
		{
			auto& stored = plan.stored();
			auto& group = stored.group();
			if (!key_ok(group) || !stored.stamp() || stored.stamp() > INT64_MAX) return reject;
			return Request{in.id(), PlanBuild{ReadPlan{{group.id(), group.revision()}, stored.stamp()}}};
		}
		if (!plan.has_loadout()) return reject;
		auto& src = plan.loadout();
		if (!src.capacity() || src.capacity() > 512 || !src.slots_size() || src.slots_size() > 12 ||
			!src.members_size() || src.members_size() > 32)
			return reject;
		FormaLoadout dst;
		if (!bounded(src.item(), 1024)) return reject;
		dst.item = src.item();
		dst.capacity = src.capacity();
		dst.needs_unlock = src.needs_unlock();
		dst.allow_omni = src.allow_omni();
		dst.allow_umbral = src.allow_umbral();
		dst.prefer_omni = src.prefer_omni();
		if (src.has_max_cost()) dst.max_cost = src.max_cost();
		for (auto& s : src.slots())
		{
			if (s.id().empty() || !bounded(s.id(), 128) || !bounded(s.role(), 16) || !bounded(s.polarity(), 32))
				return reject;
			dst.slots.emplace_back(s.id(), s.role(), s.polarity(), s.swap_locked());
		}
		for (auto& m : src.members())
		{
			if (m.id().empty() || !bounded(m.id(), 512) || m.mods_size() > src.slots_size()) return reject;
			auto& member = dst.members.emplace_back();
			member.id = m.id();
			if (!read_labels(member, m) || m.elemental_order_size() > 4) return reject;
			for (auto& e : m.elemental_order())
			{
				if (!bounded(e, 16)) return reject;
				member.elemental_order.push_back(e);
			}
			for (auto& mod : m.mods())
			{
				if ((mod.slot().empty() && (mod.fixed() || mod.name().empty())) ||
					(mod.name().empty() && (!mod.has_drain() || mod.polarity().empty())) || !bounded(mod.slot(), 128) ||
					!bounded(mod.polarity(), 32) || !bounded(mod.name(), 1024) || mod.rank() > 128 ||
					mod.drain() > 512 || mod.elements_size() > 4)
					return reject;
				auto& row = member.mods.emplace_back();
				row.slot = mod.slot();
				row.polarity = mod.polarity();
				row.name = mod.name();
				if (mod.has_drain()) row.drain = mod.drain();
				if (mod.has_rank()) row.rank = mod.rank();
				row.fixed = mod.fixed();
				for (auto& element : mod.elements())
				{
					if (!bounded(element, 16)) return reject;
					row.elements.push_back(element);
				}
			}
		}
		return Request{in.id(), PlanBuild{std::move(dst)}};
	}

	void write(wire::Response& out, FormaPlan const& src)
	{
		auto& dst = *out.mutable_forma_plan();
		if (src.saved) save_key(*dst.mutable_saved(), *src.saved);
		dst.set_plan_stamp(src.plan_stamp);
		dst.set_basis(wire::FormaPlan::Basis(src.basis));
		dst.set_target(src.target);
		dst.set_status(wire::FormaPlan::Status(src.status));
		dst.set_detail(src.detail);
		dst.set_cost(src.cost);
		dst.set_item(src.item);
		for (auto& warning : src.warnings) dst.add_warnings(warning);
		for (auto& s : src.slots)
		{
			auto* slot = dst.add_slots();
			slot->set_id(s.id);
			slot->set_before(s.before);
			slot->set_after(s.after);
		}
		for (auto& op : src.operations)
		{
			auto* row = dst.add_operations();
			row->set_slot(op.slot);
			row->set_swap_with(op.swap_with);
			row->set_polarity(op.polarity);
		}
		for (auto& fit : src.builds)
		{
			auto* row = dst.add_builds();
			row->set_member(fit.member);
			labels(*row, fit);
			row->set_capacity(fit.capacity);
			row->set_used(fit.used);
			for (auto& a : fit.assignments)
			{
				auto* dst = row->add_assignments();
				dst->set_source(a.source);
				dst->set_slot(a.slot);
				dst->set_polarity(a.polarity);
				dst->set_drain(a.drain);
				dst->set_name(a.name);
				if (a.rank) dst->set_rank(*a.rank);
			}
		}
	}

	Result<Response> plan_response(wire::Response& in)
	{
		auto& msg = in.forma_plan();
		auto reject = fail(Errc::decode, "invalid Forma plan");
		bool authored = msg.basis() == wire::FormaPlan::AUTHORED;
		if (!wire::FormaPlan::Basis_IsValid(msg.basis()) || msg.plan_stamp() > INT64_MAX ||
			(authored && msg.plan_stamp()) || (!authored && !msg.has_saved()) ||
			(msg.basis() == wire::FormaPlan::OWNED) != !msg.target().empty() || !bounded(msg.target(), max_frame))
			return reject;
		bool ready = msg.status() == wire::FormaPlan::OPTIMAL || msg.status() == wire::FormaPlan::FEASIBLE;
		if (!wire::FormaPlan::Status_IsValid(msg.status()) || msg.status() == wire::FormaPlan::UNKNOWN ||
			(msg.has_saved() && !key_ok(msg.saved())) || msg.builds_size() > 32 || msg.operations_size() > 24 ||
			ready != bool(msg.builds_size()) || (!ready && (msg.operations_size() || msg.cost())))
			return reject;
		FormaPlan result;
		if (msg.has_saved()) result.saved.emplace(msg.saved().id(), msg.saved().revision());
		result.plan_stamp = msg.plan_stamp();
		result.basis = FormaPlan::Basis(msg.basis());
		result.target = msg.target();
		result.status = FormaPlan::Status(msg.status());
		result.cost = msg.cost();
		result.detail = msg.detail();
		if (msg.slots_size() > 12 || ready != bool(msg.slots_size()) || msg.warnings_size() > 768 ||
			!bounded(msg.item(), 1024))
			return reject;
		result.item = msg.item();
		for (auto& warning : msg.warnings()) result.warnings.push_back(warning);
		for (auto& s : msg.slots())
		{
			if (s.id().empty() || s.before().empty() || s.after().empty()) return reject;
			result.slots.emplace_back(s.id(), s.before(), s.after());
		}
		for (auto& op : msg.operations())
		{
			if (op.slot().empty() || op.polarity().empty() || op.slot() == op.swap_with()) return reject;
			result.operations.emplace_back(op.slot(), op.swap_with(), op.polarity());
		}
		for (auto& fit : msg.builds())
		{
			if (fit.member().empty() || fit.used() > fit.capacity() || fit.assignments_size() > 12) return reject;
			auto& row = result.builds.emplace_back();
			row.member = fit.member();
			if (!read_labels(row, fit)) return reject;
			row.capacity = fit.capacity();
			row.used = fit.used();
			for (auto& a : fit.assignments())
			{
				if (a.slot().empty() || (a.source().empty() && a.name().empty()) || a.polarity().empty() ||
					a.rank() > 128 || !bounded(a.name(), 1024))
					return reject;
				auto& item = row.assignments.emplace_back(a.source(), a.slot(), a.polarity(), a.drain(), a.name());
				if (a.has_rank()) item.rank = a.rank();
			}
		}
		return Response{in.id(), std::move(result)};
	}
} // namespace retinue::service
