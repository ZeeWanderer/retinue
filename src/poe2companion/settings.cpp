module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	namespace
	{
		template <class T>
		bool number(std::string const& text, T& value)
		{
			auto end = text.data() + text.size();
			auto parsed = std::from_chars(text.data(), end, value);
			return parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(value);
		}
	} // namespace

	std::string Model::log_title() const
	{
		auto& s = files.settings;
		bool session = settings_page == SettingsPage::session;
		std::string title = session ? "Session recap" : "Trade offers";
		if (session ? !s.area_log && s.recap == "off" : !s.offers) return title;
		switch (log_state)
		{
		case LogState::inactive:
		case LogState::waiting: return title + " - Waiting for game log";
		case LogState::missing: return title + " - Log not found";
		case LogState::unreadable: return title + " - Cannot read log";
		case LogState::listening: return title;
		}
		std::unreachable();
	}

	bool Model::store_settings(Settings next)
	{
		if (!can_edit()) return false;
		if (auto error = next.preset_problem(); !error.empty())
		{
			status = std::move(error);
			return false;
		}
		if (auto error = next.profiles.problem(); !error.empty())
		{
			status = std::move(error);
			return false;
		}
		pending_settings = std::move(next);
		write(Document::settings);
		return true;
	}

	void Model::commit_preferences(Settings next, PreferenceWrite action)
	{
		if (store_settings(std::move(next)))
		{
			preferences.committing = action;
			preferences.confirm_remove = false;
		}
	}

	void Model::finish_preferences(bool saved)
	{
		// Leaving the editor drops its continuation, not the pending write.
		if (inspection && std::exchange(inspection->saving, false) && saved) cancel_inspection();
		if (preset && std::exchange(preset->saving, false))
		{
			auto moved = std::exchange(preset->moved, {});
			if (!saved) return;
			if (!moved) return cancel_preset();
			preset->index = *moved;
			return;
		}
		auto action = std::exchange(preferences.committing, std::nullopt);
		if (!saved || !action) return;
		switch (action->destination)
		{
		case PreferenceWrite::settings: return settings_screen(SettingsPage::main);
		case PreferenceWrite::search_defaults:
			preferences.choosing_default.reset();
			++generation;
			break;
		case PreferenceWrite::replies:
			if (!action->moved) return save_reply(ReplyChange::cancel);
			preferences.reply_row = *action->moved;
			break;
		}
	}

	void Model::trade_settings()
	{
		if (!trade_active()) return;
		auto panel = front().panel;
		show(Panel::settings);
		if (panel == Panel::inspect) return;
		if (preferences.committing || preferences.listening || preferences.reply_row ||
			(preferences.keys && *preferences.keys != files.settings.keys) ||
			(preferences.profiles && (!read_profile() || *preferences.profiles != files.settings.profiles)) ||
			(preferences.warnings &&
				(!preferences.family.empty() || preferences.warnings->rows != WarningDraft(files.settings).rows)))
		{
			status = "Finish the current settings edit first";
			return;
		}
		settings_screen(panel == Panel::market ? SettingsPage::market : SettingsPage::evaluate);
	}

	void Model::pick_default(SearchOption option)
	{
		if (top() != Panel::settings || preferences.committing) return;
		if (settings_page != SettingsPage::evaluate &&
			(settings_page != SettingsPage::market || option == SearchOption::listed))
			return;
		if (preferences.choosing_default == option) preferences.choosing_default.reset();
		else preferences.choosing_default = option;
		++generation;
	}

	void Model::choose_default(SearchOption option, std::string id)
	{
		if (top() != Panel::settings || preferences.choosing_default != option ||
			!std::ranges::contains(search_choices(option), std::string_view(id), &SearchChoice::id))
			return;
		auto next = files.settings;
		auto& filters = settings_page == SettingsPage::evaluate ? next.evaluate_defaults : next.market_defaults;
		filters.value(option) = std::move(id);
		commit_preferences(std::move(next), {PreferenceWrite::search_defaults});
	}

	void Model::toggle_setting(Setting option)
	{
		auto s = files.settings;
		switch (option)
		{
		case Setting::xp: s.xp = !s.xp; break;
		case Setting::mini: s.mini = !s.mini; break;
		case Setting::area_log: s.area_log = !s.area_log; break;
		case Setting::offers: s.offers = !s.offers; break;
		case Setting::outgoing: s.outgoing = !s.outgoing; break;
		case Setting::smaller: s.scale = std::max(.75, s.scale - .05); break;
		case Setting::larger: s.scale = std::min(2., s.scale + .05); break;
		case Setting::league: s.league.clear(); break;
		case Setting::recap: s.recap = s.recap == "off" ? "mini" : s.recap == "mini" ? "full" : "off"; break;
		case Setting::corner: s.corner = !s.corner; break;
		case Setting::note_wheel: s.wheel = !s.wheel; break;
		case Setting::stash_wheel: s.stash_wheel = !s.stash_wheel; break;
		case Setting::command_wheel: s.command_wheel = !s.command_wheel; break;
		case Setting::tips:
			if (s.tips) s.tips.reset();
			else s.tips.emplace();
			break;
		}
		store_settings(std::move(s));
	}

	void Model::listen(unsigned n)
	{
		if (!can_edit() || !preferences.keys || n >= shortcut_titles.size()) return;
		if (preferences.listening == n) preferences.listening.reset();
		else preferences.listening = n;
	}

	void Model::capture(session::Chord key)
	{
		if (!preferences.listening || !preferences.keys) return;
		auto n = *preferences.listening;
		key = canonical(key);
		auto next = files.settings;
		next.keys = *preferences.keys;
		status = next.key_problem(n, key);
		if (!status.empty()) return;
		(*preferences.keys)[n] = key;
		preferences.listening.reset();
	}

	void Model::restore_keys()
	{
		if (!preferences.keys || preferences.committing) return;
		preferences.listening.reset();
		*preferences.keys = Settings{}.keys;
	}

	void Model::save_keys()
	{
		if (!preferences.keys || preferences.committing) return;
		auto next = files.settings;
		next.keys = *preferences.keys;
		commit_preferences(std::move(next), {PreferenceWrite::settings});
	}

	void Model::edit_preset(unsigned i)
	{
		if (!can_edit()) return;
		auto& entries = files.settings.presets;
		bool stash = primary.panel == Panel::stash;
		if ((!stash && primary.panel != Panel::commands) || i > entries.size() ||
			(i < entries.size() && entries[i].stash != stash))
			return;
		preset.emplace();
		preset->index = i;
		if (i < entries.size()) preset->key = entries[i].key;
		primary.reset_fields();
		utility_focus.set(0);
		++generation;
		primary.rows.jump(0, 0);
	}

	void Model::cancel_preset()
	{
		preset.reset();
		primary.reset_fields();
		utility_focus.set(0);
		++generation;
	}

	EntryOrder Model::entry_order(EntryList list) const
	{
		if (list == EntryList::presets && preset)
		{
			auto& all = files.settings.presets;
			auto n = preset->index;
			if (n >= all.size()) return {};
			// Presets are stored in two contiguous groups, stash first.
			auto stash = unsigned(std::ranges::count(all, true, &Settings::Preset::stash));
			if (all[n].stash) return {n, stash};
			return {n - stash, unsigned(all.size()) - stash, stash};
		}
		if (list == EntryList::replies && preferences.reply_row && preferences.reply != ReplyGroup::quick)
		{
			auto count = files.settings.replies.entries(preferences.reply).size();
			if (*preferences.reply_row < count) return {*preferences.reply_row, unsigned(count)};
		}
		if (list == EntryList::notes && editing && active && active <= files.notes.size() &&
			content.page == NotePage::read)
			return {active - 1, unsigned(files.notes.size())};
		return {};
	}

	void Model::move_entry(EntryList list, bool up)
	{
		auto order = entry_order(list);
		if (!order.movable(up) || !can_edit()) return;
		auto from = order.offset + order.index;
		auto to = up ? from - 1 : from + 1;
		// Move the committed entry, keeping any draft in its editor.
		if (list == EntryList::presets)
		{
			auto next = files.settings;
			std::swap(next.presets[from], next.presets[to]);
			if (store_settings(std::move(next)))
			{
				preset->saving = true;
				preset->moved = to;
				preset->confirm_remove = false;
			}
		}
		else if (list == EntryList::replies)
		{
			auto next = files.settings;
			auto& rows = next.replies.entries(preferences.reply);
			std::swap(rows[from], rows[to]);
			commit_preferences(std::move(next), {PreferenceWrite::replies, to});
		}
		else
		{
			confirm = 0;
			pending_notes.emplace(files.notes, to);
			std::swap(pending_notes->entries[from], pending_notes->entries[to]);
			write(Document::notes);
		}
	}

	void Model::save_preset(bool remove)
	{
		if (!preset || preset->saving) return;
		unsigned i = preset->index;
		auto next = files.settings;
		auto& entries = next.presets;
		if (i > entries.size()) return;
		if (remove)
		{
			if (i == entries.size()) return;
			if (!std::exchange(preset->confirm_remove, true)) return;
			entries.erase(entries.begin() + i);
		}
		else
		{
			Settings::Preset value{text(command_name), text(command), preset->key, primary.panel == Panel::stash};
			if (i < entries.size())
			{
				value.original = entries[i].original;
				entries[i] = std::move(value);
			}
			else if (value.stash)
				entries.insert(std::ranges::find(entries, false, &Settings::Preset::stash), std::move(value));
			else entries.push_back(std::move(value));
		}
		if (store_settings(std::move(next))) preset->saving = true;
	}

	bool Model::read_profile()
	{
		auto& r = preferences.profiles->rules[preferences.rule];
		if (!r.custom()) return true;
		auto& inputs = preferences.fields;
		if (inputs.contains(profile_name)) r.name = text(profile_name);
		if ((inputs.contains(profile_low) && !number(text(profile_low), r.lower)) ||
			(inputs.contains(profile_high) && !number(text(profile_high), r.upper)) || r.lower < -50 || r.lower >= 50 ||
			r.upper > 50 || r.upper <= -50 || r.lower > r.upper)
		{
			status = "Use an ordered range from -50 to 50";
			return false;
		}
		return true;
	}

	void Model::select_profile(unsigned i)
	{
		if (i >= preferences.profiles->rules.size() || !read_profile()) return;
		preferences.rule = i;
		reset_preference_fields();
	}

	void Model::add_profile()
	{
		auto& book = *preferences.profiles;
		if (book.rules.size() >= 12 || book.next_id == UINT32_MAX || !read_profile()) return;
		auto& row = book.rules.emplace_back();
		row.key = {Profile::custom, book.next_id++};
		row.name = std::format("Custom {}", row.key.id);
		row.applies.fill(true);
		row.types = {"explicit", "implicit"};
		preferences.rule = unsigned(book.rules.size() - 1);
		reset_preference_fields();
	}

	void Model::remove_profile()
	{
		auto& book = *preferences.profiles;
		auto& index = preferences.rule;
		if (!book.rules[index].custom()) return;
		book.rules.erase(book.rules.begin() + index);
		if (index == book.rules.size()) --index;
		book.repair();
		reset_preference_fields();
	}

	void Model::move_profile(bool up)
	{
		auto& list = preferences.profiles->rules;
		auto& i = preferences.rule;
		if (up ? !i : i + 1 >= list.size()) return;
		unsigned dest = up ? i - 1 : i + 1;
		std::swap(list[i], list[dest]);
		i = dest;
		++generation;
	}

	void Model::include_category(unsigned i)
	{
		auto& book = *preferences.profiles;
		auto& rule = book.rules[preferences.rule];
		rule.applies[i] = !rule.applies[i];
		book.repair();
	}

	void Model::default_for(unsigned i)
	{
		auto& book = *preferences.profiles;
		auto& rule = book.rules[preferences.rule];
		rule.applies[i] = true;
		book.defaults[i] = rule.key;
	}

	void Model::include_section(unsigned i)
	{
		auto& types = preferences.profiles->rules[preferences.rule].types;
		if (auto n = std::erase(types, sections[i]); !n) types.push_back(sections[i]);
	}

	void Model::copy_active()
	{
		auto& rule = preferences.profiles->rules[preferences.rule];
		rule.copy = !rule.copy;
	}

	void Model::reveal_merged()
	{
		auto& flag = preferences.profiles->show_hidden;
		flag = !flag;
	}

	void Model::save_profiles()
	{
		if (!read_profile()) return;
		auto next = files.settings;
		next.profiles = *preferences.profiles;
		commit_preferences(std::move(next), {PreferenceWrite::settings});
	}

	WarningDraft::WarningDraft(Settings const& settings)
	{
		rows.reserve(hazards.size() + settings.warnings.size());
		for (auto& hazard : hazards)
		{
			auto it = settings.warnings.find(hazard.id);
			bool enabled = it != settings.warnings.end();
			rows.push_back({hazard.id, hazard.label, hazard.group, enabled ? it->second : Settings::Limit{}, enabled});
		}
		for (auto& [family, limit] : settings.warnings)
		{
			if (std::ranges::none_of(hazards, [&](auto& h) { return h.id == family; }))
				rows.push_back({family, family, hazard_groups.size(), limit, true});
		}
	}

	void Model::warning_group(unsigned group)
	{
		auto& draft = preferences.warnings;
		if (!draft || preferences.committing || group >= hazard_groups.size() + (draft->rows.size() > hazards.size()))
			return;
		preferences.warning_group = group;
		settings_scroll.jump(0, 0);
		edit_warning({});
	}

	void Model::edit_warning(std::string family)
	{
		if (preferences.family == family) family.clear();
		preferences.family = std::move(family);
		preferences.fields.erase(warning_value);
		++generation;
	}

	void Model::cancel_inspection()
	{
		inspection.reset();
		primary.fields.erase(inspect_value);
		++generation;
	}

	void Model::inspect_warning(unsigned index)
	{
		auto& item = front().trade_view.item;
		if (front().panel != Panel::inspect || !item || item->ranking != "ready" || index >= item->modifiers.size() ||
			std::ranges::contains(item->conditions, "Unidentified"))
			return;
		auto& row = item->modifiers[index];
		if (row.warning.empty()) return;
		bool opening = !inspection || inspection->row != index;
		cancel_inspection();
		if (opening) inspection.emplace(index, row.warning);
	}

	void Model::set_warning(Threshold threshold)
	{
		bool single = top() == Panel::inspect;
		if (single && !inspection) return;
		auto& family = single ? inspection->family : preferences.family;
		if (family.empty()) return;
		Settings::Limit limit;
		if (threshold == Threshold::minimum || threshold == Threshold::maximum)
		{
			double n{};
			if (!number(text(single ? inspect_value : warning_value), n))
			{
				status = "Enter a numeric threshold";
				return;
			}
			(threshold == Threshold::minimum ? limit.minimum : limit.maximum) = n;
		}
		if (auto& draft = preferences.warnings; draft && !single)
		{
			if (preferences.committing) return;
			auto row = std::ranges::find(draft->rows, family, &WarningDraft::Row::family);
			if (row == draft->rows.end()) return;
			row->enabled = threshold != Threshold::off;
			if (row->enabled) row->limit = limit;
			status.clear();
			return edit_warning({});
		}
		if (!single) return;
		auto next = files.settings;
		if (threshold == Threshold::off) next.warnings.erase(family);
		else next.warnings[family] = limit;
		if (store_settings(std::move(next))) inspection->saving = true;
	}

	void Model::toggle_warning(unsigned index)
	{
		auto& draft = preferences.warnings;
		if (!draft || preferences.committing || index >= draft->rows.size()) return;
		auto& row = draft->rows[index];
		if (row.group != preferences.warning_group) return;
		row.enabled = !row.enabled;
		edit_warning({});
	}

	void Model::suggested_warnings()
	{
		auto& draft = preferences.warnings;
		if (!draft || preferences.committing) return;
		for (auto& row : draft->rows)
			if (!row.group) row.enabled = true;
		edit_warning({});
	}

	void Model::clear_warnings()
	{
		auto& draft = preferences.warnings;
		if (!draft || preferences.committing) return;
		for (auto& row : draft->rows) row.enabled = false;
		edit_warning({});
	}

	void Model::save_warnings()
	{
		auto& draft = preferences.warnings;
		if (!draft || preferences.committing) return;
		auto next = files.settings;
		next.warnings.clear();
		for (auto& row : draft->rows)
			if (row.enabled) next.warnings.emplace(row.family, row.limit);
		commit_preferences(std::move(next), {PreferenceWrite::settings});
	}
} // namespace retinue::poe2::companion
