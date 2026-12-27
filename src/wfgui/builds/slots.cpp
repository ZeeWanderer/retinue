module;
#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

module retinue.wfgui.app;

namespace retinue::wfgui
{
	using Slot = service::GearDetail::Slot;
	namespace
	{
		std::string region(std::string const& role)
		{
			if (role == "mod") return "Mods";
			if (role == "arcane") return "Arcanes";
			if (role == "requiem") return "Requiem";
			if (role == "parazon") return "Parazon";
			if (role == "aura" || role == "exilus" || role == "stance") return "Special slots";
			return "Other slots";
		}

		// The solver addresses player mods by position on the target. Imported
		// builds already carry topology IDs, even on slots with no player index.
		std::string source_slot(SavedMember const& member, SavedMember::Mod const& mod, std::vector<Slot> const& slots)
		{
			if (!member.player_config || !mod.position) return mod.slot;
			auto pos = std::ranges::find(slots, *mod.position, &Slot::position);
			return pos == slots.end() ? std::string{} : pos->id;
		}
	} // namespace

	std::vector<Slot> const& PlanModel::target_slots() const
	{
		return plan() && plan()->basis == service::FormaPlan::Basis::owned ? owned_slots : group()->slots;
	}

	service::FormaPlan::Fit const* PlanModel::fit() const
	{
		using Plan = service::FormaPlan;
		auto& result = plan();
		if (!result || !group() || selected().empty() || result->slots.empty() ||
			(result->status != Plan::Status::optimal && result->status != Plan::Status::feasible))
			return nullptr;
		auto member = std::ranges::find(group()->members, selected(), &SavedMember::id);
		auto match = std::ranges::find(result->builds, selected(), &Plan::Fit::member);
		if (member == group()->members.end() || match == result->builds.end() || match->used > match->capacity ||
			std::ranges::count(result->builds, selected(), &Plan::Fit::member) != 1)
			return nullptr;
		auto& slots = target_slots();
		for (auto& slot : slots)
			if (slot.planner && std::ranges::find(result->slots, slot.id, &Plan::Slot::id) == result->slots.end())
				return nullptr;
		for (auto& slot : result->slots)
			if (std::ranges::count(slots, slot.id, &Slot::id) != 1 ||
				std::ranges::count(result->slots, slot.id, &Plan::Slot::id) != 1)
				return nullptr;
		for (auto& assignment : match->assignments)
		{
			auto to = std::ranges::find(result->slots, assignment.slot, &Plan::Slot::id);
			if (to == result->slots.end() || to->after != assignment.polarity ||
				std::ranges::count(match->assignments, assignment.slot, &Plan::Assignment::slot) != 1)
				return nullptr;
		}
		unsigned assigned = 0;
		for (auto& mod : member->mods)
		{
			auto id = source_slot(*member, mod, slots);
			auto from = std::ranges::find(slots, id, &Slot::id);
			if (mod.arcane || (from != slots.end() && from->role == "arcane")) continue;
			if (from == slots.end() || std::ranges::count(match->assignments, id, &Plan::Assignment::source) != 1)
				return nullptr;
			++assigned;
		}
		return assigned == match->assignments.size() ? &*match : nullptr;
	}

	std::vector<SlotRegion> slot_regions(
		SavedMember const& member, std::vector<Slot> const& baseline, service::FormaPlan const* plan)
	{
		auto mods = member.mods;
		auto slots = plan || member.slots.empty() ? baseline : member.slots;
		if (plan)
		{
			// Final slots include untouched and empty positions, not just changes.
			for (auto& slot : slots)
			{
				auto final = std::ranges::find(plan->slots, slot.id, &service::FormaPlan::Slot::id);
				if (final != plan->slots.end()) slot.polarity = final->after;
			}
			auto fit = std::ranges::find(plan->builds, member.id, &service::FormaPlan::Fit::member);
			if (fit != plan->builds.end())
				for (auto& mod : mods)
				{
					mod.slot = source_slot(member, mod, slots);
					auto at = std::ranges::find(fit->assignments, mod.slot, &service::FormaPlan::Assignment::source);
					if (at == fit->assignments.end()) continue;
					mod.slot = at->slot;
					mod.cost = at->drain;
				}
		}

		std::vector<SlotRegion> result;
		auto append = [&](SavedMember::Mod mod, std::string role, std::string polarity, bool locked)
		{
			auto title = region(role);
			auto it = std::ranges::find(result, title, &SlotRegion::title);
			if (it == result.end())
			{
				result.push_back({std::move(title), {}});
				it = result.end() - 1;
			}
			it->cells.emplace_back(std::move(mod), std::move(role), std::move(polarity), locked);
		};
		for (auto& slot : slots)
		{
			auto at = std::ranges::find(mods, slot.id, &SavedMember::Mod::slot);
			SavedMember::Mod cell{};
			if (at != mods.end())
			{
				cell = std::move(*at);
				mods.erase(at);
			}
			else cell.slot = slot.id;
			append(std::move(cell), slot.role, slot.polarity, !slot.unlocked);
		}
		// Legacy imports may name a position absent from the baseline. Preserve it.
		for (auto& mod : mods)
		{
			if (mod.slot.empty() && mod.position) mod.slot = std::format("Slot {}", *mod.position + 1);
			std::string role = mod.arcane                                    ? "arcane" :
			                   mod.slot.starts_with("mod-") || slots.empty() ? "mod" :
			                                                                   "observed";
			append(std::move(mod), std::move(role), {}, false);
		}
		return result;
	}
} // namespace retinue::wfgui
