module;
#include <algorithm>
#include <chrono>
#include <array>
#include <span>
#include <string_view>
#include <optional>
#include <string>
#include <utility>
#include <variant>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	namespace
	{
		bool same(Offer const& a, Offer const& b)
		{
			auto equal = [](std::string_view x, std::string_view y)
			{
				auto compact = [](std::string_view value)
				{
					std::string out;
					for (char c : value)
						if (c != ' ' && c != '\t') out += c;
					return out;
				};
				return compact(x) == compact(y);
			};
			return a.outgoing.empty() == b.outgoing.empty() && a.player == b.player && a.tab == b.tab &&
			       a.column == b.column && a.row == b.row && equal(a.league, b.league) && equal(a.item, b.item) &&
			       equal(a.price, b.price);
		}
	} // namespace

	void NotificationSounds::enqueue(Cue cue)
	{
		auto end = pending.begin() + size;
		if (std::find(pending.begin(), end, cue) == end) pending[size++] = cue;
	}

	void NotificationSounds::cancel(Cue cue)
	{
		auto end = std::remove(pending.begin(), pending.begin() + size, cue);
		size = unsigned(end - pending.begin());
	}

	std::optional<NotificationSounds::Play> NotificationSounds::take(Settings const& settings)
	{
		auto& w = settings.inbox;
		while (size)
		{
			auto cue = pending.front();
			cancel(cue);
			if (cue == Cue::listing && settings.alerts != "sound") continue;
			auto volume = cue == Cue::request ? w.request_volume : cue == Cue::arrival ? w.arrival_volume : 75u;
			if ((cue == Cue::request && !w.request_sound) || (cue == Cue::arrival && !w.arrival_sound)) continue;
			if (volume) return Play{cue, volume};
		}
		return {};
	}

	bool Model::show_offers() const
	{
		auto& s = files.settings;
		return !wheel && !afk.away && !offers_suppressed && s.offers &&
		       (s.inbox.visibility == "always" || (s.inbox.visibility == "with_offers" && !offers.empty()));
	}

	bool Model::observe_inbox(poe2::state::Snapshot const* snapshot)
	{
		bool hide = !snapshot || snapshot->scene != "in_game" || !snapshot->player || snapshot->player->life == 0 ||
		            std::ranges::any_of(snapshot->panels,
						[](auto& p) { return p.first != "inventory" && p.first != "stash" && p.second == true; });
		auto changed = std::exchange(offers_suppressed, hide) != hide;
		bool stash = false;
		if (!hide)
		{
			auto it = snapshot->panels.find("stash");
			stash = it != snapshot->panels.end() && it->second == true;
		}
		changed |= std::exchange(stash_open, stash) != stash;
		if (!stash)
		{
			marker.reset();
			if (changed)
				for (auto& entry : offers)
					if (entry.search.type && entry.search.type->empty()) entry.search.type.reset();
		}
		if (!snapshot) return changed;
		player_name = snapshot->player ? snapshot->player->name : "";
		area_name = snapshot->area ? snapshot->area->name : "";
		bool fighting = snapshot->area && !snapshot->area->town && !area_name.ends_with("Hideout");
		changed |= std::exchange(combat, fighting) != fighting;
		return changed;
	}

	void Model::reconcile_inbox(Settings const& next)
	{
		if (next.offers != files.settings.offers)
		{
			clear_offers(sequence);
		}
		else if (!next.outgoing && files.settings.outgoing)
		{
			auto keep = selected && !offers[*selected].outgoing() ? std::optional(offers[*selected].id) : std::nullopt;
			std::erase_if(offers, [](auto& entry) { return entry.outgoing(); });
			if (keep) selected = unsigned(std::ranges::find(offers, *keep, &InboxEntry::id) - offers.begin());
			else direction(false);
		}
		if (!next.inbox.request_sound || !next.inbox.request_volume) sounds.cancel(Cue::request);
		if (!next.inbox.arrival_sound || !next.inbox.arrival_volume) sounds.cancel(Cue::arrival);
	}

	void Model::manage_offers()
	{
		open(Panel::settings);
		history = false;
		settings_screen(SettingsPage::offers);
	}

	void Model::offer_tab(unsigned n)
	{
		history = n == 2;
		if (!history) direction(n == 1);
		settings_scroll.jump(0, 0);
	}

	void Model::change_window(WindowEdit action)
	{
		auto next = files.settings;
		auto& w = next.inbox;
		switch (action)
		{
		case WindowEdit::visibility:
			w.visibility = w.visibility == "with_offers" ? "always" :
			               w.visibility == "always"      ? "hidden" :
			                                               "with_offers";
			break;
		case WindowEdit::pin: w.pinned = !w.pinned; break;
		case WindowEdit::compact: w.compact = !w.compact; break;
		case WindowEdit::direction: w.bottom_up = !w.bottom_up; break;
		case WindowEdit::reset: w.position.reset(); break;
		case WindowEdit::taller: w.height = std::min(100u, w.height + 5); break;
		case WindowEdit::shorter: w.height = std::max(30u, w.height - 5); break;
		case WindowEdit::stronger: w.opacity = std::min(100u, w.opacity + 5); break;
		case WindowEdit::fainter: w.opacity = std::max(30u, w.opacity - 5); break;
		case WindowEdit::party: w.party = !w.party; break;
		case WindowEdit::collapse: w.collapse = !w.collapse; break;
		}
		store_settings(std::move(next));
	}

	void Model::change_sound(Cue kind, SoundEdit edit)
	{
		if (kind == Cue::listing) return;
		auto next = files.settings;
		auto& w = next.inbox;
		auto& volume = kind == Cue::request ? w.request_volume : w.arrival_volume;
		auto& enabled = kind == Cue::request ? w.request_sound : w.arrival_sound;
		switch (edit)
		{
		case SoundEdit::preview:
			if (enabled && volume) sounds.enqueue(kind);
			return;
		case SoundEdit::toggle:
			enabled = !(enabled && volume);
			if (!volume) volume = 75;
			break;
		case SoundEdit::softer: volume = std::max(volume, 10u) - 10; break;
		case SoundEdit::louder: volume = std::min(volume + 10, 100u); break;
		}
		store_settings(std::move(next));
	}

	void Model::move_window(std::array<unsigned, 2> pos)
	{
		if (files.settings.inbox.pinned || pos == files.settings.inbox.position) return;
		auto next = files.settings;
		next.inbox.position = pos;
		store_settings(std::move(next));
	}

	void Model::clear_offers(unsigned through)
	{
		// A clear action belongs to the inbox snapshot on which it was pressed.
		auto first = std::ranges::find_if(offers, [&](auto& row) { return row.id > through; });
		if (first == offers.begin() && !offers.empty()) return;
		offers.erase(offers.begin(), first);
		direction(!offers.empty() && offers.front().outgoing());
		if (offers.empty())
		{
			folded = false;
			sounds.cancel(Cue::request);
			sounds.cancel(Cue::arrival);
		}
	}

	std::span<InboxEntry const> Model::session_trades() const
	{
		// Every Done appends one history entry, including trades without a price.
		// Session restart resets the ledger but keeps the bounded offer history.
		return std::span{completed}.last(std::min<std::size_t>(ledger.count, completed.size()));
	}

	void Model::clear_history()
	{
		completed.clear();
		dismissed.clear();
		ledger = {};
		history = false;
	}

	void Model::copy_party(unsigned id)
	{
		auto row = std::ranges::find(completed, id, &InboxEntry::id);
		if (row != completed.end()) copy = row->outgoing() ? "/leave" : "/kick " + row->offer.player;
	}

	void Model::direction(bool outgoing)
	{
		marker.reset();
		outgoing_tab = outgoing;
		selected.reset();
		for (unsigned i = 0; i < offers.size(); ++i)
			if (offers[i].outgoing() == outgoing)
			{
				selected = i;
				break;
			}
		inbox_scroll.jump(0, 0);
	}

	void Model::reply(Shortcut key)
	{
		if ((folded && top() == Panel::hidden) || !selected || *selected >= offers.size()) return;
		auto& row = offers[*selected];
		auto id = row.id;
		switch (key)
		{
		case Shortcut::previous:
		case Shortcut::next:
		{
			marker.reset();
			auto step = key == Shortcut::next ? 1 : offers.size() - 1;
			auto i = *selected;
			do i = (i + step) % offers.size();
			while (offers[i].outgoing() != row.outgoing());
			selected = i;
			break;
		}
		case Shortcut::discard: respond(OfferAction::dismiss, id); break;
		case Shortcut::invite: respond(OfferAction::invite, id); break;
		case Shortcut::visit: respond(OfferAction::visit, id); break;
		case Shortcut::request: respond(OfferAction::request, id); break;
		case Shortcut::locate: respond(OfferAction::locate, id); break;
		case Shortcut::finish: respond(OfferAction::done, id); break;
		case Shortcut::wait: respond(OfferAction::wait, id); break;
		case Shortcut::gone: respond(OfferAction::sold, id); break;
		default: break;
		}
	}

	void Model::respond(OfferAction action, unsigned id)
	{
		// The displayed index may already belong to a different whisper.
		auto it = std::ranges::find(offers, id, &InboxEntry::id);
		if (it == offers.end() || it->outgoing() != outgoing_tab) return;
		bool removing = action == OfferAction::done || action == OfferAction::dismiss;
		unsigned index = unsigned(it - offers.begin());
		if (!removing)
		{
			if (marker && *marker != id) marker.reset();
			selected = index;
		}
		auto& offer = it->offer;
		auto whisper = "@" + offer.player + " ";
		switch (action)
		{
		case OfferAction::locate:
		case OfferAction::quad:
		case OfferAction::folder:
		case OfferAction::copy_item:
		case OfferAction::copy_type: return stash_action(action, *it);
		case OfferAction::invite: copy = "/invite " + offer.player; break;
		case OfferAction::visit:
			if (outgoing_tab) copy = "/hideout " + offer.player;
			break;
		case OfferAction::request: copy = "/tradewith " + offer.player; break;
		case OfferAction::whisper: copy = whisper; break;
		case OfferAction::who: copy = "/whois " + offer.player; break;
		case OfferAction::resend:
			if (outgoing_tab) copy = whisper + offer.outgoing;
			break;
		case OfferAction::ignore:
			if (outgoing_tab) copy = "/ignore " + offer.player;
			break;
		case OfferAction::wait: return send_reply(id, ReplyGroup::quick, 0);
		case OfferAction::interested: return send_reply(id, ReplyGroup::quick, 1);
		case OfferAction::sold: return send_reply(id, ReplyGroup::quick, 2);
		case OfferAction::thanks: return send_reply(id, ReplyGroup::quick, 3);
		case OfferAction::manage: return manage_offers();
		case OfferAction::done:
		case OfferAction::dismiss:
		{
			if (action == OfferAction::done)
			{
				ledger.record(offer);
				if (completed.size() >= 128) completed.erase(completed.begin());
				completed.push_back(std::move(*it));
				if (files.settings.inbox.party) copy_party(id);
			}
			else
			{
				if (dismissed.size() >= 32) dismissed.erase(dismissed.begin());
				dismissed.push_back(std::move(*it));
			}
			if (marker == id) marker.reset();
			auto next = offers.erase(it);
			if (selected && *selected != index)
			{
				if (index < *selected) --*selected;
				break;
			}
			// Follow arrival order within this direction, wrapping only at the end.
			next = std::find_if(next, offers.end(), [&](auto& entry) { return entry.outgoing() == outgoing_tab; });
			if (next != offers.end()) selected = unsigned(next - offers.begin());
			else
			{
				direction(outgoing_tab);
				if (!selected && !offers.empty()) direction(!outgoing_tab);
			}
			break;
		}
		case OfferAction::focus: break;
		}
	}

	void Model::present(Changes updates, Time now)
	{
		if (updates.gap || updates.missing)
		{
			afk = {};
			tile.reset();
			for (auto& entry : offers) entry.offer.here = false;
		}
		for (auto& entry : updates.entries)
		{
			if (auto* offer = std::get_if<Offer>(&entry))
			{
				if (!files.settings.outgoing && !offer->outgoing.empty()) continue;
				auto duplicate = [&](InboxEntry const& old)
				{
					return same(old.offer, *offer);
				};
				auto prior = std::ranges::find_if(offers, duplicate);
				if (prior != offers.end())
				{
					if (!prior->outgoing() && now - prior->received <= std::chrono::seconds(5)) continue;
					prior->received = now;
					if (!prior->outgoing()) sounds.enqueue(Cue::request);
					continue;
				}
				auto dismissed_row = std::ranges::find_if(dismissed, duplicate);
				if (dismissed_row != dismissed.end())
				{
					if (!dismissed_row->outgoing() && now - dismissed_row->received <= std::chrono::seconds(5))
						continue;
					dismissed.erase(dismissed_row);
				}
				if (offers.size() >= 64)
				{
					if (marker == offers.front().id) marker.reset();
					offers.erase(offers.begin());
					if (selected == 0) selected.reset();
					else if (selected) --*selected;
				}
				if (offer->outgoing.empty()) sounds.enqueue(Cue::request);
				auto prior_player =
					std::ranges::find_if(offers, [&](auto& e) { return e.offer.player == offer->player; });
				std::optional<Time> arrived;
				if (prior_player != offers.end())
				{
					offer->here |= prior_player->offer.here;
					arrived = prior_player->arrived;
				}
				offers.push_back({std::move(*offer), ++sequence, now, arrived});
				auto& added = offers.back();
				if (!added.outgoing())
				{
					added.search = StashQuery::parse(added.offer.item);
					if (!added.offer.tab.empty())
					{
						for (auto& old : offers)
							if (old.offer.tab == added.offer.tab)
							{
								added.grid = old.grid;
								break;
							}
						if (added.fits(24) && !added.fits(12))
							for (auto& old : offers)
								if (old.offer.tab == added.offer.tab) old.grid.quad = true;
					}
				}
				if (!selected) direction(offers.back().outgoing());
			}
			else if (auto* presence = std::get_if<Presence>(&entry))
			{
				for (auto& current : offers)
					if (current.offer.player == presence->player)
					{
						if (presence->here && !current.offer.here &&
							(!current.arrived || now - *current.arrived > std::chrono::seconds(5)))
						{
							if (!current.outgoing()) sounds.enqueue(Cue::arrival);
							current.arrived = now;
						}
						current.offer.here = presence->here;
					}
			}
			else if (auto* location = std::get_if<Tile>(&entry))
			{
				if (files.settings.area_log && location->hash) tile = std::move(*location);
				else tile.reset();
			}
			else if (auto* active = std::get_if<bool>(&entry)) afk.observe(*active, files.settings.recap, now);
		}
	}
} // namespace retinue::poe2::companion
