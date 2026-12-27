module;
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>

module retinue.poe2.companion.observation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;

	Status Observer::submit(compute::Executor& executor)
	{
		compute::Graph graph;
		struct Image
		{
			session::Loaded game;
			Result<session::Executable> file;
		};
		struct Candidate
		{
			Pin prior;
			std::optional<Image> image;
		};
		auto source = graph.blocking(
			[pin = current_, pid = pid_](std::stop_token stop) -> Result<Candidate>
			{
				if (pin && session::identify(pin->game.process.pid) == pin->game.process) return Candidate{pin, {}};
				if (stop.stop_requested()) return fail(Errc::cancelled, "stop process discovery");
				auto selected = session::discover(poe2::policy(), pid);
				if (!selected) return std::unexpected(selected.error());
				if (!selected->game) return Candidate{};
				auto& game = *selected->game;
				return Candidate{{}, Image{game, session::read_executable(game)}};
			});
		auto profile = graph.produce(
			[](compute::Team&, Candidate const& input) -> Pin
			{
				if (!input.image) return input.prior;
				auto& [game, file] = *input.image;
				auto layout = file ? poe2::discover(file->bytes, file->identity.sha256) :
				                     Result<poe2::Layout>(std::unexpected(file.error()));
				return std::make_shared<Profile const>(game, std::move(layout));
			},
			source);
		auto sample = graph.blocking(
			[](std::stop_token stop, Pin const& profile) -> Result<Update>
			{
				if (!profile) return Update{};
				if (!profile->layout) return Update{profile, std::unexpected(profile->layout.error())};
				auto limits = poe2::state::limits(false);
				limits.cancel = stop;
				auto memory = session::Observation::live(profile->game, limits);
				if (!memory) return Update{profile, std::unexpected(memory.error())};
				return Update{profile, poe2::state::observe(*memory, profile->game.base, *profile->layout)};
			},
			profile);
		return work_.start(executor, std::move(graph), sample);
	}

	Result<std::optional<Sample>> Observer::advance(compute::Executor& executor, Time now)
	{
		if (auto result = work_.take())
		{
			due_ = now + 1s;
			if (!*result) return std::unexpected(result->error());
			current_ = std::move((*result)->profile);
			if (!current_) return Sample{};
			return Sample{current_->game, std::move((*result)->reading)};
		}
		if (!work_.busy() && now >= due_)
		{
			if (auto ok = submit(executor); !ok) return std::unexpected(ok.error());
		}
		return {};
	}

	void Observer::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (work_.busy()) work_.watch(poll);
		else if (!until || due_ < *until) until = due_;
	}
} // namespace retinue::poe2::companion
