module;
#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.companion.trade;

namespace retinue::poe2::companion
{

	void ExchangeBook::load(trade::Reply const& reply, trade::Draft const& draft, bool evaluate)
	{
		sellers.clear();
		sellers.reserve(reply.listings.size());
		sortable = evaluate || (draft.have.size() == 1 && draft.want.size() == 1);
		auto desired = draft.stock.min.value_or(1.);
		for (auto& row : reply.listings)
		{
			auto& seller = sellers.emplace_back();
			sortable &= row.offers.size() == 1;
			for (auto& offer : row.offers)
			{
				auto requested = std::ceil(desired / offer.lot);
				auto maximum = std::floor(offer.stock / offer.lot);
				seller.lots.push_back(static_cast<unsigned>(std::min(requested, maximum)));
			}
		}
		arrange(reply, draft, evaluate);
	}

	void ExchangeBook::arrange(trade::Reply const& reply, trade::Draft const& draft, bool evaluate)
	{
		std::vector<unsigned> order(sellers.size());
		std::iota(order.begin(), order.end(), 0);
		if (sortable)
		{
			auto key = [&](unsigned i)
			{
				auto& offer = reply.listings[i].offers.front();
				return draft.sort == "stock" ? offer.stock : offer.amount / offer.lot;
			};
			std::ranges::sort(order,
				[&](unsigned a, unsigned b)
				{
					auto x = key(a), y = key(b);
					if (x == y) return a < b;
					return draft.descending ? x > y : x < y;
				});
		}
		auto lines = std::make_shared<std::vector<ExchangeLine>>();
		for (auto i : order)
		{
			if (!evaluate) lines->push_back({i, 0, true});
			if (!sellers[i].collapsed)
				for (unsigned j = 0; j < sellers[i].lots.size(); ++j) lines->push_back({i, j, false});
		}
		rows = std::move(lines);
	}

	namespace
	{
		// Combine identical localized phrases in provider order, not unlike currencies.
		std::vector<Equivalent> sum(trade::Listing const& row, ExchangeBook::Seller const& seller,
			std::string trade::ExchangeOffer::* key, double trade::ExchangeOffer::* value)
		{
			std::vector<Equivalent> amounts;
			for (unsigned i = 0; i < row.offers.size(); ++i)
			{
				auto& offer = row.offers[i];
				auto found = std::ranges::find(amounts, offer.*key, &Equivalent::currency);
				auto amount = (offer.*value) * seller.lots[i];
				if (found == amounts.end()) amounts.emplace_back(offer.*key, amount);
				else found->amount += amount;
			}
			return amounts;
		}

		std::string phrases(std::vector<Equivalent> parts)
		{
			std::string text;
			for (auto& [pattern, value] : parts)
			{
				auto index = pattern.find("{0}");
				if (index == std::string::npos) return {};
				pattern.replace(index, 3, std::format("{}", value));
				if (!text.empty()) text += ", ";
				text += pattern;
			}
			return text;
		}
	} // namespace

	std::vector<Equivalent> ExchangeBook::costs(trade::Listing const& row, unsigned seller) const
	{
		return sum(row, sellers[seller], &trade::ExchangeOffer::pay, &trade::ExchangeOffer::amount);
	}

	std::string ExchangeBook::whisper(trade::Listing const& row, unsigned seller) const
	{
		using Offer = trade::ExchangeOffer;
		auto text = row.whisper;
		auto first = text.find("{0}"), second = text.find("{1}");
		if (first == std::string::npos || second == std::string::npos) return {};
		auto receive = phrases(sum(row, sellers[seller], &Offer::receive_text, &Offer::lot));
		auto pay = phrases(sum(row, sellers[seller], &Offer::pay_text, &Offer::amount));
		if (receive.empty() || pay.empty()) return {};
		if (first > second)
		{
			std::swap(first, second);
			std::swap(receive, pay);
		}
		text.replace(second, 3, pay).replace(first, 3, receive);
		if (text.size() > 4096 || text.find_first_of("\r\n") != std::string::npos || text.contains("{0}") ||
			text.contains("{1}"))
			return {};
		return text;
	}
} // namespace retinue::poe2::companion
