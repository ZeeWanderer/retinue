module;
#include <charconv>
#include <cmath>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;

	std::string amount(double v)
	{
		return std::format("{:.6g}", v);
	}
	std::string amount(std::optional<double> v)
	{
		return v ? amount(*v) : "";
	}
	bool parse_number(std::string_view value, std::optional<double>& out)
	{
		if (value.empty())
		{
			out.reset();
			return true;
		}
		double n{};
		auto end = value.data() + value.size();
		auto parsed = std::from_chars(value.data(), end, n);
		if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(n)) return false;
		out = n;
		return true;
	}

	unsigned TradingWindow::choice_count() const
	{
		auto& page = trade_view.catalog;
		return page ? unsigned(page->choices.size()) + page->next.has_value() : 0;
	}

	bool TradingWindow::eligible(unsigned index) const
	{
		if (index >= choice_count()) return false;
		auto& choices = trade_view.catalog->choices;
		return index == choices.size() || !trade_view.opposite_currency(choices[index].id);
	}

	std::optional<unsigned> TradingWindow::current_suggestion() const
	{
		if (!finding()) return {};
		if (eligible(suggestion)) return suggestion;
		for (unsigned i = 0; i < choice_count(); ++i)
			if (eligible(i)) return i;
		return {};
	}

	void TradingWindow::reveal_suggestion() const
	{
		if (auto index = current_suggestion())
		{
			auto& scroll = trade_view.picker == Picker::base ? menu : rows;
			scroll.scrollTo(choice_key(trade_view.catalog->revision, *index));
		}
	}

	void TradingWindow::focus_market(unsigned key) const
	{
		finder_focus.set(key);
		rows.scrollTo(key);
	}

	void TradingWindow::reset_finder()
	{
		fields.erase(query);
		finder_editor = {};
		finder_focus.set(0);
		suggestion = 0;
		pending_rows = 0;
		filter_at = {};
	}

	void TradingWindow::reset_fields()
	{
		reset_finder();
		fields.clear();
		invalid = false;
		errors.clear();
		detail.reset();
		comparison.set({});
	}

	void TradingWindow::suspend() const
	{
		comparison.set({});
		rows.release();
		results.release();
		menu.release();
		menu.set(menu());
		rows.set(rows());
		results.set(results());
	}

	void TradingWindow::retire()
	{
		trade_view.close();
		reset_fields();
		menu.set(0);
		rows.set(0);
		results.set(0);
		panel = Panel::hidden;
	}

	void Model::reset_fields()
	{
		front().reset_fields();
		++generation;
	}

	void Model::suspend() const
	{
		primary.suspend();
		market.suspend();
		settings_scroll.release();
		library_scroll.release();
		report_scroll.release();
		inbox_scroll.release();
	}

	bool Model::settings_visible() const
	{
		return std::ranges::contains(windows_, Panel::settings);
	}

	void Model::raise(Panel panel)
	{
		if (top() == panel) return;
		suspend();
		std::erase(windows_, panel);
		windows_.push_back(panel);
		if (panel == Panel::market) foreground = Pane::market;
		else if (panel == primary.panel) foreground = Pane::primary;
		status.clear();
	}

	void Model::activate(Panel panel)
	{
		// Raising a peer must preserve the action stamped on the initial pointer hit.
		if (std::ranges::contains(windows_, panel)) raise(panel);
	}

	void Model::retire(Pane pane)
	{
		auto& window = pane_state(pane);
		if (window.panel == Panel::hidden) return;
		std::erase(windows_, window.panel);
		window.retire();
		if (pane == Pane::primary)
		{
			copying = false;
			inspection.reset();
			preset.reset();
			utility_focus.set(0);
			if (pending_notes) pending_notes->attached = false;
			editing.reset();
			content = {};
			active = confirm = 0;
		}
		if (foreground == pane) foreground = pane == Pane::primary ? Pane::market : Pane::primary;
		if (library_visible() && library_owner_ == pane)
		{
			if (editor.confirm == Confirmation::replace) editor.confirm = Confirmation::none;
			library_owner_ = foreground;
			// Do not save an unrelated replacement item into an open draft.
			if (!editor.entry && (market_page == MarketPage::edit || editor.assigning)) library_page(MarketPage::saved);
		}
	}

	void Model::close_window()
	{
		if (is_recap(top())) return close_recap(top());
		if (top() == Panel::library) return dismiss_library();
		if (top() == Panel::settings) return toggle_settings();
		if (top() == Panel::hidden) return;
		retire(foreground);
		if (windows_.empty() && !selected && !offers.empty()) direction(offers.front().outgoing());
		status.clear();
		++generation;
	}

	void Model::show(Panel next)
	{
		if (item_menu()) dismiss_layer();
		wheel.reset();
		feedback.reset();
		status.clear();
		if (next == Panel::settings)
		{
			if (settings_visible()) return activate(next);
			raise(next);
			return settings_screen(SettingsPage::main);
		}
		if (next == Panel::library) return library_page(MarketPage::saved);
		if (next == Panel::hidden || next == Panel::market) dismiss_library();
		if (next == Panel::hidden)
		{
			suspend();
			afk.dismiss();
			mount_recap(Panel::hidden);
			if (!selected && !offers.empty()) direction(offers.front().outgoing());
			if (settings_visible()) toggle_settings();
			retire(Pane::primary);
			retire(Pane::market);
			marker.reset();
			foreground = Pane::primary;
		}
		else
		{
			auto pane = next == Panel::market ? Pane::market : Pane::primary;
			retire(pane);
			pane_state(pane).panel = next;
			raise(next);
		}
		++generation;
	}

	void Model::open(Panel next)
	{
		// Utility links and shortcuts can target a window already behind Settings.
		if (next == primary.panel && (next == Panel::stash || next == Panel::commands || next == Panel::notebook))
			return activate(next);
		if (next == Panel::market && (!files.market.entries.empty() || !files.market.folders.empty()))
			next = Panel::library;
		show(next);
		if (next == Panel::notebook) reload_notes = !files.notes_path.empty();
		if (next == Panel::market)
		{
			auto& trade_view = front().trade_view;
			trade_view.draft = files.settings.fresh_search(Panel::market);
			trade_view.draft.league = files.settings.league;
			front().focus_market(query);
		}
	}

	void Model::clear()
	{
		open(Panel::hidden);
		restart.reset();
		restarting = false;
		clear_offers(sequence);
		clear_history();
		log_state = LogState::inactive;
		conflicts.clear();
		area_name.clear();
		player_name.clear();
		sounds = {};
		sound_unavailable = false;
		combat = offers_suppressed = false;
		stash_open = false;
		tile.reset();
		interests = {};
		afk = {};
		area_key.reset();
		// Reset character-specific triggers, not profile-wide dismissals awaiting persistence.
		auto dismissed_tips = tutorial.dismissed;
		tutorial = {};
		tutorial.dismissed = dismissed_tips;
		copy.clear();
		browse.clear();
	}

	bool Model::accepts_shortcut(Shortcut key) const
	{
		if (preferences.listening) return false;
		if (key == Shortcut::close) return wheel || top() != Panel::hidden;
		if (wheel) return key == wheel->shortcut;
		if (key == Shortcut::hud) return true;
		if (key <= Shortcut::market) return !editing && !preset && !preferences.reply_row && !copying && !item_menu();
		if (top() != Panel::hidden || copying) return false;
		if (key <= Shortcut::commands) return wheel_enabled(key);
		if (key >= Shortcut::preset)
		{
			auto i = unsigned(key) - unsigned(Shortcut::preset);
			return i < files.settings.presets.size() && files.settings.presets[i].key;
		}
		if (!show_offers() || folded || !selected || *selected >= offers.size()) return false;
		auto& row = offers[*selected];
		switch (key)
		{
		case Shortcut::trade_switch:
		case Shortcut::previous:
		case Shortcut::next:
			return std::ranges::any_of(offers,
				[&](auto& other)
				{
					return other.id != row.id &&
					       (other.outgoing() != row.outgoing()) == (key == Shortcut::trade_switch);
				});
		case Shortcut::locate: return stash_open && !row.outgoing() && !row.offer.tab.empty();
		case Shortcut::wait:
		case Shortcut::gone: return !row.outgoing();
		case Shortcut::visit: return row.outgoing();
		default: return true;
		}
	}

	void Model::bindings(std::vector<session::WindowBinding>& out) const
	{
		out.clear();
		auto add = [&](Shortcut key, session::Chord chord)
		{
			if (accepts_shortcut(key)) out.push_back({unsigned(key), chord});
		};
		auto& s = files.settings;
		for (unsigned i = 0; i < s.keys.size(); ++i) add(Shortcut(i), s.keys[i]);
		for (unsigned i = 0; i < s.presets.size(); ++i)
			add(Shortcut(unsigned(Shortcut::preset) + i), {0xffbd + s.presets[i].key});
		add(Shortcut::close, {0xff1b});
		add(Shortcut::hud, {0xffc6});
	}

	void Model::shortcut(Shortcut key)
	{
		if (wheel)
		{
			if (key == Shortcut::close) cancel_wheel();
			return;
		}
		if (preferences.listening)
		{
			if (key == Shortcut::close)
			{
				preferences.listening.reset();
				status.clear();
			}
			return;
		}
		if (key >= Shortcut::preset) return copy_preset(unsigned(key) - unsigned(Shortcut::preset));
		if (key == Shortcut::close)
		{
			if (item_menu()) return dismiss_layer();
			if (is_recap(top())) return close_window();
			if (top() == Panel::library) return back_to_library();
			if (top() == Panel::settings)
			{
				if (preferences.choosing_default) return pick_default(*preferences.choosing_default);
				if (preferences.reply_row) return save_reply(ReplyChange::cancel);
				if (settings_page == SettingsPage::replies || settings_page == SettingsPage::window)
					return settings_screen(SettingsPage::offers);
				if (!preferences.family.empty()) return edit_warning({});
				if (settings_page != SettingsPage::main) return settings_screen(SettingsPage::main);
				return toggle_settings();
			}
			if (preset && (top() == Panel::commands || top() == Panel::stash)) return cancel_preset();
			if (top() == Panel::inspect && inspection) return cancel_inspection();
			if (top() == Panel::market && front().trade_view.picker != Picker::none) return back();
			if (front().trade_view.picker != Picker::none || front().detail)
			{
				front().trade_view.pick(Picker::none);
				if (front().panel == Panel::market) reset_fields();
				else front().detail.reset();
			}
			else if (editing)
			{
				back_note();
			}
			else close_window();
			return;
		}
		if (files.settings.tips && key == Shortcut::market) dismiss_tip(Tip::market);
		auto toggle = [&](Panel next)
		{
			if (top() == next) close_window();
			else open(next);
		};
		switch (key)
		{
		case Shortcut::evaluate:
		case Shortcut::inspect:
			if (editing || preset) return;
			open(key == Shortcut::evaluate ? Panel::evaluate : Panel::inspect);
			++copy_request;
			copying = true;
			break;
		case Shortcut::market: show_market(); break;
		case Shortcut::notes: toggle(Panel::notebook); break;
		case Shortcut::commands: toggle(Panel::commands); break;
		case Shortcut::stash: toggle(Panel::stash); break;
		case Shortcut::trade_switch:
			if (std::ranges::any_of(offers, [&](auto& e) { return outgoing_tab != e.outgoing(); }))
				direction(!outgoing_tab);
			break;
		case Shortcut::hud: toggle_settings(); break;
		default: reply(key); break;
		}
	}

	void Model::cancel_copy()
	{
		// Losing focus cancels the outstanding item, not whichever peer is on top.
		if (!primary.item()) return;
		bool replacing_front = top() == primary.panel;
		retire(Pane::primary);
		if (replacing_front) ++generation;
	}

	void Model::clipboard_failed(Time now)
	{
		status.clear();
		feedback.emplace("Could not copy to clipboard", now + 2s);
	}

	void Model::item_missed(std::string message, Time now)
	{
		cancel_copy();
		feedback.emplace(std::move(message), now + 2s);
	}

	void Model::copied(std::string text, Time now, std::string error)
	{
		if (!std::exchange(copying, false) || !primary.item()) return;
		if (!error.empty()) return item_missed(std::move(error), now);
		if (text.empty()) return item_missed("Hover an item and press the shortcut again", now);
		if (text.size() > 32768 || text.contains('\0') || !text.contains("Rarity:"))
			return item_missed("Item text not recognized. Check the game language", now);
		primary.trade_view.inspect(std::move(text), primary.panel == Panel::evaluate, files.settings);
	}

	void Model::item_response(Time now)
	{
		auto& t = primary.trade_view;
		if (!primary.item() || copying || t.busy(Interest::item)) return;
		if (!t.item)
		{
			if (t.message == "invalid_item") item_missed("Item text not recognized. Check the game language", now);
			return;
		}
		if (files.settings.tips)
		{
			bool evaluate = primary.panel == Panel::evaluate;
			if (evaluate) tutorial.waystone = t.item->category == "map.waystone";
			dismiss_tip(evaluate ? Tip::inventory : Tip::waystone);
			dismiss_tip(evaluate ? Tip::price : Tip::dps);
		}
	}

	std::string Model::text(unsigned key) const
	{
		auto& store = editors(key);
		auto it = store.find(key);
		return it == store.end() ? "" : it->second();
	}

	bool Model::edited(unsigned key, Time now)
	{
		if (preset && preset->confirm_remove && (key == command_name || key == command))
		{
			preset->confirm_remove = false;
			return true;
		}
		if (preferences.confirm_remove && key == reply_text)
		{
			preferences.confirm_remove = false;
			return true;
		}
		if (editing && confirm)
		{
			confirm = 0;
			status.clear();
			return true;
		}
		auto& t = front().trade_view;
		if (key == query && front().panel == Panel::market && !t.exchange &&
			(t.picker == Picker::none || t.picker == Picker::base))
		{
			status.clear();
			if (text(query).empty())
			{
				t.pick(Picker::none);
				front().filter_at = {};
				front().pending_rows = 0;
				t.draft.name.clear();
				t.draft.base.clear();
				t.changed();
				return true;
			}
			t.picker = Picker::base;
		}
		if (key == query && t.picker != Picker::none)
		{
			front().suggestion = 0;
			(t.picker == Picker::base ? front().menu : front().rows).jump(0, 0);
			front().filter_at = now + 150ms;
			if (t.catalog) front().pending_rows = std::max(1u, unsigned(t.catalog->choices.size()));
			t.cancel_catalog();
			return true;
		}
		if (!((key >= price_min && key <= level_max) || key >= mod_min)) return false;
		static_assert(price_min % 2 == 0 && level_min % 2 == 0);
		auto lower = key & ~1u;
		trade::Bounds* limits = nullptr;
		if (lower == price_min) limits = t.exchange ? &t.draft.stock : &t.draft.price;
		else if (lower == level_min) limits = &t.draft.level;
		else if (lower >= market_min)
		{
			if (t.active_group >= t.draft.groups.size()) return false;
			auto& g = t.draft.groups[t.active_group];
			if (lower == count_min && (g.mode == "count" || g.mode == "mercenary")) limits = &g.count;
			else if ((lower - market_min) / 2 < g.filters.size()) limits = &g.filters[(lower - market_min) / 2].bounds;
		}
		else if (t.item && (lower - mod_min) / 2 < t.item->modifiers.size())
		{
			auto n = (lower - mod_min) / 2;
			auto& id = t.filter_id(t.item->modifiers[n]);
			if (auto* f = t.filter(id); !f || f->disabled) t.select(n);
			if (auto* f = t.filter(id)) limits = &f->bounds;
		}
		if (!limits) return false;
		trade::Bounds parsed;
		bool valid = parse_number(text(lower), parsed.min) && parse_number(text(lower + 1), parsed.max) &&
		             (!parsed.min || !parsed.max || *parsed.min <= *parsed.max);
		if (valid && lower == price_min && t.exchange)
		{
			auto stock = [](std::optional<double> n)
			{
				return !n || (*n >= 1 && *n <= 1e9 && std::trunc(*n) == *n);
			};
			valid = stock(parsed.min) && stock(parsed.max);
		}
		if (valid && lower == count_min)
		{
			auto& g = t.draft.groups[t.active_group];
			auto enabled = std::ranges::count_if(g.filters, [](auto& f) { return !f.disabled; });
			auto count = [&](std::optional<double> n)
			{
				return !n || (*n >= 0 && *n <= (enabled ? enabled : g.filters.size()) && std::trunc(*n) == *n);
			};
			if (g.mode == "count") valid = (parsed.min || parsed.max) && count(parsed.min) && count(parsed.max);
			else
				valid =
					!parsed.max &&
					(!parsed.min || (*parsed.min >= 1 && *parsed.min <= 1e9 && std::trunc(*parsed.min) == *parsed.min));
		}
		if (valid)
		{
			*limits = parsed;
			front().errors.erase(lower);
		}
		else front().errors.insert(lower);
		front().invalid = !front().errors.empty();
		t.changed();
		return true;
	}

	void Model::write(Document target)
	{
		save = target;
	}

	void Model::open_trade_site(std::string_view url, std::optional<LiveSearch> live)
	{
		auto dest = trade_site(url, files.settings.language, bool(live));
		if (!dest)
		{
			status = "No trade link";
			return;
		}
		if (live) interests.remember(std::move(dest->key), std::move(*live));
		browse = std::move(dest->url);
	}

	void Model::transfer_ready(TradingWindow& source)
	{
		auto& t = source.trade_view;
		if (auto live = std::exchange(t.live_result, {})) open_trade_site(live->url, std::move(live->search));
		if (auto imported = std::exchange(t.imported, {});
			imported && market_page == MarketPage::links && &source == &library_source())
		{
			imported->league = t.draft.league.empty() ? files.settings.league : t.draft.league;
			show(Panel::market);
			market.trade_view.reset(std::move(*imported));
			return;
		}
		if (!t.clipboard.empty())
		{
			copy = std::exchange(t.clipboard, {});
			status = "Share code copied";
		}
		if (!t.link.empty())
		{
			if (auto dest = trade_site(t.link, files.settings.language, false))
			{
				copy = std::move(dest->url);
				status = "Link copied";
			}
			else status = "No trade link";
			t.link.clear();
		}
	}

	void Model::open_wiki()
	{
		auto& item = front().trade_view.item;
		if (item && item->wiki.starts_with("https://poe2wiki.net/index.php?search=")) browse = item->wiki;
	}

	void Model::open_results()
	{
		if (front().trade_view.results) open_trade_site(front().trade_view.results->url);
	}

	void Model::watch_results()
	{
		auto& t = front().trade_view;
		if (t.results && !t.exchange)
		{
			auto name = t.draft.name.empty() ? t.draft.base : t.draft.name;
			open_trade_site(t.results->url, LiveSearch{name.empty() ? "Market" : name, {}});
		}
	}

	void Model::show_listing(unsigned index)
	{
		if (front().panel != Panel::market || front().evaluation() || !front().trade_view.results ||
			index >= front().trade_view.results->listings.size())
			return;
		front().comparison.set({});
		front().detail = index;
		front().rows.jump(0, 0);
	}

	void Model::add_listing_stats(unsigned index)
	{
		if (front().panel != Panel::market || front().evaluation() || front().invalid || !front().trade_view.results)
			return;
		front().trade_view.add_listing_stats(index);
		if (!front().trade_view.results) reset_fields();
	}

	void Model::copy_price(unsigned index, unsigned offer)
	{
		auto& list = front().trade_view.results;
		if (!list || index >= list->listings.size() || offer >= list->listings[index].offers.size()) return;
		auto& row = list->listings[index].offers[offer];
		auto valid = [](double v)
		{
			return v >= 1 && v <= 1e12 && v == std::trunc(v);
		};
		if (!valid(row.amount) || !valid(row.lot)) return;
		auto pay = std::uint64_t(row.amount), receive = std::uint64_t(row.lot);
		auto unit = std::gcd(pay, receive);
		copy = std::format("~price {}/{} {}", pay / unit, receive / unit, row.pay);
	}

	void Model::copy_whisper(unsigned index)
	{
		auto& t = front().trade_view;
		if (!t.results || index >= t.results->listings.size()) return;
		auto& row = t.results->listings[index];
		if (!t.exchange) copy = row.whisper;
		else if (index < t.book.sellers.size()) copy = t.book.whisper(row, index);
	}

	void Model::fold_seller(unsigned index)
	{
		auto& t = front().trade_view;
		if (!t.results || index >= t.book.sellers.size() || t.item) return;
		auto& seller = t.book.sellers[index];
		seller.collapsed = !seller.collapsed;
		t.book.arrange(*t.results, t.draft, false);
	}

	void Model::adjust_lots(unsigned index, unsigned offer, LotChange change)
	{
		auto& t = front().trade_view;
		if (!t.results || index >= t.book.sellers.size() || offer >= t.book.sellers[index].lots.size()) return;
		auto& row = t.results->listings[index].offers[offer];
		auto& lots = t.book.sellers[index].lots[offer];
		auto max = static_cast<unsigned>(row.stock / row.lot);
		switch (change)
		{
		case LotChange::minimum: lots = 1; break;
		case LotChange::less:
			if (lots > 1) --lots;
			break;
		case LotChange::more:
			if (lots < max) ++lots;
			break;
		case LotChange::maximum: lots = max; break;
		}
	}

	void Model::recap_page(RecapPage next)
	{
		preferences.recap = next;
		preferences.confirm_restart.reset();
		settings_scroll.jump(0, 0);
	}

	void Model::restart_session(service::Cursor observed, bool confirm)
	{
		if (restarting || !settings_visible() || settings_page != SettingsPage::session) return;
		if (!confirm)
		{
			preferences.confirm_restart = observed;
		}
		else if (preferences.confirm_restart == observed)
		{
			restart = std::exchange(preferences.confirm_restart, {});
			restarting = true;
		}
	}

	void Model::restart_result(bool accepted)
	{
		if (!restarting) return;
		restarting = false;
		if (accepted) ledger = {};
		else if (settings_visible() && settings_page == SettingsPage::session)
			status = "Session restart was not confirmed";
	}

	void Model::toggle_settings()
	{
		if (item_menu()) dismiss_layer();
		if (!settings_visible()) return show(Panel::settings);
		std::erase(windows_, Panel::settings);
		settings_screen(SettingsPage::main);
	}

	void Model::dismiss_layer()
	{
		if (item_menu())
		{
			front().trade_view.pick(Picker::none);
			++generation;
		}
	}

	void Model::settings_screen(SettingsPage page)
	{
		preferences = {};
		if (page != SettingsPage::offers) history = false;
		if (page == SettingsPage::shortcuts) preferences.keys = files.settings.keys;
		if (page == SettingsPage::profiles) preferences.profiles = files.settings.profiles;
		if (page == SettingsPage::warnings) preferences.warnings.emplace(files.settings);
		settings_page = page;
		settings_scroll.jump(0, 0);
		status.clear();
		++generation;
	}

	void Model::reset_preference_fields()
	{
		preferences.fields.clear();
		++generation;
	}

	void Model::clear_modifiers()
	{
		if (!front().evaluation() || !front().trade_view.item || front().trade_view.exchange) return;
		for (auto& group : front().trade_view.draft.groups)
			for (auto& stat : group.filters) stat.disabled = true;
		front().trade_view.changed();
		reset_fields();
	}

	void Model::search()
	{
		auto& t = front().trade_view;
		if (t.picker == Picker::base)
		{
			if (!text(query).empty())
			{
				status = "Select an item from the matches";
				return;
			}
			pick(Picker::none);
		}
		if (front().panel == Panel::market && !t.exchange && t.draft.base.empty() && t.draft.copied_item.empty())
		{
			status = "Choose an item first";
			return;
		}
		if (!front().invalid) t.search(Clock::now());
	}

	void Model::refresh()
	{
		if (!front().invalid) front().trade_view.search(Clock::now(), true);
	}
	void Model::sort_by(std::string key)
	{
		front().trade_view.sort(std::move(key), Clock::now());
	}
	void Model::select_modifier(unsigned n)
	{
		front().trade_view.select(n);
	}
	void Model::toggle_estimate()
	{
		front().trade_view.toggle_estimate();
	}
	void Model::apply_suggestions()
	{
		front().trade_view.apply_suggestions();
	}

	void Model::pick(Picker kind)
	{
		front().comparison.set({});
		front().trade_view.pick(kind);
		front().menu.jump(0, 0);
		if (front().panel == Panel::market && !front().evaluation())
		{
			front().reset_finder();
			if (front().finding()) front().finder_focus.set(query);
			++generation;
			front().rows.jump(0, 0);
		}
		else front().detail.reset();
	}

	void Model::choose_row(std::uint64_t revision, unsigned n)
	{
		auto& window = front();
		auto& page = window.trade_view.catalog;
		if (!trade_active() || !page || page->revision != revision || !window.eligible(n)) return;
		if (n == page->choices.size()) return next_choices();
		choose(n);
	}

	void Model::choose(unsigned n)
	{
		auto& t = front().trade_view;
		auto now = Clock::now();
		auto kind = t.picker;
		bool finder = front().finding();
		auto group = t.active_group;
		if (kind == Picker::league && (saving || save))
		{
			status = "Saving";
			return;
		}
		bool reload = t.results && (kind == Picker::currency || kind == Picker::indexed || kind == Picker::status);
		if (reload && budget->retry_at() > now)
		{
			status = "Search on cooldown";
			return;
		}
		t.choose(n);
		if (finder)
		{
			if (t.picker != Picker::none)
			{
				// A currency toggle or a rejected stat keeps the current query and page.
				if (front().eligible(n)) front().suggestion = n;
				front().finder_focus.set(query);
				front().reveal_suggestion();
				return;
			}
			front().reset_finder();
			++generation;
			if (kind == Picker::base) return front().focus_market(price_max);
			if (group != t.active_group)
			{
				// Stat field keys are relative to the visible group.
				auto& window = front();
				window.fields.erase(window.fields.lower_bound(market_min), window.fields.end());
				window.errors.erase(window.errors.lower_bound(market_min), window.errors.end());
				window.invalid = !window.errors.empty();
			}
			if (t.active_group >= t.draft.groups.size()) return front().focus_market(stat_button);
			auto& filters = t.draft.groups[t.active_group].filters;
			if (filters.empty()) return front().focus_market(stat_button);
			auto& added = filters.back();
			auto* info = t.definition(added.id);
			if (added.option.empty() && (!info || info->numeric))
				return front().focus_market(market_min + 2 * unsigned(filters.size() - 1));
			return front().focus_market(stat_button);
		}
		if (t.currency_side()) return;
		if (reload && t.picker == Picker::none) t.search(now);
		if (kind == Picker::league && t.picker == Picker::none)
		{
			auto next = files.settings;
			next.league = t.draft.league;
			store_settings(std::move(next));
		}
		if (front().panel == Panel::market && !front().evaluation())
		{
			reset_fields();
			front().rows.jump(0, 0);
		}
	}

	void Model::back()
	{
		if (top() == Panel::library) return back_to_library();
		auto& t = front().trade_view;
		if (front().panel == Panel::market && !front().evaluation() && t.picker != Picker::none)
		{
			auto kind = t.picker;
			bool adding = t.adding_group;
			pick(Picker::none);
			if (kind == Picker::base) front().focus_market(query);
			if (kind == Picker::stat) front().focus_market(adding ? group_button : stat_button);
			if (kind == Picker::have) front().focus_market(have_button);
			if (kind == Picker::want) front().focus_market(want_button);
			return;
		}
		if (t.picker != Picker::none || front().detail)
		{
			t.pick(Picker::none);
			front().detail.reset();
			if (!front().evaluation())
			{
				reset_fields();
				front().rows.jump(0, 0);
			}
		}
		else if (front().panel == Panel::market) saved_searches();
	}

	void Model::use_profile(ProfileId key)
	{
		auto& t = front().trade_view;
		auto* rule = t.profiles().find(key);
		if (!rule || !t.available(*rule)) return;
		t.preset(key, files.settings);
		reset_fields();
	}

	void Model::toggle_rarity()
	{
		auto& t = front().trade_view;
		if (!t.item || t.item->rarity == "Unique") return;
		t.changed();
		t.draft.rarity = t.draft.rarity == "any" ? "" : "any";
	}

	void Model::toggle_level()
	{
		auto& t = front().trade_view;
		if (!t.item || !t.item->level) return;
		t.changed();
		auto& level = t.draft.level;
		if (level.min || level.max) level = {};
		else level.min = t.item->level;
		reset_fields();
	}

	void Model::toggle_base()
	{
		if (!front().trade_view.item || front().trade_view.item->base_required || front().trade_view.choosing_variant())
			return;
		front().trade_view.changed();
		auto& d = front().trade_view.draft;
		d.omit_base = !d.omit_base;
	}

	void Model::choose_variant(unsigned index)
	{
		if (!front().evaluation() || !front().trade_view.choose_variant(index, Clock::now())) return;
		front().rows.jump(0, 0);
		reset_fields();
	}

	void Model::toggle_condition(unsigned n)
	{
		auto& t = front().trade_view;
		if (!t.item || n >= t.item->conditions.size()) return;
		t.changed();
		auto& key = t.item->conditions[n];
		if (auto other = opposite_condition(key); !other.empty() && std::erase(t.draft.conditions, other)) return;
		if (!std::erase(t.draft.conditions, key)) t.draft.conditions.push_back(key);
	}

	void Model::next_choices()
	{
		auto& t = front().trade_view;
		if (!t.catalog || !t.catalog->next) return;
		t.pick(t.picker, t.needle, *t.catalog->next);
		front().suggestion = 0;
		if (front().finding()) front().finder_focus.set(query);
		if (front().evaluation() || t.picker == Picker::base) front().menu.jump(0, 0);
		else front().rows.jump(0, 0);
	}

	void Model::group_by_seller()
	{
		front().trade_view.changed();
		auto& d = front().trade_view.draft;
		d.ungrouped = !d.ungrouped;
	}

	void Model::new_search()
	{
		begin_market(false);
	}

	void Model::toggle_exchange()
	{
		begin_market(top() == Panel::library || !front().trade_view.exchange);
	}

	void Model::begin_market(bool exchange)
	{
		auto next = exchange ? trade::Draft{} : files.settings.fresh_search(Panel::market);
		auto& league = (top() == Panel::library ? library_source() : front()).trade_view.draft.league;
		next.league = league.empty() ? files.settings.league : league;
		if (exchange)
		{
			next.sort = "price";
			next.status = "online";
			next.have = {"exalted"};
			next.ungrouped = true;
		}
		show(Panel::market);
		front().trade_view.reset(std::move(next));
		front().trade_view.exchange = exchange;
		if (!exchange) front().focus_market(query);
	}

	void Model::swap_currencies()
	{
		auto& t = front().trade_view;
		t.changed();
		if (t.draft.want.size() != t.draft.have.size()) t.draft.ungrouped = t.draft.have.size() <= 1;
		std::swap(t.draft.have, t.draft.want);
	}

	void Model::clear_side()
	{
		front().trade_view.clear_side();
		if (front().trade_view.currency_side()) front().finder_focus.set(query);
	}

	void Model::add_group()
	{
		auto& t = front().trade_view;
		if (t.draft.groups.size() >= 32 || t.stat_count() >= 160) return;
		t.adding_group = true;
		pick(Picker::stat);
	}

	void Model::pick_stat_option(unsigned n)
	{
		front().trade_view.option_row = n;
		pick(Picker::stat_option);
	}

	void Model::select_group(unsigned n)
	{
		auto& t = front().trade_view;
		if (n >= t.draft.groups.size() || n == t.active_group) return;
		t.active_group = n;
		reset_fields();
	}

	void Model::remove_group()
	{
		revise_group({}, false);
	}
	void Model::remove_stat(unsigned row)
	{
		revise_group(row, true);
	}
	void Model::toggle_stat(unsigned row)
	{
		revise_group(row, false);
	}

	void Model::revise_group(std::optional<unsigned> row, bool remove)
	{
		auto& t = front().trade_view;
		auto& groups = t.draft.groups;
		if (t.active_group >= groups.size()) return;
		auto& group = groups[t.active_group];
		if (row)
		{
			if (*row >= group.filters.size()) return;
			if (remove) group.filters.erase(group.filters.begin() + *row);
			else group.filters[*row].disabled = !group.filters[*row].disabled;
		}
		if (!row || group.filters.empty())
		{
			groups.erase(groups.begin() + t.active_group);
			if (t.active_group && t.active_group == groups.size()) --t.active_group;
		}
		else if (group.mode == "count")
		{
			auto count = std::ranges::count_if(group.filters, [](auto& f) { return !f.disabled; });
			double max = count ? count : group.filters.size();
			if (group.count.min && *group.count.min > max) group.count.min = max;
			if (group.count.max && *group.count.max > max) group.count.max = max;
		}
		std::erase_if(t.stat_info, [&](auto& item) { return !t.filter(item.id); });
		t.changed();
		reset_fields();
	}
} // namespace retinue::poe2::companion
