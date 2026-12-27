#include <chrono>
#include <expected>
#include <optional>
#include <utility>
#include <doctest/doctest.h>

import retinue.inbox;

namespace
{
	using namespace retinue;
	using namespace session;

	TEST_CASE("bounded observations wake on readiness, retain newest values and deliver errors last")
	{
		auto wake = Wake::open();
		REQUIRE(bool(wake));
		Inbox<int> inbox(std::move(*wake), 2, 10);
		Poll p;
		auto item = p.add(inbox.fd());
		auto ready = [&]
		{
			REQUIRE(bool(p.wait(Poll::Clock::now())));
			return p.readable(item);
		};
		CHECK_FALSE(ready());
		inbox.connected();
		CHECK(ready());
		CHECK(inbox.started()->has_value());
		CHECK_FALSE(inbox.next()->has_value());
		CHECK_FALSE(ready());

		inbox.push(1, 6);
		inbox.push(2, 6);
		inbox.push(3, 3);
		inbox.push(4, 1);
		inbox.push(5, 11);
		auto stats = inbox.stats();
		CHECK(stats.items == 2);
		CHECK(stats.bytes == 4);
		CHECK(stats.peak_bytes == 9);
		CHECK(stats.dropped_items == 3);
		CHECK(stats.dropped_bytes == 23);
		CHECK(ready());
		CHECK(**inbox.next() == 3);
		CHECK(ready());
		CHECK(**inbox.next() == 4);
		CHECK_FALSE(ready());

		inbox.push(6, 2);
		inbox.fail(Error{Errc::io, "end"});
		CHECK(ready());
		CHECK(**inbox.next() == 6);
		CHECK(ready());
		CHECK_FALSE(bool(inbox.next()));
	}

	TEST_CASE("failure before startup wakes and does not report readiness")
	{
		auto wake = Wake::open();
		REQUIRE(bool(wake));
		Inbox<int> inbox(std::move(*wake), 1, 8);
		inbox.fail(Error{Errc::io, "failed"});
		CHECK_FALSE(bool(inbox.started()));
		CHECK_FALSE(bool(inbox.next()));
	}
} // namespace
