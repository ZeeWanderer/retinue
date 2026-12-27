#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <doctest/doctest.h>
import retinue.operations;

namespace
{
	using namespace retinue::service;

	TEST_CASE("Worker lifetime preserves default, resident and idle policies on the wire")
	{
		std::optional<unsigned> const policies[] = {std::nullopt, 0, 30, UINT32_MAX};
		for (auto seconds : policies)
		{
			auto message = frame(Request{1, SetLifetime{seconds}});
			REQUIRE(message.size() > 4);
			auto decoded = request(std::string_view(message).substr(4));
			REQUIRE(decoded.has_value());
			auto* change = std::get_if<SetLifetime>(&decoded->operation);
			REQUIRE(change);
			CHECK(change->idle_seconds == seconds);

			ServiceStatus status{1, "test", 0, 0, 0, {}};
			status.lifetime = WorkerLifetime{30, seconds};
			auto bytes = frame(Response{1, status});
			REQUIRE(bytes.size() > 4);
			auto result = response(std::string_view(bytes).substr(4));
			REQUIRE(result.has_value());
			REQUIRE(result->result.has_value());
			auto* snapshot = std::get_if<ServiceStatus>(&*result->result);
			REQUIRE(snapshot);
			REQUIRE(snapshot->lifetime.has_value());
			CHECK(snapshot->lifetime->unit_seconds == 30);
			CHECK(snapshot->lifetime->override_seconds == seconds);
			CHECK(snapshot->lifetime->seconds() == seconds.value_or(30));
		}
	}
} // namespace
