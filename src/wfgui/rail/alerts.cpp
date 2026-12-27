module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module retinue.wfgui.app;
import retinue.protocol.mutation;

namespace retinue::wfgui
{
	namespace
	{
		using Field = AlertField;
		using Rule = service::FissureFilter;
		using Mode = service::Mode;

		std::string Rule::* property(Field field)
		{
			switch (field)
			{
			case Field::tier: return &Rule::type;
			case Field::mission: return &Rule::mode;
			case Field::location: return &Rule::location;
			case Field::path: return &Rule::steel_path;
			case Field::lifetime: return nullptr;
			}
			return nullptr;
		}

		std::vector<std::string> choices(Field field)
		{
			switch (field)
			{
			case Field::lifetime:
				return {alert_name(Mode::off), alert_name(Mode::session), alert_name(Mode::persistent)};
			case Field::tier: return {"all", "lith", "meso", "neo", "axi", "requiem", "omnia"};
			case Field::mission:
				return {"all", "Alchemy", "Assault", "Capture", "Defense", "Disruption", "Excavation", "Exterminate",
					"Hive Sabotage", "Interception", "Mobile Defense", "Rescue", "Sabotage", "Spy", "Survival",
					"Void Armageddon", "Void Cascade", "Void Flood"};
			case Field::location:
				return {"all", "Ceres", "Deimos", "Earth", "Eris", "Europa", "Jupiter", "Kuva Fortress", "Lua", "Mars",
					"Mercury", "Neptune", "Phobos", "Pluto", "Saturn", "Sedna", "Uranus", "Venus", "Void", "Zariman"};
			case Field::path: return {"all", "normal", "steelPath"};
			}
			return {};
		}
	} // namespace

	std::vector<ActivityIssue> activity_issues(
		std::string_view calendar, std::string_view policy, std::string_view fissures)
	{
		std::vector<ActivityIssue> result;
		auto add = [&](std::string_view issue, char const* name)
		{
			if (issue.empty()) return;
			auto row = std::ranges::find(result, issue, &ActivityIssue::reason);
			if (row == result.end()) result.push_back({issue, name, 1});
			else
			{
				row->sources.append(", ").append(name);
				++row->count;
			}
		};
		add(calendar, "Calendar");
		add(policy, "Alerts");
		add(fissures, "Fissures");
		return result;
	}

	std::string alert_name(Mode mode)
	{
		switch (mode)
		{
		case Mode::off: return "Off";
		case Mode::session: return "GUI";
		case Mode::persistent: return "On";
		}
		return "--";
	}

	std::string alert_label(Field field, std::string const& value)
	{
		if (value == "all") return "Any";
		if (field == Field::path && value == "steelPath") return "Steel Path";
		auto text = value;
		if (!text.empty() && text.front() >= 'a' && text.front() <= 'z') text.front() -= 'a' - 'A';
		return text;
	}

	ui::Rect AlertChoice::placement(ui::Rect anchor, ui::Size area) const
	{
		ui::PopoverPlacement place{anchor, ui::HorizontalAlignment::center, 3};
		return place.resolve({0, 0, area.width, area.height},
			{field == Field::lifetime ? 175. : 159., 8. + line * std::min<std::size_t>(8, options.size())});
	}

	void Workbench::notifications(Mode mode, Rules filters)
	{
		auto& page = policy->value;
		if (!page || policy_busy() || !policy->error.empty()) return;
		if (rules() && (filters.empty() || rules()->base != page->cursor)) return;
		if (page->mode == mode && (filters.empty() || filters == page->filters)) return;
		auto ok = desktop.notifications({service::mutation_id(), page->cursor.revision, mode, std::move(filters)});
		if (ok) policy_busy.set(true);
		banner.set(ok ? "" : std::string(ok.error().operation));
	}

	Rules const& Workbench::rule_rows() const
	{
		static const Rules empty;
		if (rules()) return rules()->rows;
		return policy->value ? policy->value->filters : empty;
	}

	void Workbench::open_alert(ui::Rect anchor, Field field, unsigned row)
	{
		auto& page = policy->value;
		if (!page || policy_busy() || !policy->error.empty() || navigation->layer() != Layer::none) return;
		if (field == Field::lifetime && rules()) return;
		auto values = choices(field);
		auto current = alert_name(page->mode);
		if (auto member = property(field))
		{
			if (row >= rule_rows().size() || page->mode == Mode::off) return;
			current = rule_rows()[row].*member;
		}
		// Imported rules can have more specific locations or older spellings.
		auto index = unsigned(std::ranges::find(values, current) - values.begin());
		if (index == values.size()) values.push_back(current);
		AlertChoice choice{field, page->cursor, row, index, ui::Observable(index), std::move(values)};
		alertButton.set({});
		alert_scroll.scrollTo(AlertChoice::target(index));
		alertFocus.set(index);
		popup(std::move(choice), anchor);
	}

	bool Workbench::alert_open() const
	{
		return menu() && std::holds_alternative<AlertChoice>(menu()->subject);
	}

	void Workbench::alert_key(session::Key const& key)
	{
		if (!alert_open()) return;
		auto& choice = std::get<AlertChoice>(menu()->subject);
		auto current = choice.highlight();
		using enum session::Key::Code;
		if (key.code == escape || key.code == tab) return dismiss_menu();
		if (key.code == enter || key.code == space)
		{
			if (!key.repeat && !key.alt && !key.control && !key.shift && alertFocus() == current) choose_alert(current);
			return;
		}
		auto index = session::choice_index(key, current, unsigned(choice.options.size()));
		if (!index) return;
		alert_scroll.scrollTo(AlertChoice::target(*index));
		alertFocus.set(*index);
		choice.highlight.set(*index);
	}

	void Workbench::choose_alert(unsigned index)
	{
		if (!alert_open()) return;
		auto choice = std::get<AlertChoice>(menu()->subject);
		if (!policy->value || choice.base != policy->value->cursor || policy_busy() || !policy->error.empty())
			return navigate([](Navigation& n) { n.escape(); });
		dismiss_menu();
		if (index == choice.selected || index >= choice.options.size()) return;
		if (choice.field == Field::lifetime)
		{
			if (index < alert_modes.size()) notifications(alert_modes[index]);
			return;
		}
		auto member = property(choice.field);
		if (!member || choice.row >= rule_rows().size()) return;
		RuleDraft draft{choice.base, rule_rows()};
		draft.rows[choice.row].*member = choice.options[index];
		if (draft.rows == policy->value->filters) rules.set({});
		else rules.set(std::move(draft));
	}

	void Workbench::add_rule()
	{
		if (!policy->value || policy->value->mode == Mode::off || !policy->error.empty() || policy_busy() ||
			rule_rows().size() >= 512)
			return;
		RuleDraft draft{policy->value->cursor, rule_rows()};
		draft.rows.push_back({"all", "all", "all", "all"});
		rules.set(std::move(draft));
	}

	void Workbench::remove_rule(unsigned row)
	{
		if (!policy->value || policy->value->mode == Mode::off || !policy->error.empty() || policy_busy() ||
			rule_rows().size() < 2 || row >= rule_rows().size())
			return;
		RuleDraft draft{policy->value->cursor, rule_rows()};
		draft.rows.erase(draft.rows.begin() + row);
		if (draft.rows == policy->value->filters) rules.set({});
		else rules.set(std::move(draft));
	}

	void Workbench::apply_rules()
	{
		if (!rules() || !policy->value || rules()->base != policy->value->cursor) return;
		notifications(policy->value->mode, rules()->rows);
	}

	void Workbench::reconcile_rules(DesktopState const& state)
	{
		auto& page = state.notifications.value;
		if (alert_open() && (!page || !state.notifications.error.empty() || state.notification_pending ||
								std::get<AlertChoice>(menu()->subject).base != page->cursor))
			navigate([](Navigation& n) { n.escape(); });
		if (!rules() || (page && page->cursor == rules()->base)) return;
		if (!page || page->filters != rules()->rows)
			banner.set("Alert settings changed. Unsaved rules were discarded.");
		rules.set({});
	}
} // namespace retinue::wfgui
