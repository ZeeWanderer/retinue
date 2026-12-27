module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

module retinue.wf.panels;

namespace retinue::wf
{
	using namespace std::chrono_literals;
	namespace
	{
		std::string name_key(std::string_view name)
		{
			std::string result(name);
			for (char& c : result)
				if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
			return result;
		}
	} // namespace

	Ducats::Item const* Ducats::selected() const
	{
		if (!tag_) return nullptr;
		auto found = catalog_.find({name_key(tag_->hover.title), tag_->hover.ducats});
		if (found == catalog_.end() || !found->second) return nullptr;
		return &*found->second;
	}

	void Ducats::update(std::optional<warframe::ui::Hover> const& hover, Time now)
	{
		auto last = std::move(tag_);
		tag_.reset();
		if (hover)
		{
			if (!last || last->hover.title != hover->title || last->hover.ducats != hover->ducats) hovered_ = now;
			tag_ = PriceTag{*hover, {}, false, {}, false};
			if (auto* item = selected())
			{
				tag_->parent = item->badges;
				tag_->listed = !item->slug.empty();
				if (auto it = prices_.find(item->slug); it != prices_.end())
				{
					auto& quote = it->second;
					tag_->platinum = quote.sell;
					tag_->loading = !quote.quoted && now >= quote.retry;
				}
			}
			else if (!inventory_ && !query_.pending() && now - last_inventory_ >= 10s) inventory_ = now;
		}
		if (last != tag_) ++revision_;
	}

	void Ducats::check_match(PanelChecks& checks, bool confirmed) const
	{
		if (!current_catalog_ || !tag_) return;
		auto it = catalog_.find({name_key(tag_->hover.title), tag_->hover.ducats});
		if (it == catalog_.end())
		{
			// Title and price can change on separate game frames. Never infer
			// a missing item from one sample or a replay of the same sample.
			if (confirmed)
				checks.match.observe(Error{Errc::decode, "ducat tooltip absent from inventory"}, checks.revision);
		}
		else if (!it->second)
		{
			checks.match.observe(Error{Errc::decode, "ambiguous ducat tooltip in inventory"}, checks.revision);
		}
		else checks.match.observe({}, checks.revision);
	}

	void Ducats::observe(ScreenSample const& sample, Time now, PanelChecks& checks)
	{
		if (open_ != sample.kiosk.open)
		{
			open_ = sample.kiosk.open;
			current_catalog_ = false;
			warm_.clear();
			if (open_) inventory_ = now;
			else
			{
				inventory_.reset();
				query_.cancel();
				requested_.clear();
			}
		}
		auto const& hover = sample.kiosk.hover;
		bool confirmed = sample.valid_until > observed_until_ && tag_ && hover && tag_->hover.title == hover->title &&
		                 tag_->hover.ducats == hover->ducats;
		observed_until_ = sample.valid_until;
		update(hover, now);
		check_match(checks, confirmed);
	}

	void Ducats::disconnected()
	{
		current_catalog_ = false;
		query_.cancel();
		requested_.clear();
		if (open_) inventory_ = Time{};
	}

	void Ducats::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (query_.pending()) return query_.watch(poll, until);
		if (!open_) return;
		if (inventory_) wake_at(until, *inventory_);
		if (!warm_.empty()) wake_at(until, Time{});
		if (auto* item = selected(); item && !item->slug.empty())
		{
			if (auto it = prices_.find(item->slug); it != prices_.end())
				wake_at(until, std::max({hovered_ + 50ms, it->second.refresh, it->second.retry}));
		}
	}

	void Ducats::tick(Time now, PanelChecks& checks)
	{
		if (query_.pending())
		{
			auto result = query_.take(now);
			if (!result) finish(std::unexpected(result.error()), now, checks);
			else if (*result) receive(**result, now, checks);
			else return;
		}
		if (auto op = next(now))
			if (auto ok = query_.start(std::move(*op), now + 30s); !ok) finish(ok, now, checks);
	}

	std::optional<service::Operation> Ducats::next(Time now)
	{
		if (!open_ || query_.pending() || !requested_.empty()) return {};
		if (inventory_ && now >= *inventory_)
		{
			inventory_.reset();
			return service::ReadKiosk{};
		}
		auto due = [&](std::string const& slug)
		{
			auto it = prices_.find(slug);
			return it != prices_.end() && now >= it->second.refresh && now >= it->second.retry;
		};
		if (auto* item = selected(); item && now >= hovered_ + 50ms && due(item->slug))
		{
			requested_ = item->slug;
			return service::ReadQuote{requested_};
		}
		while (!warm_.empty())
		{
			auto slug = std::move(warm_.front());
			warm_.pop_front();
			if (!due(slug)) continue;
			requested_ = std::move(slug);
			return service::ReadQuote{requested_, true};
		}
		return {};
	}

	Status Ducats::accept(service::Answer const& answer, Time now)
	{
		if (!answer) return std::unexpected(Error{Errc::io, service::describe(answer.error())});
		auto read = [&](service::Sale const& quote)
		{
			return Price{quote.platinum, true, now + std::chrono::milliseconds(quote.valid_for_ms), {}};
		};
		if (!requested_.empty())
		{
			auto* quote = std::get_if<service::Sale>(&*answer);
			auto it = prices_.find(requested_);
			if (!quote || quote->slug != requested_ || !quote->valid_for_ms || it == prices_.end())
				return fail(Errc::decode, "missing or mismatched ducat quote");
			it->second = read(*quote);
			return {};
		}
		auto* items = std::get_if<service::KioskInventory>(&*answer);
		if (!items) return fail(Errc::decode, "unexpected kiosk data");
		decltype(prices_) prices;
		decltype(catalog_) catalog;
		for (auto& item : items->items)
		{
			auto name = name_key(item.name);
			if (name.empty() || !item.ducats) return fail(Errc::decode, "invalid ducat inventory item");
			Item row{item.slug, {}};
			if (auto& p = item.parent) row.badges = Badges{p->owned, p->mastered, p->subsumed};
			if (!row.slug.empty())
			{
				auto price = item.quote ? read(*item.quote) : Price{};
				auto old = prices_.find(row.slug);
				if (old != prices_.end() && (!item.quote || old->second.refresh > price.refresh)) price = old->second;
				prices.insert_or_assign(row.slug, price);
			}
			auto [found, unique] = catalog.try_emplace(Key{std::move(name), item.ducats}, std::move(row));
			if (!unique) found->second.reset();
		}
		prices_ = std::move(prices);
		catalog_ = std::move(catalog);
		warm_.clear();
		if (open_)
		{
			for (auto& [slug, price] : prices_)
				if (price.refresh <= now) warm_.push_back(slug);
			current_catalog_ = true;
		}
		return {};
	}

	void Ducats::finish(Status outcome, Time now, PanelChecks& checks)
	{
		auto& source = requested_.empty() ? checks.inventory : checks.market;
		if (outcome) source.observe({}, checks.revision);
		else source.observe(outcome.error(), checks.revision);
		if (requested_.empty())
		{
			last_inventory_ = now;
			if (outcome) check_match(checks, false);
			if (!outcome && open_) inventory_ = now + 10s;
		}
		else if (!outcome)
		{
			if (auto current = prices_.find(requested_); current != prices_.end()) current->second.retry = now + 10s;
		}
		requested_.clear();
		query_.cancel();
		if (tag_)
		{
			auto hover = tag_->hover;
			update(hover, now);
		}
	}

	void Ducats::receive(service::Answer const& answer, Time now, PanelChecks& checks)
	{
		finish(accept(answer, now), now, checks);
	}
} // namespace retinue::wf
