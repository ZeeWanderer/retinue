module;
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.wf.health;

namespace retinue::wf
{
	using namespace std::chrono_literals;
	namespace
	{
		Result<service::EquipmentPools> capture(
			session::Loaded const& game, Profile const& profile, std::stop_token stop)
		{
			auto memory = session::Observation::live(game, {60s, 64ull << 30, 0, stop});
			if (!memory) return std::unexpected(memory.error());
			auto data = warframe::player::metadata(*memory, game.base, *profile.fields.equipment);
			if (!data) return std::unexpected(data.error());
			if (!memory->current()) return fail(Errc::cancelled, "game changed during equipment scan");
			service::EquipmentPools result;
			result.build = profile.file.sha256;
			result.suits = std::move(data->suits);
			result.primaries = std::move(data->primaries);
			result.secondaries = std::move(data->secondaries);
			result.melees = std::move(data->melees);
			result.owned_suits = std::move(data->owned_suits);
			result.owned_weapons = std::move(data->owned_weapons);
			for (auto& entry : data->suit_aliases)
				result.suit_aliases.emplace_back(std::move(entry.source), std::move(entry.canonical));
			for (auto& entry : data->weapon_aliases)
				result.weapon_aliases.emplace_back(std::move(entry.source), std::move(entry.canonical));
			if (service::encode_pools(result).size() > service::max_request - 128)
				return fail(Errc::invalid, "equipment report exceeds request limit");
			return result;
		}
	} // namespace

	void Metadata::reset()
	{
		scan_.reset();
		lookup_.cancel();
		captured_.reset();
		seed_.reset();
		status_ = {};
		sent_ = false;
		deadline_ = publish_after_ = {};
	}

	void Metadata::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (lookup_.pending()) lookup_.watch(poll, until);
		else if (scan_.busy()) scan_.watch(poll);
		else if (status_.active && !status_.received && deadline_ != Time::max()) wake_at(until, deadline_);
		if (publish_after_ != Time{}) wake_at(until, publish_after_);
	}

	bool Metadata::advance(compute::Executor& executor, Report const& report, Time now)
	{
		if (now >= publish_after_) publish_after_ = {};
		if (!report.profile || status_.received || !report.session || !report.session->game) return false;
		if (!status_.active)
		{
			status_.active = true;
			if (lookup_.start(service::ReadRotation{report.profile->file.sha256}, now + 3s)) return true;
		}
		if (lookup_.pending())
		{
			auto result = lookup_.take(now);
			if (result && !*result) return false;
			if (result && **result)
			{
				auto* page = std::get_if<service::Rotation>(&***result);
				if (page && page->build == report.profile->file.sha256 && page->pools)
				{
					status_.received = now_ms();
					status_.cached = true;
					return true;
				}
			}
		}
		auto failure = [&](Error error)
		{
			status_.error = error;
			deadline_ = now + 30s;
			return true;
		};
		if (scan_.busy())
		{
			auto result = scan_.take();
			if (!result) return false;
			if (!*result) return failure(result->error());
			captured_ = std::move(**result);
			sent_ = false;
			status_.error.reset();
			status_.received = now_ms();
			return true;
		}
		if (now < deadline_) return false;
		if (!report.profile->fields.equipment)
		{
			deadline_ = Time::max();
			status_.error = report.profile->fields.equipment.error();
			return true;
		}
		compute::Graph graph;
		auto scan = graph.blocking([game = *report.session->game, profile = report.profile](std::stop_token stop)
			{ return capture(game, *profile, stop); });
		if (auto ok = scan_.start(executor, std::move(graph), scan); !ok) return failure(ok.error());
		return true;
	}

	std::optional<service::Rotation> Metadata::next(Report const& report)
	{
		if (!report.profile || publish_after_ != Time{} || (sent_ && seed_ == report.seed)) return {};
		service::Rotation value{report.profile->file.sha256, report.seed, {}};
		if (!sent_ && captured_) value.pools = captured_;
		sent_ = true;
		seed_ = report.seed;
		return value;
	}

	void Metadata::failed(Time now)
	{
		sent_ = false;
		publish_after_ = now + 30s;
	}
} // namespace retinue::wf
