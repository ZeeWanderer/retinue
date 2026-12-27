module;
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.wfgui.app;

namespace retinue::wfgui
{
	using namespace service;
	namespace
	{
		std::optional<unsigned> amount(std::string const& text, unsigned limit)
		{
			unsigned value{};
			auto end = text.data() + text.size();
			auto r = std::from_chars(text.data(), end, value);
			if (r.ec != std::errc{} || r.ptr != end || value > limit) return {};
			return value;
		}
	} // namespace

	BuildAnalysis::BuildAnalysis(BuildStats reply, unsigned value) : result(std::move(reply)), armor(value)
	{
		for (auto& effect : result.conditions) counts.emplace_back(std::to_string(effect.selected));
	}

	bool BuildAnalysis::changed(std::string const& target) const
	{
		if (amount(target, INT32_MAX) != armor) return true;
		for (unsigned i = 0; i < counts.size(); ++i)
		{
			auto& effect = result.conditions[i];
			if (amount(counts[i](), effect.limit) != effect.selected) return true;
		}
		return false;
	}

	std::optional<ReadStats::Role> PlanModel::role() const
	{
		if (tab() != PlannerTab::groups || !group()) return {};
		auto member = active_member();
		if (!member) return {};
		auto& layout = member->layout.empty() ? group()->layout : member->layout;
		if (layout == "primary") return ReadStats::Role::primary;
		if (layout == "secondary") return ReadStats::Role::secondary;
		if (layout == "warframe") return ReadStats::Role::frame;
		return {};
	}

	void PlanModel::display(MemberPage next)
	{
		if (draft() || writing || !group() || selected().empty() || next == page()) return;
		if (next == MemberPage::statistics && !role()) return;
		if (next == MemberPage::planned && !fit()) return;
		if (busy() && !calculation) return;
		cancel();
		restore_planned = false;
		page.set(next);
		if (next == MemberPage::statistics && !analysis()) statistics();
	}

	void PlanModel::clear_analysis()
	{
		analysis.set(nullptr);
		armor.set("0");
		scenario.set(1);
	}

	void PlanModel::statistics()
	{
		auto target = role();
		if (!target || busy() || page() != MemberPage::statistics) return;
		auto& g = group()->info;
		ReadStats::Member source{{g.id, g.revision}, selected()};
		ReadStats read;
		read.selections.push_back({*target, source});
		read.bounds = true;
		if (*target != ReadStats::Role::frame)
		{
			auto value = amount(armor(), INT32_MAX);
			if (!value)
			{
				error.set("Target armor must be a nonnegative whole number.");
				return;
			}
			read.armor = *value;
		}
		if (auto& old = analysis())
		{
			for (unsigned i = 0; i < old->counts.size(); ++i)
			{
				auto& effect = old->result.conditions[i];
				if (!effect.enabled || effect.automatic) continue;
				auto count = amount(old->counts[i](), effect.limit);
				if (!count)
				{
					error.set("Effect counts must be whole numbers within the displayed limits.");
					return;
				}
				read.effects.emplace_back(effect.key, *count);
			}
		}
		Calculation sent{std::move(source), read.armor};
		send(std::move(read));
		if (busy()) calculation = std::move(sent);
	}

	void PlanModel::accept(BuildStats answer)
	{
		auto pending = std::exchange(calculation, std::nullopt);
		if (!pending || !group() || selected() != pending->member.id || page() != MemberPage::statistics) return;
		auto& pin = pending->member.group;
		auto& current = group()->info;
		if (answer.groups.size() != 1 || answer.target != current.definition || pin.id != current.id ||
			pin.revision != current.revision || answer.groups.front().id != pin.id ||
			answer.groups.front().revision != pin.revision)
		{
			analysis.set(nullptr);
			error.set("The saved group changed. Reopen it before calculating stats.");
			return;
		}
		analysis.set(std::make_shared<BuildAnalysis const>(std::move(answer), pending->armor));
	}
} // namespace retinue::wfgui
