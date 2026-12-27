module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;
	namespace
	{
		using Snapshot = poe2::state::Snapshot;

		bool current_receipt(Snapshot const& local, service::ExileSession const* session, std::uint64_t ms)
		{
			if (!session || !session->progress || !session->latest) return false;
			auto& last = *session->latest;
			if (ms < last.observed_ms || ms - last.observed_ms >= 60000) return false;
			auto* accepted = std::get_if<Snapshot>(&last.reading);
			if (!accepted || accepted->scene != "in_game" || !accepted->player) return false;
			auto identity = [](Snapshot const& s)
			{
				return s.social && s.social->local ? &*s.social->local : nullptr;
			};
			auto a = identity(local), b = identity(*accepted);
			return local.player->name == accepted->player->name && local.player->level == accepted->player->level &&
			       ((!a && !b) || (a && b && *a == *b));
		}

		std::string pace(service::ExileProgress const& p)
		{
			if (!p.xp_per_hour) return "XP/h  ...";
			auto rate = *p.xp_per_hour;
			std::string text;
			if (rate >= 1000000) text = std::format("{:.2f}M XP/h", rate / 1e6);
			else if (rate >= 10000) text = std::format("{:.1f}k XP/h", rate / 1e3);
			else text = std::format("{} XP/h", rate);
			if (p.eta_seconds)
			{
				auto minutes = (*p.eta_seconds + 59) / 60;
				text += minutes >= 60 ? std::format("   Level in {}h {:02}m", minutes / 60, minutes % 60) :
				                        std::format("   Level in {}m", minutes);
			}
			return text;
		}

		std::string elapsed(std::uint64_t ms)
		{
			return std::format("{}:{:02}:{:02}", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60);
		}

		std::string area_label(Tile const& tile, Snapshot const& local, service::ExileSession const& session)
		{
			auto& current = session.progress->current;
			auto* accepted = std::get_if<Snapshot>(&session.latest->reading);
			if (!tile.hash || !tile.level || !local.area || local.area->key != tile.hash || !accepted ||
				accepted->area != local.area || !current || current->area != local.area)
				return {};
			auto& name = local.area->name;
			std::string_view activity;
			if ((tile.area == "Abyss_Hub" || tile.area == "Abyss_Pinnacle") && !name.contains("Well of Souls"))
				activity = "Well of Souls   ";
			constexpr std::string_view expedition = "ExpeditionLogBook_";
			if (tile.area.starts_with(expedition) && tile.area.size() > expedition.size() &&
				!name.contains("Expedition"))
				activity = "Expedition   ";
			return std::format("{}Lv. {}   /   {}", activity, tile.level, name);
		}
	} // namespace

	void AfkSession::dismiss()
	{
		requested = Panel::hidden;
		until.reset();
	}

	void AfkSession::observe(bool active, std::string_view mode, Time now)
	{
		if (mode == "off")
		{
			*this = {};
			return;
		}
		if (active == away) return;
		away = active;
		if (active)
		{
			until.reset();
			requested = mode == "mini" ? Panel::recap_mini : Panel::recap_full;
		}
		else if (requested == Panel::recap_mini) until = now + 2500ms;
	}

	void AfkSession::configure(std::string_view mode, Time now)
	{
		if (mode == "off")
		{
			*this = {};
			return;
		}
		// A late preference acknowledgement must not revive a dismissed recap.
		if (at(now) == Panel::hidden) return dismiss();
		requested = mode == "mini" ? Panel::recap_mini : Panel::recap_full;
		if (away || requested == Panel::recap_full) until.reset();
		else until = now + 2500ms;
	}

	void Model::swap_recap(Panel owner)
	{
		if (!is_recap(owner) || top() != owner) return;
		auto settings = files.settings;
		settings.recap = owner == Panel::recap_full ? "mini" : "full";
		store_settings(std::move(settings));
	}

	void Model::close_recap(Panel owner)
	{
		if (!is_recap(owner) || top() != owner) return;
		afk.dismiss();
		mount_recap(Panel::hidden);
	}

	Panel Model::mounted_recap() const
	{
		auto it = std::ranges::find_if(windows_, is_recap);
		return it == windows_.end() ? Panel::hidden : *it;
	}

	void Model::mount_recap(Panel next)
	{
		auto current = mounted_recap();
		if (current == next || (next != Panel::hidden && !is_recap(next))) return;
		report_scroll.jump(0, 0);
		if (next == Panel::hidden)
		{
			std::erase(windows_, current);
		}
		else if (current != Panel::hidden)
		{
			std::ranges::replace(windows_, current, next);
		}
		else if (!windows_.empty() && (item_menu() || preferences.listening))
		{
			// A passive arrival cannot complete or cancel an exclusive input operation.
			windows_.insert(windows_.end() - 1, next);
		}
		else windows_.push_back(next);
	}

	void HudProjection::wake(Time when)
	{
		if (!deadline_ || when < *deadline_) deadline_ = when;
	}

	void HudProjection::rotate(Panel kind, Time now, bool areas, bool trades)
	{
		if (std::exchange(rotating_, kind) != kind) turn_.reset();
		if ((page_ == RecapPage::areas && !areas) || (page_ == RecapPage::trades && !trades)) turn_.reset();
		if (!turn_)
		{
			page_ = RecapPage::summary;
			if (areas || trades) turn_ = now + 15s;
		}
		else if (!areas && !trades)
		{
			turn_.reset();
		}
		else if (now >= *turn_)
		{
			if (page_ == RecapPage::summary && areas) page_ = RecapPage::areas;
			else if (page_ != RecapPage::trades && trades) page_ = RecapPage::trades;
			else page_ = RecapPage::summary;
			turn_ = now + 15s;
		}
		if (turn_) wake(*turn_);
	}

	Hud HudProjection::project(Model const& m, Snapshot const* local, service::ExileSession const* session, Time now,
		std::uint64_t wall_ms, std::string diagnostic)
	{
		Hud out;
		deadline_.reset();
		if (!m.wheel) out.line = std::move(diagnostic);
		auto& settings = m.files.settings;
		bool playing = !m.wheel && local && local->scene == "in_game" && local->player && local->player->life != 0;
		if (!playing)
		{
			turn_.reset();
			return out;
		}
		// Upper HUD elements compete with the game's panels. The click-through
		// XP line at the bottom does not. Companion peers stack over both.
		bool clear = std::ranges::none_of(local->panels, [](auto& entry) { return entry.second == true; });
		out.corner = clear && settings.corner;
		auto report = m.afk.at(now);
		bool mini = clear && settings.mini && !is_recap(report);
		bool xp = settings.xp && local->player->level < 100 && local->player->experience;
		bool context =
			settings.area_log && m.tile &&
			(report == Panel::recap_full || (m.settings_visible() && m.settings_page == SettingsPage::session));
		if (m.restarting || !(mini || is_recap(report) || xp || context) || !current_receipt(*local, session, wall_ms))
		{
			turn_.reset();
			return out;
		}

		auto age = wall_ms - session->latest->observed_ms;
		if (context) out.area_context = area_label(*m.tile, *local, *session);
		wake(now + std::chrono::milliseconds(60000 - age));
		auto& p = *session->progress;
		auto& totals = p.session;
		auto xp_delta = local->player->experience ? totals.net_xp : std::nullopt;
		auto gold_delta = local->player->gold ? totals.net_gold : std::nullopt;
		auto running = [&](std::uint64_t ms)
		{
			wake(now + std::chrono::milliseconds(1000 - (ms + age) % 1000));
			return elapsed(ms + age);
		};
		if (!mini && report != Panel::recap_mini) turn_.reset();
		if (xp && xp_delta) out.experience = pace(p);
		if (is_recap(report))
		{
			auto& page = out.report.emplace(Hud::Report{.panel = report, .summary = {}, .areas = {}});
			if (report == Panel::recap_mini)
			{
				rotate(report, now, false, !m.session_trades().empty());
				page.trade_page = page_ == RecapPage::trades;
				if (m.afk.until)
				{
					page.closing = unsigned(std::chrono::ceil<std::chrono::seconds>(*m.afk.until - now).count());
					wake(*m.afk.until - std::chrono::seconds(page.closing - 1));
				}
			}
			if (page.trade_page) return out;
			auto& rows = page.summary;
			rows.emplace_back("Time played", running(totals.elapsed_ms));
			if (p.current && local->area == p.current->area)
			{
				rows.emplace_back("Town", p.current->area.town ? running(p.town_ms) : elapsed(p.town_ms));
				rows.emplace_back("Field", !p.current->area.town ? running(p.field_ms) : elapsed(p.field_ms));
				page.areas.emplace_back(p.current->area.name, running(p.current->totals.elapsed_ms));
			}
			if (xp_delta)
			{
				rows.emplace_back("Net XP", std::format("{:+}", *xp_delta));
				if (p.xp_per_hour) rows.emplace_back("XP / hour", std::to_string(*p.xp_per_hour));
			}
			if (gold_delta) rows.emplace_back("Net gold", std::format("{:+}", *gold_delta));
			rows.emplace_back("Deaths", std::to_string(totals.deaths));
			rows.emplace_back("Areas completed", std::to_string(p.completed));
			auto limit = report == Panel::recap_mini ? 4u : 8u;
			for (auto& visit : p.recent | std::views::take(limit))
				page.areas.emplace_back(visit.area.name, elapsed(visit.totals.elapsed_ms));
			return out;
		}
		if (!mini) return out;
		rotate(Panel::mini, now, !p.recent.empty(), !m.session_trades().empty());
		auto& card = out.mini.emplace(Hud::Mini{.page = page_, .rows = {}});
		auto& rows = card.rows;
		switch (page_)
		{
		case RecapPage::summary:
			rows.emplace_back("Session", running(totals.elapsed_ms));
			rows.emplace_back("Net XP", xp_delta ? std::format("{:+}", *xp_delta) : "-");
			rows.emplace_back("Net gold", gold_delta ? std::format("{:+}", *gold_delta) : "-");
			rows.emplace_back("Deaths", std::to_string(totals.deaths));
			break;
		case RecapPage::areas:
			rows.emplace_back("Recent areas", "Time");
			for (auto& visit : p.recent | std::views::take(4))
				rows.emplace_back(visit.area.name, elapsed(visit.totals.elapsed_ms));
			break;
		case RecapPage::trades:
			rows.emplace_back("Marked done", "Price");
			for (auto& row : m.session_trades() | std::views::reverse | std::views::take(4))
				rows.emplace_back((row.outgoing() ? "Bought: " : "Sold: ") + row.offer.item,
					row.offer.price.empty() ? "-" : row.offer.price);
			break;
		}
		return out;
	}
} // namespace retinue::poe2::companion
