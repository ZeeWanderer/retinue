module;
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <sys/types.h>

export module retinue.poe2.companion.observation;
export import retinue.poe2.state;
export import retinue.poe2.process;
export import retinue.operation;

export namespace retinue::poe2::companion
{
	using Clock = session::Poll::Clock;
	using Time = Clock::time_point;
	using Reading = Result<poe2::state::Snapshot>;
	struct Sample
	{
		std::optional<session::Loaded> game;
		Reading reading;
	};

	class Observer
	{
		struct Profile
		{
			session::Loaded game;
			Result<poe2::Layout> layout;
		};
		using Pin = std::shared_ptr<Profile const>;
		struct Update
		{
			Pin profile;
			Reading reading;
		};
		std::optional<pid_t> pid_;
		Pin current_;
		Time due_{};
		session::Operation<Update> work_;
		Status submit(compute::Executor&);

	public:
		explicit Observer(std::optional<pid_t> pid) : pid_(pid) {}
		Result<std::optional<Sample>> advance(compute::Executor&, Time);
		void watch(session::Poll&, std::optional<Time>&) const;
	};
} // namespace retinue::poe2::companion
