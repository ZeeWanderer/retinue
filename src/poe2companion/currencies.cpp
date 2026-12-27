module;
#include <chrono>
#include <expected>
#include <map>
#include <memory>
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

	session::Picture CurrencyArt::image(std::string const& id) const
	{
		auto it = entries_.find(id);
		return it == entries_.end() ? nullptr : it->second.slot();
	}

	std::string CurrencyArt::label(std::string const& id) const
	{
		auto it = entries_.find(id);
		if (it == entries_.end()) return id;
		auto& name = it->second.label();
		return name.empty() ? id : name;
	}

	void CurrencyArt::advance(compute::Executor& pool, Trade const& trade, Time now)
	{
		auto count = trade.expanded && trade.results ? trade.results->listings.size() : 0;
		bool changed = false;
		auto& quotes = trade.exchange ? trade.prices : trade.estimates;
		std::string_view quote = quotes.empty() ? std::string_view{} : std::string_view(quotes.front().currency);
		if (trade.publication != publication_ || count != count_ || quote != quote_)
		{
			quote_ = quote;
			catalog_.cancel();
			publication_ = trade.publication;
			count_ = count;
			std::map<std::string, Entry> current;
			trade::Catalog lookup{"currencies", {}, 0, 0, {}};
			auto capacity = trade.exchange ? 2u * trade::exchange_side_limit : 16u;
			auto require = [&](std::string const& id)
			{
				if (id.empty() || current.size() == capacity || current.contains(id)) return;
				if (auto old = entries_.extract(id); old && old.mapped().file) current.insert(std::move(old));
				else
				{
					current.try_emplace(id);
					lookup.ids.push_back(id);
				}
			};
			if (!quote_.empty()) require(quote_);
			if (count)
				for (auto& row : trade.results->listings)
				{
					require(row.currency);
					for (auto& offer : row.offers)
					{
						require(offer.pay);
						if (!trade.item) require(offer.receive);
					}
					if (current.size() == capacity) break;
				}
			entries_ = std::move(current);
			changed = true;
			if (!lookup.ids.empty()) (void)catalog_.start(trade::Request{1, std::move(lookup)}, now + 15s);
		}
		if (catalog_.pending())
		{
			auto answer = catalog_.take(now);
			if (answer && *answer && **answer)
			{
				if (auto* reply = std::get_if<trade::Reply>(&***answer))
					for (auto& choice : reply->choices)
					{
						auto found = entries_.find(choice.id);
						if (found == entries_.end()) continue;
						found->second.label.set(choice.label);
						std::string_view path = choice.icon;
						constexpr std::string_view cdn = "https://web.poecdn.com";
						if (path.starts_with(cdn)) path.remove_prefix(cdn.size());
						if (path.starts_with("/image/") || path.starts_with("/gen/image/"))
							found->second.path = path.substr(1);
					}
			}
		}
		unsigned pending = 0;
		for (auto& [_, entry] : entries_)
		{
			if (!entry.read.pending()) continue;
			auto answer = entry.read.take(now);
			if (answer && !*answer)
			{
				++pending;
				continue;
			}
			auto* file = answer && **answer ? std::get_if<service::ImageObject>(&***answer) : nullptr;
			if (file)
			{
				entry.file = std::move(*file);
				changed = true;
			}
		}
		for (auto& [_, entry] : entries_)
		{
			if (pending >= 2) break;
			if (entry.path.empty() || entry.requested) continue;
			entry.requested = true;
			auto op = service::ReadImage{service::ImageSource::poe_cdn, entry.path, true};
			if (entry.read.start(std::move(op), now + 15s)) ++pending;
		}
		// Currency artwork never gates a result. Failed or unknown sources
		// retain the text fallback, and only the owning cells observe completion.
		if (changed)
		{
			std::vector<session::PictureRequest> demand;
			for (auto& [_, entry] : entries_)
				if (entry.file)
				{
					auto& file = *entry.file;
					demand.push_back({file.digest, file.path, file.size, entry.slot, 0,
						service::ReadImage{service::ImageSource::poe_cdn, entry.path}});
				}
			if (!pictures_ && !demand.empty())
			{
				auto opened = session::Pictures::open(pool);
				if (opened) pictures_ = std::move(*opened);
			}
			if (pictures_) (void)pictures_->demand(demand);
		}
		if (pictures_) (void)pictures_->advance();
	}

	void CurrencyArt::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		catalog_.watch(poll, until);
		for (auto& [_, entry] : entries_) entry.read.watch(poll, until);
		if (pictures_) pictures_->watch(poll);
	}
} // namespace retinue::poe2::companion
