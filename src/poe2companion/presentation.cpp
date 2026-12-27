module;
#include <algorithm>
#include <array>
#include <chrono>
#include <expected>
#include <format>
#include <map>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <variant>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;

	double overlay_scale(double width, double height, double preferred)
	{
		return std::min({preferred, width / 586., height / 640.});
	}

	ui::PanelPosition const& Panels::position(Panel panel)
	{
		if (panel == Panel::library) panel = Panel::market;
		auto [entry, fresh] = positions_.try_emplace(panel);
		if (fresh)
		{
			auto& saved = model->files.settings.windows;
			if (auto it = saved.find(panel); it != saved.end()) entry->second.set({it->second[0], it->second[1]});
		}
		return entry->second;
	}

	ui::DragGesture Panels::drag(Panel panel)
	{
		if (panel == Panel::library) panel = Panel::market;
		return position(panel).dragGesture(
			[this, panel](ui::Point origin)
			{
				model.update(
					[&](Model& m)
					{
						m.moved[panel] = {origin.x, origin.y};
						return true;
					});
			});
	}

	ui::Binding<std::string> Panels::field(unsigned key, std::string initial, std::optional<Pane> pane)
	{
		auto& m = model();
		auto& store = pane && *pane != m.foreground ? m.pane_state(*pane).fields : m.editors(key);
		auto it = store.try_emplace(key, std::move(initial)).first;
		return it->second.binding().onChange(
			[this, key, pane, stamp = m.generation](auto const&)
			{
				model.update(
					[&](Model& current)
					{
						return stamp == current.generation && (!pane || *pane == current.foreground) &&
						       current.edited(key, Clock::now());
					});
			});
	}

	void Panels::shortcut(Shortcut key)
	{
		model.update(
			[&](Model& m)
			{
				m.shortcut(key);
				return true;
			});
	}

	void Panels::clear()
	{
		stash_.channel.cancel();
		stash_.requested.clear();
		notices.set({});
		notice_cursor_ = {};
		projection_ = {};
		last_sound_.reset();
		model.update(
			[](Model& m)
			{
				m.clear();
				return true;
			});
		banner.set({});
		recap.set({});
	}

	void Panels::follow(Client& client, compute::Executor& pool, Time now)
	{
		auto& settings = model->files.settings;
		auto changes = client.follow(pool, now, {settings.offers, settings.recap != "off", settings.area_log});
		// Recovery can be an empty read. Publish state edges, not each idle poll.
		if (model->log_state == client.log_state() && (!changes || (!changes->gap && changes->entries.empty()))) return;
		model.update(
			[&](Model& m)
			{
				m.log_state = client.log_state();
				if (changes) m.present(std::move(*changes), now);
				return true;
			});
	}

	void Panels::suspend()
	{
		projection_ = {};
		if (model->copying) action (&Model::cancel_copy)();
		if (capture_keyboard()) shortcut(Shortcut::close);
		if (model->wheel)
			model.update(
				[](Model& m)
				{
					m.cancel_wheel();
					return true;
				});
		model->suspend();
	}

	bool Panels::window_shortcut(session::Key const& key)
	{
		auto& m = model();
		if (m.preferences.listening) return false;
		auto chord = canonical({key.symbol, key.control, key.alt, key.shift});
		if (chord == session::Chord{0xffc6})
		{
			shortcut(Shortcut::hud);
			return true;
		}
		if (m.item_menu()) return false;
		for (auto action : {Shortcut::evaluate, Shortcut::inspect, Shortcut::market})
		{
			if (m.files.settings.keys[unsigned(action)] != chord || !m.accepts_shortcut(action)) continue;
			shortcut(action);
			return true;
		}
		return false;
	}

	bool Panels::editor_key(ui::TextInput const& editor, session::Key const& key)
	{
		using enum session::Key::Code;
		auto& window = model->market;
		if (!key.pressed || editor != window.finder_editor || editor.composing()) return false;
		if (key.code != up && key.code != down && key.code != enter) return false;
		// The previous frame may still own the editor until the raised peer is accepted.
		if (model->top() != Panel::market || !model->trade_active() || window.finder_focus() != query) return true;
		if (key.alt || key.control || key.shift) return key.code == enter;
		if (!window.finding()) return false;
		// Pending and empty lists still own these keys, never the surrounding scroll or Search.
		auto current = window.current_suggestion();
		if (!current) return true;
		if (key.code == enter)
		{
			if (!key.repeat) action(&Model::choose_row, window.trade_view.catalog->revision, *current)();
			return true;
		}
		auto next = session::choice_index(
			key, *current, window.choice_count(), [&](unsigned i) { return window.eligible(i); }, false);
		if (!next) return false;
		model.update(
			[&](Model& m)
			{
				auto& w = m.front();
				bool changed = w.suggestion != *next;
				w.suggestion = *next;
				w.reveal_suggestion();
				return changed;
			});
		return true;
	}

	void Panels::receive(session::Event const& event, ui::Interaction const& state, bool handled)
	{
		if (capture_keyboard())
		{
			if (auto* f = std::get_if<session::KeyboardFocus>(&event); f && !f->active && !f->returned)
				shortcut(Shortcut::close);
			if (auto* k = std::get_if<session::Key>(&event); k && k->pressed && !k->repeat)
			{
				if (k->code == session::Key::Code::escape) return shortcut(Shortcut::close);
				if (k->symbol >= 0xffe1 && k->symbol <= 0xffee) return;
				action(&Model::capture, session::Chord{k->symbol, k->control, k->alt, k->shift})();
			}
			return;
		}
		if (handled) return;
		if (auto* k = std::get_if<session::Key>(&event); k && k->pressed && !k->repeat)
		{
			if (model->trade_active() && model->front().finding() && (k->control || k->alt || k->shift)) return;
			if (k->code == session::Key::Code::escape) return shortcut(Shortcut::close);
			if (k->control && !k->alt && model->top() == Panel::notebook && model->editing &&
				model->content.page != NotePage::read &&
				(k->code == session::Key::Code::enter || k->symbol == 's' || k->symbol == 'S'))
				return action(&Model::update_note, NoteEdit::save)();
			if (k->code == session::Key::Code::enter && k->control && !k->alt && model->preset &&
				model->top() == model->primary.panel)
				return action(&Model::save_preset, false)();
			if (k->code == session::Key::Code::enter && state.focus() &&
				state.focus()->target.handler.role == ui::Role::editor && !model->preferences.committing)
			{
				if (model->top() == Panel::settings && model->preferences.reply_row)
					return action(&Model::save_reply, ReplyChange::save)();
				if ((model->front().panel == Panel::market || model->front().panel == Panel::evaluate) &&
					model->trade_active() && model->front().trade_view.picker == Picker::none)
					action (&Model::search)();
			}
		}
	}

	void Panels::advance(compute::Executor& pool, Time now, poe2::state::Snapshot const* snapshot, bool visible)
	{
		model.update(
			[&](Model& m)
			{
				bool updated = false;
				auto advance_window = [&](TradingWindow& window, TradePort& port)
				{
					auto& t = window.trade_view;
					if (window.filter_at != Time{} && now >= window.filter_at)
					{
						window.filter_at = {};
						auto term = window.fields.find(query);
						t.pick(t.picker, term == window.fields.end() ? std::string{} : term->second());
						window.rows.set(0);
						updated = true;
					}
					auto prior = t.publication;
					auto groups = t.draft.groups.size();
					bool awaiting_choices = t.busy(Interest::catalog);
					t.reconcile_comparison(window.panel == Panel::evaluate && !window.invalid);
					if (!port.advance(t, now)) return;
					if (awaiting_choices && t.catalog && window.finding()) window.reveal_suggestion();
					if (t.draft.groups.size() != groups)
					{
						window.reset_fields();
						if (&window == &m.front()) ++m.generation;
					}
					if (prior != t.publication)
					{
						if (window.panel == Panel::evaluate) m.tutorial.search(now);
						window.detail.reset();
						window.comparison.set({});
						window.results.set(0);
					}
					m.transfer_ready(window);
					updated = true;
				};
				bool reading = m.primary.trade_view.busy(Interest::item);
				advance_window(m.primary, transport_);
				if (reading && !m.primary.trade_view.busy(Interest::item)) m.item_response(now);
				advance_window(m.market, market_transport_);
				if (auto result = saving_.take())
				{
					m.saving = false;
					if (*result)
					{
						m.reconcile_inbox((**result).settings);
						if (m.files.settings.recap != (**result).settings.recap)
							m.afk.configure((**result).settings.recap, now);
						if (!(**result).settings.area_log) m.tile.reset();
						if (m.files.settings.keys != (**result).settings.keys ||
							m.files.settings.presets != (**result).settings.presets)
							m.conflicts.clear();
						m.files = std::move(**result);
						if (m.pending_notes && m.pending_notes->attached)
						{
							if (auto n = m.pending_notes->selected) m.read_note(*n);
							else m.close_note();
						}
					}
					else m.status = result->error().operation;
					m.finish_library(bool(*result));
					m.finish_preferences(bool(*result));
					m.pending_notes.reset();
					updated = true;
				}
				updated |= load_notes(m, pool);
				updated |= load_picture(m, pool);
				updated |= m.observe_inbox(snapshot);
				updated |= stash_.advance(m, now, visible);
				updated |= valuation_.advance(m.ledger, now, m.ledger_visible() && visible);
				if (m.feedback && (!visible || m.feedback->until <= now))
				{
					m.feedback.reset();
					updated = true;
				}
				if (snapshot)
				{
					auto id = snapshot->area ? std::optional(snapshot->area->key) : std::nullopt;
					if (m.area_key && m.area_key != id)
					{
						m.afk.observe(false, m.files.settings.recap, now);
						for (auto& entry : m.offers) entry.offer.here = false;
						updated = true;
					}
					m.area_key = id;
				}
				if (m.afk.until && *m.afk.until <= now)
				{
					m.afk.dismiss();
					updated = true;
				}
				// Focus loss skips HUD projection; expired reports must still release their window.
				if (!visible && m.afk.requested == Panel::hidden && m.mounted_recap() != Panel::hidden)
				{
					m.mount_recap(Panel::hidden);
					updated = true;
				}
				auto before = m.tutorial.active;
				if (m.files.settings.tips)
				{
					m.save_tips();
					m.tutorial.update(now, snapshot, *m.files.settings.tips,
						visible && m.top() == Panel::hidden && !m.show_offers() && !m.wheel && !m.feedback &&
							!m.afk.away && !m.afk.until && notices().empty());
				}
				else
				{
					m.tutorial = {};
					m.seen = {};
				}
				updated |= before != m.tutorial.active;
				if (!m.saving && (m.save || !m.moved.empty()))
				{
					auto target = m.save.value_or(Document::settings);
					m.save.reset();
					compute::Graph graph;
					auto data = m.files;
					if (target == Document::notes) data.notes = std::move(m.pending_notes->entries);
					if (m.pending_settings)
					{
						data.settings = std::move(*m.pending_settings);
						m.pending_settings.reset();
					}
					if (target == Document::settings)
					{
						if (auto& tips = data.settings.tips; tips && m.files.settings.tips)
						{
							// New dismissals behind an earlier edit still have their own queued write.
							for (unsigned i = 0; i < tips->size(); ++i)
								(*tips)[i] |= m.tutorial.dismissed[i] && !m.seen[i];
							if (!std::ranges::contains(*tips, false)) tips.reset();
						}
						for (auto [panel, origin] : m.moved) data.settings.windows[panel] = origin;
						m.moved.clear();
					}
					if (m.pending_library)
					{
						data.market = std::move(*m.pending_library);
						m.pending_library.reset();
					}
					auto done = graph.blocking(
						[data = std::move(data), target](std::stop_token) mutable -> Result<Workspace>
						{
							if (auto ok = data.save(target); !ok) return std::unexpected(ok.error());
							return std::move(data);
						});
					auto start = saving_.start(pool, std::move(graph), done);
					if (!start)
					{
						m.status = start.error().operation;
						m.pending_notes.reset();
						m.finish_library(false);
						m.finish_preferences(false);
					}
					else m.saving = true;
					updated = true;
				}
				if (updated && !m.saving && m.folder && !m.folder->empty() &&
					!std::ranges::contains(m.files.market.folders, *m.folder))
					m.folder.reset();
				return updated;
			});
		auto& primary = model->primary.trade_view;
		auto& market = model->market.trade_view;
		currencies.advance(pool, primary, now);
		market_currencies.advance(pool, market, now);
		quota.set(model->budget->display(now));
	}

	void Panels::watch(session::Poll& poll, std::optional<Time>& until, Time now) const
	{
		auto& m = model();
		auto limit = [&](Time due)
		{
			if (!until || *until > due) until = due;
		};
		for (auto* window : {&m.primary, &m.market})
			if (window->filter_at != Time{}) limit(window->filter_at);
		if (m.primary.panel == Panel::evaluate || m.market.panel == Panel::market)
			if (auto time = m.budget->expiry(now)) limit(*time);
		if (m.afk.until) limit(*m.afk.until);
		if (auto due = projection_.deadline()) limit(*due);
		if (m.tutorial.deadline) limit(*m.tutorial.deadline);
		if (!notices().empty()) limit(notices().back().until);
		if (m.saving) saving_.watch(poll);
		else notebook_.watch(poll);
		if (m.feedback) limit(m.feedback->until);
		image_.watch(poll);
		valuation_.watch(poll, until);
		stash_.channel.watch(poll, until);
		if (m.ledger_visible() && m.ledger.refresh() && *m.ledger.refresh() > now) limit(*m.ledger.refresh());
		transport_.watch(m.primary.trade_view, poll, until, now);
		market_transport_.watch(m.market.trade_view, poll, until, now);
		currencies.watch(poll, until);
		market_currencies.watch(poll, until);
	}

	void Panels::hud(Client& client, Time now, bool visible)
	{
		if (auto result = client.take_restart())
			model.update(
				[&](Model& m)
				{
					m.restart_result(*result);
					return true;
				});
		if (model->restart)
		{
			model.update(
				[&](Model& m)
				{
					auto op = std::exchange(m.restart, {});
					if (client.restart(*op)) return false;
					m.restart_result(false);
					return true;
				});
		}
		auto show = model->settings_visible() && model->settings_page == SettingsPage::session;
		auto* session = client.online() && client.current() ? &*client.current() : nullptr;
		auto* source = show ? session : nullptr;
		if (source && source->cursor != recap->cursor)
			recap.set({source->cursor, source->progress, source->latest ? source->latest->observed_ms : 0});
		else if (!source && recap->cursor.epoch) recap.set({});
		if (!visible)
		{
			projection_ = {};
			banner.set({});
			return;
		}
		std::string diagnostic;
		if (client.visibility().hud) diagnostic = client.online() ? "PoE2   connected" : "PoE2   offline";
		auto wall = std::chrono::system_clock::now().time_since_epoch();
		auto* local = client.observed() ? std::get_if<poe2::state::Snapshot>(&client.observed()->reading) : nullptr;
		auto next = projection_.project(model(), local, session, now,
			std::chrono::duration_cast<std::chrono::milliseconds>(wall).count(), std::move(diagnostic));
		auto report = next.report ? next.report->panel : Panel::hidden;
		if (model->mounted_recap() != report)
			model.update(
				[&](Model& m)
				{
					m.mount_recap(report);
					return true;
				});
		banner.set(std::move(next));
	}
} // namespace retinue::poe2::companion
