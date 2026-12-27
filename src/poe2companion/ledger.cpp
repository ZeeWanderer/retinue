module;
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module retinue.poe2.companion.ledger;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;
	namespace
	{
		constexpr std::array codes{"exalted", "chaos", "annul", "divine"};
		constexpr std::array names{"Exalted", "Chaos", "Annulment", "Divine"};

		std::map<std::string, double> parse(std::string_view price)
		{
			std::map<std::string, double> result;
			for (;;)
			{
				auto split = price.find(", ");
				auto part = price.substr(0, split);
				auto first = part.find_first_not_of(' ');
				if (first == part.npos) return {};
				part.remove_prefix(first);
				auto space = part.find(' ');
				auto label = part.find_first_not_of(' ', space);
				if (label == part.npos || result.size() == 8) return {};
				std::string number(part.substr(0, space));
				auto comma = number.find(',');
				if (comma != number.npos)
				{
					if (number.size() - comma == 4 && number.substr(0, comma) != "0") return {};
					number[comma] = '.';
				}
				double n{};
				auto end = number.data() + number.size();
				auto parsed = std::from_chars(number.data(), end, n, std::chars_format::fixed);
				if (parsed.ec != std::errc{} || parsed.ptr != end || !(n > 0 && n <= 1e12)) return {};
				auto currency = part.substr(label, part.find_last_not_of(' ') - label + 1);
				if (currency.size() > 128 ||
					std::ranges::any_of(currency, [](unsigned char c) { return c < 32 || c == 127; }))
					return {};
				result[std::string(currency)] += n;
				if (split == price.npos) return result;
				price.remove_prefix(split + 2);
			}
		}
	} // namespace

	char const* Ledger::unit() const
	{
		return names[unit_];
	}

	void Ledger::invalidate()
	{
		pending_ = false;
		refresh_.reset();
	}

	void Ledger::cycle()
	{
		unit_ = (unit_ + 1) % codes.size();
		rates_.clear();
		invalidate();
		sum();
	}

	void Ledger::record(Offer const& offer)
	{
		++count;
		if (league.empty()) league = offer.league;
		if (league.empty() || league.size() > 256 || offer.league != league) return;
		auto terms = parse(offer.price);
		if (terms.empty()) return;

		// Group by the complete set of units: one missing leg must exclude the
		// whole trade, even after the visible history has evicted its detail.
		std::vector<std::string> labels;
		unsigned missing = 0;
		for (auto& [name, _] : terms)
		{
			labels.push_back(name);
			missing += !labels_.contains(name);
		}
		auto key = std::pair{offer.outgoing.empty(), std::move(labels)};
		if (labels_.size() + missing > 128 || (groups_.size() >= 256 && !groups_.contains(key))) return;
		if (missing)
		{
			labels_.insert(key.second.begin(), key.second.end());
			invalidate();
		}
		auto& group = groups_[std::move(key)];
		++group.count;
		group.amounts.resize(terms.size());
		unsigned i = 0;
		for (auto& [_, quantity] : terms) group.amounts[i++] += quantity;
		sum();
	}

	void Ledger::sum()
	{
		earned = spent = 0;
		valued = 0;
		for (auto& [key, basket] : groups_)
		{
			auto& [sale, labels] = key;
			double total = 0;
			unsigned i = 0;
			for (auto& name : labels)
			{
				auto rate = rates_.find(name);
				if (name != codes[unit_] && rate == rates_.end()) break;
				total += basket.amounts[i++] * (name == codes[unit_] ? 1 : rate->second);
			}
			if (i != labels.size() || !std::isfinite(total)) continue;
			(sale ? earned : spent) += total;
			valued += basket.count;
		}
	}

	std::optional<trade::Request> Ledger::request(Time now)
	{
		if (pending_ || (refresh_ && *refresh_ > now) || labels_.empty() ||
			(labels_.size() == 1 && labels_.contains(codes[unit_])))
			return {};
		trade::Prices prices{league, codes[unit_], {}, true};
		for (auto& name : labels_)
			if (name != prices.quote) prices.instruments.push_back(name);
		pending_ = true;
		refresh_.reset();
		return trade::Request{++revision_, std::move(prices)};
	}

	void Ledger::deliver(trade::Reply result, Time now)
	{
		if (!pending_ || result.revision != revision_) return;
		pending_ = false;
		rates_.clear();
		if (!result.stale && result.status.empty() && (result.league.empty() || result.league == league))
		{
			for (auto& rate : result.rates)
			{
				if (!labels_.contains(rate.id)) continue;
				auto [it, inserted] = rates_.emplace(rate.id, rate.factor);
				if (!inserted && it->second != rate.factor) it->second = 0;
			}
			std::erase_if(rates_, [](auto& entry) { return !(entry.second > 0 && std::isfinite(entry.second)); });
		}
		refresh_ = now + (rates_.empty() ? 60s : 300s);
		sum();
	}

	void Ledger::cancel()
	{
		if (pending_) invalidate();
	}

	bool LedgerPort::advance(Ledger& ledger, Time now, bool active)
	{
		if (!active || !ledger.pending())
		{
			if (channel_.pending()) channel_.cancel();
			if (!active)
			{
				ledger.cancel();
				return false;
			}
		}
		auto failed = [&]
		{
			trade::Reply error;
			error.revision = sent_;
			ledger.deliver(std::move(error), now);
			return true;
		};
		if (auto next = ledger.request(now))
		{
			sent_ = next->revision;
			if (!channel_.start(std::move(*next), now + 45s)) return failed();
			return true;
		}
		if (!channel_.pending()) return false;
		auto answer = channel_.take(now);
		if (answer && !*answer) return false;
		auto* reply = answer && **answer ? std::get_if<trade::Reply>(&***answer) : nullptr;
		if (!reply || reply->revision != sent_) return failed();
		ledger.deliver(std::move(*reply), now);
		return true;
	}

	void LedgerPort::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		channel_.watch(poll, until);
	}
} // namespace retinue::poe2::companion
