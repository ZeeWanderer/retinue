#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <algorithm>
#include <vector>
#include <doctest/doctest.h>

import retinue.wf.health;

namespace
{
	using namespace retinue;
	using namespace retinue::wf;
	using namespace std::chrono_literals;

	TEST_CASE("live collector diagnostics use the current counters without inventory or account data")
	{
		Report report;
		report.sampling = true;
		report.updates = 8;
		report.stats.interval.add(7ms);
		report.stats.work.add(140us);
		report.stats.read_errors = 3;
		report.stats.queue.dropped_items = 6;
		report.delay.add(10ms);
		report.decode.add(43ms);
		EventStatus events;
		events.active = true;
		events.lines = 170;
		events.queue.peak_bytes = 8192;
		Snapshot snapshot{report, events, {}, {}, {}};
		auto sample = snapshot.collectors();
		CHECK(sample.observed_ms > 0);
		CHECK(sample.active);
		CHECK(sample.updates == 8);
		CHECK(sample.interval.total_us == 7000);
		CHECK(sample.work.max_us == 140);
		CHECK(sample.delay.total_us == 10000);
		CHECK(sample.decode.max_us == 43000);
		CHECK(sample.read_errors == 3);
		CHECK(sample.queue.dropped_items == 6);
		CHECK(sample.debug_active);
		CHECK(sample.debug_lines == 170);
		CHECK(sample.debug_queue.peak_bytes == 8192);
		report.stats.work.add(180us);
		CHECK(snapshot.collectors().work.total_us == 320);
		CHECK(sample.work.total_us == 140);
	}

	TEST_CASE("a chosen output directory is not capture completion")
	{
		Report report;
		report.process = session::ProcessId{17, 42};
		Snapshot snapshot{report, {}, {}, {}, {}};
		service::CaptureStatus status{"requested", "armed", "/chosen", {}};
		status.expires_ms = 12345;
		for (auto state : {"armed", "triggered", "capturing"})
		{
			status.state = state;
			auto body = snapshot.sources(status);
			CHECK(body.contains("\"capture\""));
			CHECK(body.contains("\"expires_at\":12345"));
			CHECK(body.contains("\"running\":true"));
			CHECK_FALSE(body.contains("\"capture_result\""));
		}
		for (auto state : {"saved", "partial", "cancelled", "failed", "expired"})
		{
			status.state = state;
			CHECK(snapshot.sources(status).contains("\"capture_result\""));
		}
	}

	TEST_CASE("inventory health distinguishes profile lifetime, failed reads and matching samples")
	{
		Report report;
		auto& checks = report.checks;
		auto now = Clock::time_point{};
		auto outcome = [&]
		{
			auto page = Snapshot{report, {}, {}, {}, {}}.health(true, false);
			auto it = std::ranges::find(page.checks, "native_inventory", &service::Check::name);
			REQUIRE(it != page.checks.end());
			return *it;
		};

		checks.inventory_result(Change::unrelated);
		CHECK(checks.revision == 0);
		CHECK_FALSE(outcome().passed.has_value());
		checks.profile_absent(now);
		auto waiting = checks.revision;
		checks.profile_absent(now + 2s);
		CHECK(checks.revision == waiting);
		CHECK_FALSE(outcome().passed.has_value());
		CHECK(outcome().detail == "waiting for inventory profile");
		CHECK_FALSE(checks.native.error.has_value());

		SUBCASE("first matching sample followed by game shutdown")
		{
			checks.inventory_result(Change::published);
			CHECK(outcome().passed == true);
			checks.profile_absent(now + 1min);
			CHECK_FALSE(outcome().passed.has_value());
			checks.inventory_result(Change::repeated);
			CHECK(outcome().passed == true);
			checks.profile_absent(now + 2min);
			CHECK_FALSE(outcome().passed.has_value());
			CHECK_FALSE(checks.native.failed);
			checks = {};
			checks.profile_absent(now + 3min);
			CHECK_FALSE(outcome().passed.has_value());
		}
		SUBCASE("persistent absence is an incident until a matching read succeeds")
		{
			checks.profile_absent(now + 3s);
			CHECK(outcome().passed == false);
			CHECK(outcome().detail == "inventory profile unavailable");
			auto failed = checks.revision;
			checks.inventory_result(Change::unrelated);
			checks.profile_absent(now + 4s);
			CHECK(checks.revision == failed);
			CHECK(outcome().passed == false);
			checks.inventory_result(Change::published);
			CHECK(outcome().passed == true);
			CHECK(checks.native.failed > 0);
		}
		SUBCASE("a read error is immediate even while waiting")
		{
			checks.inventory_result(fail(Errc::io, "failed read"));
			CHECK(outcome().passed == false);
			CHECK(outcome().detail == "failed read");
			checks.profile_absent(now + 4s);
			CHECK(outcome().detail == "failed read");
		}
	}

	TEST_CASE("account and UI absence wait for evidence that the game needs them")
	{
		Report report;
		ScreenChecks screen;
		auto now = Clock::time_point{};
		auto sample = [&](bool required)
		{
			report.checks.account.absent(now, required, {Errc::decode, "no account"}, report.checks.revision);
			screen.registry.absent(now, required, {Errc::decode, "no movies"}, screen.revision);
		};
		auto outcome = [&](char const* key)
		{
			auto page = Snapshot{report, {}, {}, screen, {}}.health(true, false);
			auto it = std::ranges::find(page.checks, key, &service::Check::name);
			REQUIRE(it != page.checks.end());
			return *it;
		};
		sample(false);
		now += 10min;
		sample(false);
		CHECK(report.checks.revision == 0);
		CHECK(screen.revision == 0);
		CHECK_FALSE(outcome("account").passed.has_value());
		CHECK_FALSE(outcome("ducat_registry").passed.has_value());
		sample(true);
		CHECK(outcome("account").detail == "waiting for account profile");
		CHECK(outcome("ducat_registry").detail == "waiting for game UI");
		now += 3s;
		sample(true);
		CHECK(outcome("account").passed == false);
		CHECK(outcome("ducat_registry").passed == false);
		screen.registry.observe({}, screen.revision);
		CHECK(outcome("ducat_registry").passed == true);
		CHECK(outcome("account").passed == false);
		sample(false);
		CHECK_FALSE(outcome("ducat_registry").passed.has_value());
		report.checks.account.observe({}, report.checks.revision);
		CHECK(outcome("account").passed == true);
		auto revision = screen.revision;
		screen.scan_stopped({Errc::cancelled, "game changed during screen observation"});
		CHECK(screen.revision == revision);
		CHECK_FALSE(outcome("ducat_registry").passed.has_value());
		screen.scan_stopped({Errc::io, "scan unavailable"});
		CHECK(outcome("ducat_registry").passed == false);
		CHECK(outcome("ducat_registry").detail == "scan unavailable");
	}

	TEST_CASE("adapter evidence relays a coalesced failure and keeps a fresh read off the publication path")
	{
		Report report;
		report.process = session::ProcessId{17, 42};
		report.generation = 3;
		auto& revision = report.checks.revision;
		auto& reader = report.checks.native;
		CHECK_FALSE(reader.checked);
		reader.observe({}, revision);
		REQUIRE(revision == 1);
		reader.observe({}, revision);
		CHECK(revision == 1);
		reader.observe(Error{Errc::io, "failed read"}, revision);
		REQUIRE(reader.failing);
		reader.observe({}, revision);
		CHECK(revision == 3);
		CHECK_FALSE(reader.failing);
		auto page = Snapshot{report, {}, {}, {}, {}}.health(true, false);
		auto find = [&](char const* name)
		{
			auto it = std::ranges::find(page.checks, name, &service::Check::name);
			REQUIRE(it != page.checks.end());
			return *it;
		};
		CHECK_FALSE(find("account").passed.has_value());
		CHECK(find("native_inventory").passed == true);
		CHECK(find("native_inventory").detail.empty());
		REQUIRE(reader.error);
		CHECK(reader.error->operation == "failed read");
		CHECK(reader.failed <= reader.checked);
		MetadataStatus cached{true, {}, 15, true};
		page = Snapshot{report, {}, cached, {}, {}}.health(true, true);
		CHECK_FALSE(find("equipment_pools").passed.has_value());
		CHECK(find("equipment_pools").detail == "cache matches executable");
		PanelChecks panel;
		panel.inventory.observe({}, panel.revision);
		panel.match.observe(Error{Errc::decode, "ambiguous tooltip"}, panel.revision);
		page = Snapshot{report, {}, {}, {}, panel}.health(true, true);
		CHECK(find("ducat_inventory").passed == true);
		CHECK(find("ducat_match").passed == false);
		CHECK(find("ducat_match").detail == "ambiguous tooltip");
	}

	TEST_CASE("Equipment decoding has its own health and needs a valid projection to recover")
	{
		Report report;
		auto& checks = report.checks;
		checks.http.observe({}, checks.revision);
		auto outcome = [&](char const* name)
		{
			auto page = Snapshot{report, {}, {}, {}, {}}.health(true, false);
			auto it = std::ranges::find(page.checks, name, &service::Check::name);
			REQUIRE(it != page.checks.end());
			return *it;
		};
		CHECK_FALSE(outcome("equipment_instances").passed.has_value());
		checks.gear_result(GearStatus::invalid_instance);
		auto failed = checks.revision;
		CHECK(outcome("equipment_instances").passed == false);
		CHECK(outcome("equipment_instances").detail.contains("configuration"));
		CHECK(outcome("http_inventory").passed == true);
		checks.gear_result(GearStatus::unobserved);
		CHECK(checks.revision == failed);
		checks.gear_result(GearStatus::complete);
		CHECK(checks.revision > failed);
		CHECK(outcome("equipment_instances").passed == true);
	}

	TEST_CASE("bridge readiness is not evidence of data on the current event stream")
	{
		EventStatus events;
		auto check = [&]
		{
			auto page = Snapshot{{}, events, {}, {}, {}}.health(true, false);
			auto it = std::ranges::find(page.checks, "game_events", &service::Check::name);
			REQUIRE(it != page.checks.end());
			return *it;
		};
		CHECK_FALSE(check().passed.has_value());
		events.active = true;
		CHECK_FALSE(check().passed.has_value());
		CHECK_FALSE(check().detail.empty());
		events.received = true;
		++events.lines;
		CHECK(check().passed == true);
		events.error = Error{Errc::io, "bridge interrupted"};
		CHECK(check().passed == false);
		events.error.reset();
		events.received = false;
		CHECK_FALSE(check().passed.has_value());
	}

	TEST_CASE("equipment cache requires all four pools and an exact executable")
	{
		service::EquipmentPools pool;
		pool.build = std::string(64, 'a');
		pool.primaries = {"a"};
		pool.secondaries = {"b"};
		pool.suits = {"c"};
		CHECK_FALSE(bool(service::decode_pools(service::encode_pools(pool), pool.build)));
		pool.melees = {"d"};
		auto body = service::encode_pools(pool);
		CHECK(bool(service::decode_pools(body, pool.build)));
		CHECK_FALSE(bool(service::decode_pools(body, std::string(64, 'b'))));
		CHECK_FALSE(bool(service::decode_pools(body.substr(0, body.size() - 1), pool.build)));
	}

	TEST_CASE("ordered game signals preserve rewards across selection dismissal")
	{
		Signals state;
		Time now{};
		auto apply = [&](char const* text)
		{
			state.apply({now, {}, 90, text});
		};
		apply("ThemedProjectionManager.lua: LoadingCompleteEnd");
		REQUIRE(state.relic.has_value());
		apply("InitMapping for all devices with bindings");
		CHECK(state.relic.has_value());
		now += 550ms;
		apply("InitMapping for all devices with bindings");
		CHECK_FALSE(state.relic);
		apply("Got rewards");
		apply("UIConsoleTrigger::Open()");
		apply("InitMapping for all devices with bindings");
		REQUIRE(state.relic.has_value());
		CHECK(state.relic->type == warframe::Signal::rewards);
		CHECK(state.console.has_value());
	}

	TEST_CASE("the last sampler error is history, not an active inventory outage")
	{
		Report report;
		report.process = session::ProcessId{17, 42};
		Snapshot snapshot{report, {}, {}, {}, {}};
		CHECK_FALSE(snapshot.sources({}).contains("last_read_error"));
		report.stats.read_errors = 1;
		report.stats.last_error = Error{Errc::io, "unavailable response bytes"};
		auto body = snapshot.sources({});
		CHECK(body.contains("\"read_errors\":1"));
		CHECK(body.contains("\"last_read_error\":\"unavailable response bytes\""));
		CHECK_FALSE(body.contains("\"inventory_error\""));
		report.stats = {};
		CHECK_FALSE(snapshot.sources({}).contains("last_read_error"));
	}
} // namespace
