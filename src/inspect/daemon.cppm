module;
#include <chrono>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

export module retinue.inspect.daemon;
import retinue.tools.output;
import retinue.inspect.output;

export namespace retinue::inspect
{
	struct Daemon
	{
		service::Game game = service::Game::warframe;
		std::string_view action;
		std::string dataset;
		service::WatchPlayer::View view = service::WatchPlayer::View::metadata;
		std::chrono::milliseconds duration{30000};
		unsigned limit = 1000;
	};
} // namespace retinue::inspect

namespace retinue::inspect
{
	namespace
	{
		using namespace std::chrono;
		using tools::Clock;

		auto elapsed(Clock::time_point start)
		{
			return duration_cast<milliseconds>(Clock::now() - start).count();
		}

		template <class T>
		Status read(std::string const& path, tools::Request op)
		{
			auto start = Clock::now();
			auto reply = tools::read<T>(path, std::move(op), start + 35s);
			if (!reply) return std::unexpected(reply.error());
			Record record;
			record.number("request_ms", elapsed(start));
			tools::write(json::Object(record, record.root).object("response"), *reply);
			return record.print();
		}

		Status watch(std::string const& path, tools::Feed feed, Daemon const& options)
		{
			tools::Subscription stream(path, feed, options.view);
			auto start = Clock::now();
			auto end = start + options.duration;
			unsigned count{};
			while (count < options.limit)
			{
				auto value = stream.next(end, true);
				if (!value) return std::unexpected(value.error());
				if (!*value) break;
				Record event;
				event.field("kind", count ? "update" : "initial");
				event.number("observed_after_ms", elapsed(start));
				tools::write(json::Object(event, event.root).object("message"), **value, stream.delta());
				if (auto ok = event.print("event"); !ok) return ok;
				++count;
			}
			if (!count) return fail(Errc::cancelled, "no initial response before deadline");
			Record summary;
			summary.number("duration_ms", elapsed(start));
			summary.number("events", count);
			return summary.print("summary");
		}
	} // namespace

	export Status run(Daemon const& options)
	{
		auto path = service::endpoint();
		if (options.action == "status") return read<service::ServiceStatus>(path, service::ReadService{});
		if (options.action == "get")
		{
			if (options.dataset == "session") return read<service::Session>(path, service::ReadSession{options.game});
			if (options.dataset == "incidents")
				return read<service::Incidents>(path, service::ReadIncidents{options.game});
			if (options.game != service::Game::warframe)
			{
				if (options.dataset == "incident-history")
					return read<service::Incidents>(path, service::ReadIncidents{options.game, true});
				return fail(Errc::invalid, "expected session, incidents or incident-history");
			}
			service::ReadDataset op;
			op.dataset = options.dataset == "incident-history" ? "incidents" : options.dataset;
			return read<service::DatasetPage>(path, std::move(op));
		}
		if (options.game == service::Game::poe2)
		{
			if (options.dataset == "session") return watch(path, tools::Feed::exile, options);
			if (options.dataset == "events") return watch(path, tools::Feed::events, options);
			return fail(Errc::invalid, "expected session or events");
		}
		if (options.game != service::Game::warframe) return fail(Errc::invalid, "no feed for this game");
		if (options.dataset == "player") return watch(path, tools::Feed::player, options);
		if (options.dataset == "calendar") return watch(path, tools::Feed::calendar, options);
		if (options.dataset == "foundry") return watch(path, tools::Feed::foundry, options);
		if (options.dataset == "fissures") return watch(path, tools::Feed::fissures, options);
		if (options.dataset == "notifications") return watch(path, tools::Feed::notifications, options);
		return fail(Errc::invalid, "expected player, notifications, foundry, calendar or fissures");
	}
} // namespace retinue::inspect
