module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

export module retinue.cli.market;
import retinue.tools;
import retinue.result;

namespace retinue::cli
{
	using namespace service;
	using namespace std::chrono_literals;

	export struct MarketBatch
	{
		DatasetPage page;
		unsigned failed{};
	};

	export Result<MarketBatch> market_quotes(std::string const& socket, std::string filter, std::string order,
		unsigned offset, std::optional<unsigned> limit, unsigned ttl, bool refresh)
	{
		if (filter.find_first_not_of(" \r\n\t") == std::string::npos)
			return fail(Errc::invalid, "expected a market filter");
		if (ttl < 60) return fail(Errc::invalid, "--ttl must be at least 60 seconds");
		if (limit && *limit > 100) return fail(Errc::invalid, "--limit must be 0 to 100");

		// Freeze the selection before fetching. A refreshed price may change the filter or the order.
		enum Column
		{
			slug,
			name,
			ducats,
			ask,
			bid,
			sells,
			buys,
			quoted
		};
		ReadDataset select{"market", std::move(filter),
			{"slug", "name", "ducats", "lowest_sell", "highest_buy", "sell_orders", "buy_orders", "quoted_at"},
			std::move(order), false, offset, std::max(1u, limit.value_or(20)), {}};
		auto page = tools::read<DatasetPage>(socket, std::move(select), tools::Clock::now() + 35s);
		if (!page) return std::unexpected(page.error());
		if (!limit && page->total > 20)
			return fail(Errc::invalid, "more than 20 matches; narrow the filter or specify --limit");
		if (limit == 0) page->rows.clear();
		page->fields.insert(page->fields.end(), {"source", "error", "age_seconds"});
		unsigned failed{};
		auto end = tools::Clock::now() + 120s;
		for (auto& row : page->rows)
		{
			ReadQuote op{std::get<std::string>(row[slug])};
			op.refresh = refresh;
			op.summary_ttl = ttl;
			auto sale = tools::read<Sale>(socket, std::move(op), std::min(end, tools::Clock::now() + 35s));
			if (sale)
			{
				auto& summary = *sale->summary;
				auto number = [](std::optional<unsigned> n)
				{
					return n ? DatasetPage::Value{std::uint64_t(*n)} : DatasetPage::Value{};
				};
				row[ask] = number(sale->platinum);
				row[bid] = number(summary.bid);
				row[sells] = std::uint64_t(summary.sellers);
				row[buys] = std::uint64_t(summary.buyers);
				row[quoted] = summary.quoted_at;
				row.emplace_back(std::string(summary.cached ? "cache" : "provider"));
				row.emplace_back();
			}
			else
			{
				++failed;
				row.emplace_back(std::string(row[quoted].index() ? "stale" : "unavailable"));
				row.emplace_back(std::string(sale.error().operation));
			}
		}
		using namespace std::chrono;
		std::uint64_t now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
		for (auto& row : page->rows)
		{
			if (auto* ms = std::get_if<std::uint64_t>(&row[quoted]))
				row.emplace_back((now - std::min(now, *ms)) / 1000);
			else row.emplace_back();
		}
		return MarketBatch{std::move(*page), failed};
	}
} // namespace retinue::cli
