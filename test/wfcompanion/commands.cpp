#include <chrono>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <doctest/doctest.h>

import retinue.wf.client;

namespace
{
	using namespace retinue;
	using namespace retinue::wf;
	using namespace std::chrono_literals;

	struct Control
	{
		compute::Executor executor{1};
		Commands commands;
		Time now{};
		Signals signals;
		Report report;
		service::CommandResult send(service::Action action, std::string path = {}, unsigned timeout = 0)
		{
			return commands.apply({42, {service::Game::warframe, action, std::move(path), timeout}}, now);
		}
		void tick()
		{
			commands.advance(executor, report, signals, now);
		}
	};
	using enum service::Action;

	TEST_CASE("automatic HUD hides once at game start and explicit visibility overrides the build default")
	{
		Control c;
		EventStatus events;
		events.active = true;
		events.lines = 4498;
		auto state = [&]
		{
			return c.commands.presence(c.report, events, true, "1");
		};
		c.report.launcher = session::ProcessId{16, 8};
		c.tick();
		CHECK(state().launcher);
		CHECK(state().bridge);
		CHECK(state().debug_lines == 4498);
#ifdef NDEBUG
		CHECK_FALSE(state().hud);
#else
		CHECK(state().hud);
#endif
		c.report.process = session::ProcessId{17, 9};
		c.tick();
		CHECK_FALSE(state().hud);
		c.report.process.reset();
		c.tick();
		CHECK_FALSE(state().hud);
		CHECK(c.send(hud_show).applied);
		c.report.process = session::ProcessId{18, 10};
		c.tick();
		CHECK(state().hud);
	}

	TEST_CASE("controls acknowledge the matching ticket without coupling HUD to overlay visibility")
	{
		Control c;
		auto state = [&]
		{
			return c.commands.presence(c.report, {}, true, "1");
		};
		c.report.process = session::ProcessId{17, 9};
		c.tick();
		CHECK(state().overlay);
		CHECK_FALSE(state().hud);
		CHECK_FALSE(c.commands.apply({2, {service::Game::poe2, hud_show, {}}}, c.now).applied);
		CHECK_FALSE(state().hud);
		CHECK(c.send(hud_show).ticket == 42);
		CHECK(c.send(overlay_hide).applied);
		CHECK(state().hud);
		CHECK_FALSE(state().overlay);
		CHECK(c.send(overlay_show).applied);
		CHECK(state().hud);
		CHECK(c.send(hud_hide).applied);
		CHECK_FALSE(state().hud);
		CHECK(state().overlay);
	}

	TEST_CASE("replacement preserves independent visibility choices, including no HUD override")
	{
		compute::Executor executor{1};
		for (auto hud : {std::optional<bool>{}, std::optional<bool>{false}, std::optional<bool>{true}})
		{
			Client client(executor, {false, hud});
			auto data = client.checkpoint();
			REQUIRE(data.has_value());
			CHECK(Handoff::compatible(*data));
			auto restored = Handoff::decode(*data);
			REQUIRE(restored.has_value());
			CHECK_FALSE(restored->visibility.overlay);
			CHECK(restored->visibility.hud == hud);
		}
		CHECK_FALSE(Handoff::compatible(R"({"inventory":{},"overlay":false})"));
		CHECK_FALSE(Handoff::compatible(R"({"inventory":{},"overlay":true,"hud":1})"));
		CHECK_FALSE(Handoff::compatible(R"({"inventory":{"sequence":4},"overlay":true,"hud":null})"));
	}

	TEST_CASE("capture ignores earlier rewards and expires without another game event")
	{
		Control c;
		c.signals.apply({c.now, {}, 17, "Got rewards"});
		c.now += 100ms;
		CHECK_FALSE(c.send(capture_rewards, "relative", 1000).applied);
		CHECK_FALSE(c.commands.holding());
		auto result = c.send(capture_rewards, "/captures/reward", 1000);
		REQUIRE(result.applied);
		c.tick();
		REQUIRE(c.commands.status().has_value());
		CHECK(c.commands.status()->job == result.detail);
		CHECK(c.commands.status()->state == "armed");
		auto expires = c.commands.status()->expires_ms;
		auto timestamp = result.detail.substr(result.detail.find('-') + 1);
		CHECK(timestamp.substr(0, timestamp.find('-')) == std::to_string(expires - 1000));
		std::optional<Time> deadline;
		session::Poll poll;
		c.commands.watch(poll, deadline);
		REQUIRE(deadline == c.now + 1s);
		c.now = *deadline;
		c.tick();
		CHECK(c.commands.status()->state == "expired");
		CHECK(c.commands.status()->expires_ms == expires);
		CHECK_FALSE(c.commands.holding());
	}

	TEST_CASE("a capture stays bound to its ticket until completion or cancellation")
	{
		Control c;
		auto job = c.send(capture_rewards, "/captures/first", 30000);
		REQUIRE(job.applied);
		c.now += 100ms;
		c.signals.apply({c.now, {}, 17, "Got rewards"});
		c.tick();
		REQUIRE(c.commands.status().has_value());
		CHECK(c.commands.status()->state == "triggered");
		CHECK_FALSE(c.send(capture_rewards, "/captures/next", 30000).applied);
		c.commands.interrupt();
		CHECK_FALSE(c.commands.holding());
		CHECK(c.commands.status()->job == job.detail);
		CHECK(c.commands.status()->state == "cancelled");
		CHECK(c.send(capture_rewards, "/captures/next", 30000).applied);
		CHECK(c.commands.status()->job != job.detail);
		CHECK(c.send(cancel_capture).applied);
		CHECK_FALSE(c.commands.holding());
	}
} // namespace
