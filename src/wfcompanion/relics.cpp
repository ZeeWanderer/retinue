module;

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module retinue.wf.panels;

namespace retinue::wf
{
	using namespace std::chrono_literals;
	namespace
	{
		bool forma(std::string_view label, bool from_ocr)
		{
			auto count = label.find_first_not_of("0123456789");
			if (count && count != label.npos)
			{
				auto multiplier = label.find_first_not_of(' ', count);
				if (multiplier != label.npos && (label[multiplier] == 'X' || label[multiplier] == 'x'))
					count = multiplier + 1;
				label.remove_prefix(count);
			}
			std::string normalized;
			for (unsigned char c : label)
			{
				if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
				if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) normalized += char(c);
			}
			if (normalized == "forma") return true;
			if (normalized.ends_with('s')) normalized.pop_back();
			if (from_ocr && normalized.starts_with("f0rma")) normalized[1] = 'o';
			return normalized == "formablueprint" || (from_ocr && normalized == "formablueprnt");
		}

	} // namespace
	void Relics::observe(ScreenSample const& sample, Time now)
	{
		auto const& labels = sample.relic;
		auto next = labels ? std::optional{labels->opening} : sample.pending_reward;
		if (next == opening_)
		{
			if (!labels || labels_ == Labels::settled || labels_ == Labels::timed_out || now >= expires_) return;
			if (labels_ != Labels::waiting && (labels->error || labels->from_ocr)) return;
		}
		auto revision = revision_ + 1;
		*this = {};
		revision_ = revision;
		if (!next) return;
		opening_ = next;
		bool rewards = opening_->type == warframe::Signal::rewards;
		expires_ = rewards ? opening_->observed + reward_lifetime : Time::max();
		if (now >= expires_)
		{
			labels_ = Labels::timed_out;
			return;
		}
		if (!labels)
		{
			labels_ = Labels::waiting;
			return;
		}
		if (labels->error)
		{
			labels_ = Labels::failed;
			expires_ = std::min(expires_, now + 8s);
			error_ = labels->error;
		}
		else if (rewards)
		{
			for (auto& name : labels->names)
			{
				bool blueprint = forma(name, labels->from_ocr);
				slots_.push_back({name, {}, blueprint, {}});
				demand_ = Demand::parts;
			}
			// OCR text alone is not proof of a reward or a missing listing.
			if (labels->from_ocr && std::ranges::none_of(slots_, &RewardSlot::forma)) labels_ = Labels::resolving;
			deadline_ = expires_;
		}
		else
		{
			era_ = labels->era;
			demand_ = Demand::suggestions;
			deadline_ = now + 15s;
		}
	}

	void Relics::settle(Signals& signals, RelicRecovery& recovery, Time now)
	{
		if (!opening_ || opening_ != signals.relic) return;
		if (suggestions_ && signals.last_era != era_) signals.last_era = era_;
		if (opening_->type != warframe::Signal::rewards) return;
		if (labels_ == Labels::unidentified)
		{
			if (recovery.retry(*opening_, now))
			{
				labels_ = Labels::waiting;
				error_.reset();
				++revision_;
				return;
			}
			labels_ = Labels::failed;
			expires_ = std::min(expires_, now + 8s);
		}
		// Keep the failed panel visible, but let a fresh reward event replace it.
		if (labels_ == Labels::failed || labels_ == Labels::timed_out) signals.last_reward.reset();
		else if (!signals.last_reward && !slots_.empty()) signals.last_reward = opening_;
	}

	void Relics::apply(Opening const& opening, Recommendations rows, PanelChecks& checks)
	{
		if (!reading() || opening != opening_) return;
		query_.cancel();
		error_.reset();
		demand_ = demand_ == Demand::suggestions && rows.needs_prices ? Demand::prices : Demand::none;
		suggestions_ = std::move(rows);
		checks.recommendations.observe({}, checks.revision);
		++revision_;
	}

	void Relics::renewed(Time now)
	{
		if (!opening_ || now >= expires_) return;
		query_.cancel();
		retry_ = now;
		if (!era_.empty())
		{
			demand_ = Demand::suggestions;
			deadline_ = now + 15s;
		}
		else if (!slots_.empty())
		{
			demand_ = Demand::parts;
			deadline_ = expires_;
			images_ = {};
			needed_.clear();
			art_failed_ = false;
			art_.clear();
			++art_revision_;
		}
	}

	bool Relics::apply(Opening const& opening, RewardContext data, PanelChecks& checks)
	{
		if (opening_ != opening || (demand_ != Demand::parts && demand_ != Demand::part_prices)) return false;
		if (data.items.size() != slots_.size()) return false;
		for (std::size_t i = 0; i < slots_.size(); ++i)
			if (data.items[i].label != slots_[i].label) return false;
		std::size_t i = 0;
		bool resolved = false;
		for (auto& slot : slots_)
		{
			auto& item = data.items[i++];
			if (slot.forma)
			{
				resolved |= data.forma_blueprints.has_value();
				continue;
			}
			if (item.slug.empty()) continue;
			resolved = true;
			slot.slug = item.slug;
			slot.ducats = item.ducats;
			for (auto& component : item.components)
			{
				if (component.image.empty() || art_.size() >= 64) continue;
				if (art_.try_emplace(component.image).second) needed_.push_back(component.image);
			}
		}
		if (!resolved)
		{
			if (labels_ != Labels::resolving) return false;
			labels_ = Labels::unidentified;
			slots_.clear();
			failed(checks, {Errc::decode, "Could not identify relic rewards"});
			return true;
		}
		labels_ = Labels::settled;
		error_.reset();
		demand_ = demand_ == Demand::parts && data.needs_prices ? Demand::part_prices : Demand::none;
		query_.cancel();
		context_ = std::move(data);
		checks.reward_data.observe({}, checks.revision);
		++revision_;
		return true;
	}

	void Relics::failed(PanelChecks& checks, Error error)
	{
		auto& source = reading() ? checks.recommendations : checks.reward_data;
		source.observe(error, checks.revision);
		if (labels_ == Labels::resolving || (!suggestions_ && slots_.empty()))
		{
			error_ = error;
			++revision_;
		}
		query_.cancel();
		demand_ = Demand::none;
	}

	void Relics::advance(Time now, PanelChecks& checks)
	{
		if (now >= deadline_) return failed(checks, {Errc::io, "Relic data timed out"});
		if (now < retry_) return;
		if (!query_.pending())
		{
			auto request = [&]() -> service::Operation
			{
				if (reading()) return service::ReadRelics{era_, demand_ == Demand::prices};
				service::ReadParts parts{{}, demand_ == Demand::part_prices};
				for (auto& slot : slots_) parts.labels.push_back(slot.label);
				return parts;
			};
			if (!query_.start(request(), deadline_))
			{
				retry_ = now + 500ms;
				return;
			}
		}
		auto result = query_.take(now);
		if (!result || (*result && !**result && (**result).error() == service::Fault::busy))
		{
			retry_ = now + 500ms;
			return;
		}
		if (!*result) return;
		auto& answer = **result;
		if (answer)
		{
			if (auto* rows = std::get_if<Recommendations>(&*answer); rows && reading())
			{
				apply(*opening_, std::move(*rows), checks);
				deadline_ = now + 30s;
				return;
			}
			if (auto* page = std::get_if<RewardContext>(&*answer); page && apply(*opening_, std::move(*page), checks))
				return;
		}
		failed(checks, {Errc::io, reading() ? "Relic recommendations unavailable" : "Reward details unavailable"});
	}

	void Relics::artwork(Time now, PanelChecks& checks)
	{
		bool completed = false;
		for (auto& image : images_)
		{
			if (image.query.pending())
			{
				auto reply = image.query.take(now);
				if (reply && !*reply) continue;
				auto* object = reply && **reply ? std::get_if<service::ImageObject>(&***reply) : nullptr;
				if (object)
				{
					auto& current = art_.at(image.name);
					if (current.digest != object->digest) ++art_revision_;
					current = std::move(*object);
					if (current.stale && !image.refresh) needed_.push_back(image.name);
				}
				else art_failed_ = true;
				completed = true;
			}
			if (needed_.empty()) continue;
			image.name = std::move(needed_.front());
			needed_.pop_front();
			image.refresh = !art_.at(image.name).digest.empty();
			if (!image.query.start(
					service::ReadImage{service::ImageSource::wf_market, image.name, image.refresh}, expires_))
			{
				completed = true;
				art_failed_ = true;
			}
		}
		if (completed && needed_.empty() && std::ranges::none_of(images_, [](auto& i) { return i.query.pending(); }))
		{
			if (art_failed_) checks.reward_art.observe(Error{Errc::io, "Incomplete relic artwork"}, checks.revision);
			else checks.reward_art.observe({}, checks.revision);
		}
	}

	bool Relics::pending() const
	{
		return demand_ != Demand::none || !needed_.empty() ||
		       std::ranges::any_of(images_, [](auto& image) { return image.query.pending(); });
	}

	void Relics::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (opening_ && expires_ != Time::max()) wake_at(until, expires_);
		if (demand_ != Demand::none)
		{
			if (query_.pending()) query_.watch(poll, until);
			else wake_at(until, std::min(retry_, deadline_));
		}
		for (auto& image : images_)
		{
			if (image.query.pending()) image.query.watch(poll, until);
			else if (!needed_.empty()) wake_at(until, Time{});
		}
	}

	void Relics::tick(Time now, PanelChecks& checks)
	{
		if (!opening_) return;
		if (now >= expires_)
		{
			// Keep the expired token so the same observation cannot reopen it.
			auto last = opening_;
			auto revision = revision_ + 1;
			bool timed_out = awaiting_labels() || labels_ == Labels::timed_out;
			*this = {};
			opening_ = last;
			if (timed_out) labels_ = Labels::timed_out;
			revision_ = revision;
			expires_ = Time::max();
			return;
		}
		if (demand_ != Demand::none) advance(now, checks);
		if (!art_.empty()) artwork(now, checks);
	}
} // namespace retinue::wf
