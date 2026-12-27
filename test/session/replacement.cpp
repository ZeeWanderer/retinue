#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <doctest/doctest.h>

import retinue.launch;

namespace
{
	using namespace retinue::session;

	TEST_CASE("A sealed checkpoint cannot return to application work while validation is in flight")
	{
		constexpr Replacement config{"test", "RETINUE_TEST_RELOAD", "RETINUE_TEST_RELOAD_FD", 1,
			[](std::string_view state) { return state == "{}"; }};
		char name[] = "test";
		char* args[]{name, nullptr};
		// A pinned, rejecting candidate, independent of game discovery and the installed wrapper.
		auto lifetime = Lifetime::start(config, args, nullptr, Resume{"/bin/false", {}, "{}"});
		REQUIRE(lifetime);
		auto& run = **lifetime;
		bool released{};
		run.before_exec([&]() noexcept { released = true; });
		auto queued = run.advance(std::nullopt);
		REQUIRE(queued);
		REQUIRE_FALSE(*queued);
		REQUIRE(run.pending());
		CHECK(run.admitting());
		auto rejected = run.advance("{}");
		REQUIRE(rejected);
		CHECK_FALSE(*rejected);
		CHECK_FALSE(released);
		CHECK_FALSE(run.pending());
		CHECK(run.admitting());
	}
} // namespace
