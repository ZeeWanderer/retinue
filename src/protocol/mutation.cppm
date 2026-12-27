module;
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <string>
#include <sys/random.h>

export module retinue.protocol.mutation;

export namespace retinue::service
{
	// The storage owner accepts retries for one day after this timestamp.
	std::string mutation_id()
	{
		std::array<std::uint64_t, 2> random;
		if (getrandom(random.data(), sizeof(random), 0) != sizeof(random)) return {};
		auto now = std::chrono::system_clock::now().time_since_epoch();
		return std::format(
			"{}:{:016x}{:016x}", std::chrono::duration_cast<std::chrono::seconds>(now).count(), random[0], random[1]);
	}
} // namespace retinue::service
