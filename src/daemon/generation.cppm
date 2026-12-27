module;
#include <cstdint>
#include <optional>
#include <string>

export module retinue.daemon.generation;
export import retinue.daemon.activation;

export namespace retinue::service
{
	enum class Phase : std::uint32_t
	{
		probed = 1,
		prepare,
		prepared,
		serve,
		pause,
		paused,
		stop,
		prepare_on_demand,
		lifetime
	};
	// An optional lifetime record precedes a managed prepare or pause mark.
	// Zero is resident; the unit default needs a distinct wire value.
	inline constexpr std::uint64_t unit_lifetime = UINT64_MAX;
	struct Message
	{
		std::uint32_t version;
		Phase phase;
		std::uint64_t revision;
	};

	// Private supervisor protocol, independent of client requests and receipts.
	struct Gate
	{
		int fd;
		bool send(Phase, std::uint64_t revision = 0) const;
		std::optional<Message> receive(int timeout_ms) const;
	};
	inline constexpr Gate supervisor{3};
	inline constexpr int inherited_listener = 4, inherited_lease = 5;
	enum class Demand
	{
		idle,
		serve
	};
	int supervise(std::string const& directory, int listener, int lease, Activation const& manager, Demand demand);
} // namespace retinue::service
