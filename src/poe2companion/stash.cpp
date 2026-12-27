module;
#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <re2/re2.h>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;

	StashQuery StashQuery::parse(std::string raw)
	{
		if (raw.empty() || raw.size() > 512 ||
			std::ranges::any_of(raw, [](unsigned char c) { return c < 32 || c == 127; }))
			return {};
		static const RE2 quantity(R"(^ *[0-9]+(?:[.,][0-9]+)? +(?:[x\x{00D7}] +)?)");
		static const RE2 suffix(R"((?i) *\(T(?:ier )?([0-9]+)\) *$)");
		RE2::Replace(&raw, quantity, "");
		std::string tier;
		if (RE2::PartialMatch(raw, suffix, &tier)) RE2::Replace(&raw, suffix, "");
		raw.erase(0, raw.find_first_not_of(' '));
		if (raw.empty()) return {};
		raw.erase(raw.find_last_not_of(' ') + 1);
		auto item = raw;
		std::erase(item, ',');
		if (item.find_first_not_of(' ') == item.npos) return {};
		if (!tier.empty()) item += " tier:" + tier;
		return {std::move(raw), std::move(item), {}};
	}

	std::optional<ui::Rect> InboxEntry::marker(double width, double height) const
	{
		auto cells = grid.quad ? 24u : 12u;
		if (!fits(cells)) return {};
		// The game uses a half-pixel pitch and limits the stash pane on ultrawide displays.
		double pane = std::round(height * 8 / 13);
		if (pane > width || pane < 13) return {};
		auto pitch = std::floor(2 * pane / 12.5) / 2;
		if (pane / pitch > 12.8) pitch = std::floor(pane / 12);
		auto left = std::round(std::max(0., (width - height * 2.4) / 2)) + (pane - pitch * 12) / 2;
		auto top = std::round(height / (grid.folder ? 6.835 : 9.152));
		auto step = pitch * 12 / cells;
		return ui::Rect{left + step * (offer.column - 1), top + step * (offer.row - 1), step, step};
	}

	bool Model::needs_quad(std::string_view tab) const
	{
		return std::ranges::any_of(
			offers, [&](auto& row) { return row.offer.tab == tab && row.fits(24) && !row.fits(12); });
	}

	InboxEntry const* Model::located() const
	{
		if (!marker || !stash_open || folded || !show_offers() || outgoing_tab || !selected ||
			*selected >= offers.size())
			return nullptr;
		auto& entry = offers[*selected];
		return entry.id == *marker && entry.fits(entry.grid.quad ? 24 : 12) ? &entry : nullptr;
	}

	void Model::stash_action(OfferAction op, InboxEntry& row)
	{
		if (!stash_open || folded || !show_offers() || row.outgoing()) return;
		if (op == OfferAction::copy_item || op == OfferAction::copy_type)
		{
			auto& query = row.search;
			if (query.item.empty() || (op == OfferAction::copy_type && (!query.type || query.type->empty()))) return;
			copy = op == OfferAction::copy_item ? query.item : "\"" + *query.type + "\"";
			feedback.emplace("Copied: " + copy, Clock::now() + 2s);
			return;
		}
		if (!row.fits(24)) return;
		if (op == OfferAction::locate)
		{
			if (marker == row.id) marker.reset();
			else marker = row.id;
		}
		else if (located() == &row)
		{
			auto grid = row.grid;
			if (op == OfferAction::folder) grid.folder = !grid.folder;
			if (op == OfferAction::quad && !needs_quad(row.offer.tab)) grid.quad = !grid.quad;
			for (auto& other : offers)
				if (other.offer.tab == row.offer.tab) other.grid = grid;
		}
	}

	bool Panels::StashRead::advance(Model& m, Time now, bool visible)
	{
		if (!visible || !m.stash_open || !m.show_offers() || m.folded || m.outgoing_tab)
		{
			channel.cancel();
			requested.clear();
			return false;
		}
		if (channel.pending() &&
			std::ranges::none_of(m.offers, [&](auto& row) { return std::ranges::contains(requested, row.id); }))
		{
			channel.cancel();
			requested.clear();
		}
		auto finish = [&](trade::Reply const* result)
		{
			for (auto& row : m.offers)
			{
				if (!std::ranges::contains(requested, row.id)) continue;
				auto& q = row.search;
				q.type.emplace();
				if (!result || result->revision != revision || !result->status.empty()) continue;
				auto match = std::ranges::find(result->choices, q.name, &trade::Choice::id);
				if (match != result->choices.end()) q.type = match->label;
			}
			requested.clear();
		};
		bool changed = false;
		if (channel.pending())
		{
			auto result = channel.take(now);
			if (result && !*result) return false;
			finish(result && **result ? std::get_if<trade::Reply>(&***result) : nullptr);
			changed = true;
		}
		trade::Catalog batch;
		for (auto& entry : m.offers)
		{
			auto& q = entry.search;
			if (q.name.empty() || q.type) continue;
			requested.push_back(entry.id);
			if (!std::ranges::contains(batch.ids, q.name)) batch.ids.push_back(q.name);
		}
		if (requested.empty()) return changed;
		batch.section = "item_bases";
		if (!channel.start(trade::Request{++revision, std::move(batch)}, now + 30s))
		{
			finish(nullptr);
			return true;
		}
		return changed;
	}
} // namespace retinue::poe2::companion
