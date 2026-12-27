#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <doctest/doctest.h>
import retinue.operations;

namespace
{
	using namespace retinue::service;

	auto plan_request(PlanBuild op)
	{
		auto bytes = frame(Request{1, std::move(op)});
		REQUIRE(bytes.size() > 4);
		return request(std::string_view(bytes).substr(4));
	}

	auto reply(Answer answer)
	{
		auto bytes = frame(Response{1, std::move(answer)});
		REQUIRE(bytes.size() > 4);
		return response(std::string_view(bytes).substr(4));
	}

	TEST_CASE("A stored Forma read retains its group revision and independent result stamp")
	{
		constexpr std::uint64_t stamp = INT64_MAX;
		Builds::Group group{"g", 7, "Main", "/frame", 1, {}, stamp};
		for (bool detail : {false, true})
		{
			if (detail) group.document = "{" + std::string(max_reply - 4098, ' ') + "}";
			auto decoded = reply(Builds{{group}, {}, {21, 12}});
			REQUIRE(decoded.has_value());
			REQUIRE(decoded->result.has_value());
			auto* data = std::get_if<Builds>(&*decoded->result);
			REQUIRE(data);
			REQUIRE(data->groups.size() == 1);
			auto& row = data->groups.front();
			CHECK(row.revision == 7);
			CHECK(row.plan_stamp == stamp);
			CHECK(row.document.size() == group.document.size());
		}

		auto read = plan_request(PlanBuild{ReadPlan{{"g", 7}, stamp}});
		REQUIRE(read.has_value());
		auto* op = std::get_if<PlanBuild>(&read->operation);
		REQUIRE(op);
		auto* stored = std::get_if<ReadPlan>(&op->input);
		REQUIRE(stored);
		CHECK(stored->group.id == "g");
		CHECK(stored->group.revision == 7);
		CHECK(stored->stamp == stamp);

		auto solve = plan_request(PlanBuild{BuildReceipt{"g", 7}});
		REQUIRE(solve.has_value());
		auto* calculation = std::get_if<PlanBuild>(&solve->operation);
		REQUIRE(calculation);
		CHECK(std::holds_alternative<BuildReceipt>(calculation->input));
	}

	TEST_CASE("Invalid stored Forma tickets never become solves")
	{
		auto invalid = [](ReadPlan ticket)
		{
			auto decoded = plan_request(PlanBuild{std::move(ticket)});
			REQUIRE_FALSE(decoded.has_value());
			REQUIRE_FALSE(decoded.error().result.has_value());
			CHECK(decoded.error().result.error() == Fault::invalid);
		};
		invalid({{"g", 7}, 0});
		invalid({{"g", 7}, UINT64_MAX});
		invalid({{"", 7}, 12});
		invalid({{std::string(257, 'g'), 7}, 12});
		invalid({{std::string("g\0x", 3), 7}, 12});
		invalid({{"g", 0}, 12});
		invalid({{"g", UINT64_MAX}, 12});
	}

	TEST_CASE("Only owned Forma results carry the resolved baseline")
	{
		FormaPlan plan;
		plan.status = FormaPlan::Status::impossible;
		CHECK(reply(plan).has_value());
		plan.saved.emplace("g", 7);
		CHECK(reply(plan).has_value());
		plan.basis = FormaPlan::Basis::snapshot;
		CHECK(reply(plan).has_value());
		plan.plan_stamp = 12;
		for (auto basis : {FormaPlan::Basis::snapshot, FormaPlan::Basis::owned})
		{
			plan.basis = basis;
			if (basis == FormaPlan::Basis::owned) plan.target = R"({"instance_id":"x"})";
			auto decoded = reply(plan);
			REQUIRE(decoded.has_value());
			REQUIRE(decoded->result.has_value());
			auto* result = std::get_if<FormaPlan>(&*decoded->result);
			REQUIRE(result);
			REQUIRE(result->saved.has_value());
			CHECK(result->saved->id == "g");
			CHECK(result->saved->revision == 7);
			CHECK(result->plan_stamp == 12);
			CHECK(result->basis == basis);
			CHECK(result->target == plan.target);
		}
	}

	TEST_CASE("Forma results reject inconsistent provenance and malformed saved keys")
	{
		Builds::Group group{"g", 7, "Main", "/frame", 1, {}, UINT64_MAX};
		CHECK_FALSE(reply(Builds{{group}, {}, {21, 12}}).has_value());
		FormaPlan plan;
		plan.status = FormaPlan::Status::impossible;
		plan.plan_stamp = 12;
		CHECK_FALSE(reply(plan).has_value());
		plan.basis = FormaPlan::Basis::snapshot;
		CHECK_FALSE(reply(plan).has_value());
		plan.saved.emplace("g", 0);
		CHECK_FALSE(reply(plan).has_value());
		plan.saved->revision = 7;
		plan.plan_stamp = UINT64_MAX;
		CHECK_FALSE(reply(plan).has_value());
		plan.plan_stamp = 12;
		plan.basis = static_cast<FormaPlan::Basis>(3);
		CHECK_FALSE(reply(plan).has_value());
		plan.basis = FormaPlan::Basis::snapshot;
		plan.target = "{}";
		CHECK_FALSE(reply(plan).has_value());
		plan.basis = FormaPlan::Basis::owned;
		plan.target.clear();
		CHECK_FALSE(reply(plan).has_value());
		plan.target.assign(max_frame + 1, ' ');
		CHECK_FALSE(reply(plan).has_value());
	}

	TEST_CASE("trade limits have a monotonic observation and bounded durations")
	{
		trade::Reply sample;
		sample.retry_ms = 1500;
		CHECK_FALSE(reply(sample).has_value());
		sample.windows.push_back({.75, 3000});
		sample.budget_observed_ns = 1'200'000'000'000;
		auto decoded = reply(sample);
		REQUIRE(decoded.has_value());
		REQUIRE(decoded->result.has_value());
		auto* observed = std::get_if<trade::Reply>(&*decoded->result);
		REQUIRE(observed);
		CHECK(observed->budget_observed_ns == sample.budget_observed_ns);
		CHECK(observed->retry_ms == 1500);
		REQUIRE(observed->windows.size() == 1);
		CHECK(observed->windows[0].usage == .75);
		CHECK(observed->windows[0].expires_ms == 3000);
		sample.windows[0].expires_ms = 86'400'001;
		CHECK_FALSE(reply(sample).has_value());
		sample.windows.clear();
		sample.retry_ms = 86'400'001;
		CHECK_FALSE(reply(sample).has_value());
	}
} // namespace
