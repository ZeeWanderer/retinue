#include <algorithm>
#include <chrono>
#include <expected>
#include <list>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>
#include <doctest/doctest.h>
import retinue.poe2.companion.host;
import retinue.test.endpoint;

namespace
{
	using namespace retinue;
	using namespace retinue::poe2::companion;
	using namespace std::chrono_literals;

	struct Session
	{
		std::filesystem::path dir, file;
		session::Loaded game{{5, 10}, {}, 0, 0, 0};
		poe2::state::Snapshot snapshot;
		compute::Executor pool{2};
		Time now{Clock::now()};

		Session()
		{
			auto pattern = (std::filesystem::temp_directory_path() / "retinue-reload-XXXXXX").string();
			REQUIRE(::mkdtemp(pattern.data()));
			dir = pattern;
			REQUIRE(std::filesystem::create_directory(dir / "logs"));
			file = dir / "logs/Client.txt";
			game.path = (dir / "game.exe").string();
			snapshot.scene = "in_game";
			snapshot.player.emplace().name = "Tree";
			snapshot.player->level = 1;
			snapshot.player->experience = 0;
			snapshot.social.emplace().local.emplace("Tree", "Account", "Standard");
		}
		~Session()
		{
			std::error_code ec;
			std::filesystem::remove_all(dir, ec);
		}
		void append(std::string_view value)
		{
			std::ofstream(file, std::ios::app) << value;
		}
		Changes read(Client& client, Monitor mode = {.trade = true})
		{
			now += 1s;
			REQUIRE_FALSE(client.follow(pool, now, mode));
			session::Poll poll;
			std::optional<Time> until;
			client.watch(poll, until);
			REQUIRE(poll.wait(Clock::now() + 5s));
			auto changed = client.follow(pool, now, mode);
			REQUIRE(changed);
			return std::move(*changed);
		}
	};

	TEST_CASE("PoE2 handoff accepts independent visibility flags without a game")
	{
		Model model(Workspace{});
		for (bool overlay : {false, true})
			for (bool hud : {false, true})
			{
				Client client({overlay, hud});
				auto json = Handoff::encode(client, model);
				REQUIRE(json);
				auto saved = Handoff::decode(*json);
				REQUIRE(saved);
				CHECK(saved->visibility.overlay == overlay);
				CHECK(saved->visibility.hud == hud);
				CHECK_FALSE(saved->player);
			}
		CHECK_FALSE(Handoff::decode("01"));
		CHECK_FALSE(Handoff::decode(R"({"overlay":false,"hud":1})"));
		CHECK_FALSE(Handoff::decode(R"({"overlay":false,"hud":true,"player":{}})"));
	}

	TEST_CASE("PoE2 replacement carries committed log boundaries and passive interests, not pending input")
	{
		Session s;
		Client old;
		old.observe({s.game, s.snapshot}, 1);
		constexpr auto whisper = "[INFO Client 12] @From Oak: Hi, I would like to buy your Gold Ring in Standard\n";
		constexpr auto away = "[INFO Client 12] : AFK mode is now ON.\n";
		s.append(whisper);
		REQUIRE(s.read(old).entries.empty());
		s.append(whisper);
		s.append("[INFO Client 12] @From Maple: Hi, I would like to buy your ");
		REQUIRE(s.read(old).entries.size() == 1);

		Model model(Workspace{});
		std::string first(64, 'a'), second(64, 'b');
		model.interests.remember(first, {"First", "red"});
		model.interests.remember(second, {"Second", "blue"});
		model.afk.observe(true, "mini", s.now);
		model.afk.dismiss();
		auto json = Handoff::encode(old, model);
		REQUIRE(json);
		CHECK_FALSE(json->contains("Maple"));
		CHECK_FALSE(json->contains(s.dir.string()));
		auto saved = Handoff::decode(*json);
		REQUIRE(saved);
		REQUIRE(saved->player);
		REQUIRE(saved->player->log);
		auto& point = *saved->player;
		CHECK(point.log->reread > 0);
		Client next;
		CHECK(next.resume(point) == Match::waiting);

		SUBCASE("reject a new lifetime or changed character and skip old history")
		{
			SUBCASE("same PID, new process")
			{
				++s.game.process.started;
			}
			SUBCASE("new character")
			{
				s.snapshot.player->name = "New";
			}
			SUBCASE("new league")
			{
				s.snapshot.social->local->league = "Other";
			}
			SUBCASE("login")
			{
				s.snapshot.scene = "login";
			}
			next.observe({s.game, s.snapshot}, 2);
			CHECK(next.resume(point) == Match::changed);
			s.append("Silver Ring in Standard\n");
			s.append(whisper);
			CHECK(s.read(next).entries.empty());
			return;
		}

		next.observe({s.game, poe2::state::Snapshot{}}, 2);
		CHECK(next.resume(point) == Match::waiting);
		next.observe({s.game, s.snapshot}, 3);
		REQUIRE(next.resume(point) == Match::same);
		Model restored(Workspace{});
		restored.files.settings.recap = "mini";
		saved->restore(restored, s.now);
		CHECK(restored.interests.keys == model.interests.keys);
		REQUIRE(restored.interests.labels.contains(second));
		CHECK(restored.interests.labels.find(second)->second.name == "Second");
		CHECK(restored.afk.away);
		CHECK(restored.afk.at(s.now) == Panel::hidden);
		CHECK(restored.sounds.empty());

		SUBCASE("rotation or truncation invalidates the observed extent")
		{
			SUBCASE("new file")
			{
				std::filesystem::rename(s.file, s.dir / "previous");
			}
			SUBCASE("shorter than read extent but longer than line start")
			{
				std::filesystem::resize_file(s.file, point.log->offset - 1);
			}
			if (!std::filesystem::exists(s.file)) s.append(whisper);
			auto after = s.read(next);
			CHECK(after.gap);
			CHECK(after.entries.empty());
			return;
		}

		SUBCASE("reject invalid cursor or search state")
		{
			auto bad = *json;
			auto at = bad.find("\"reread\":");
			REQUIRE(at != std::string::npos);
			bad.insert(at + 9, "99999");
			CHECK_FALSE(Handoff::decode(bad));
			at = json->find(second);
			REQUIRE(at != std::string::npos);
			json->replace(at, second.size(), first);
			CHECK_FALSE(Handoff::decode(*json));
			return;
		}

		s.append("Silver Ring in Standard\n");
		s.append(away);
		s.append(whisper);
		Monitor all{true, true, true};
		auto caught = s.read(next, all);
		REQUIRE(caught.entries.size() == 2);
		CHECK(std::get<Offer>(caught.entries.front()).player == "Maple");
		CHECK(std::get<Offer>(caught.entries.back()).player == "Oak");
		CHECK(s.read(next, all).entries.empty());
	}
	struct AlertSession : test::Endpoint
	{
		Client client;
		Time now = Clock::now();
		std::optional<bool> reported;
		std::optional<Time> until;

		void pump()
		{
			client.advance(now, poll);
			receive();
			for (auto& peer : peers)
			{
				if (peer.closed || !peer.request) continue;
				if (auto report = std::get_if<service::ReportHealth>(&peer.request->operation))
				{
					auto check = std::ranges::find(report->checks, "live_search", &service::Check::name);
					REQUIRE(check != report->checks.end());
					reported = check->passed;
					peer.send(service::Receipt{});
				}
			}
			poll.clear();
			until.reset();
			client.watch(poll, until);
			REQUIRE(poll.wait(Time{}));
		}
	};

	TEST_CASE("only the requested live searches own the bridge, its health and retries")
	{
		Session player;
		using namespace retinue::service;
		AlertSession f;
		auto& client = f.client;
		std::string a(64, 'a'), b(64, 'b');
		client.observe({player.game, player.snapshot}, 1);
		f.next<AttachGame>().send(GameLease{Game::poe2, 4, 5});
		f.next<ObserveExile>().send(Receipt{});
		f.pump();
		client.subscribe({a});
		session::Poll after;
		std::optional<Time> wake;
		client.watch(after, wake);
		REQUIRE(wake);
		CHECK(*wake <= f.now);
		auto& registration = f.next<SetLiveSearches>();
		REQUIRE(registration.as<SetLiveSearches>().keys == std::vector{a});
		SUBCASE("a late rejection never postpones the replacement")
		{
			client.subscribe({b});
			registration.send(std::unexpected(Fault::busy));
			auto& second = f.next<SetLiveSearches>();
			CHECK_FALSE(f.reported.has_value());
			CHECK(second.as<SetLiveSearches>().keys == std::vector{b});
			second.send(LiveSearches{{4, 9}, true, false, {}});
			auto& watch = f.next<WatchLiveSearches>();
			CHECK(watch.as<WatchLiveSearches>().applied == (Cursor{4, 9}));
			CHECK(f.reported == true);
		}
		SUBCASE("a late success after Stop is withdrawn without delivering the old notices")
		{
			client.subscribe({});
			registration.send(LiveSearches{{4, 2}, true, false, {{a, 1}}});
			auto& cancel = f.next<SetLiveSearches>();
			CHECK(cancel.as<SetLiveSearches>().keys.empty());
			CHECK_FALSE(client.alerts().active);
			CHECK(client.alerts().batches.empty());
			CHECK_FALSE(f.reported.has_value());
			cancel.send(LiveSearches{{4, 3}, false, false, {}});
			for (int i = 0; i < 4; ++i) f.pump();
			CHECK_FALSE(f.reported.has_value());
		}
		SUBCASE("Stop retires a real failure and its scheduled retry")
		{
			registration.send(std::unexpected(Fault::provider));
			for (int i = 0; i < 5; ++i) f.pump();
			CHECK(f.reported == false);
			CHECK(f.until == f.now + 5s);
			client.subscribe({});
			f.now += 6s;
			for (int i = 0; i < 5; ++i) f.pump();
			CHECK_FALSE(f.reported.has_value());
			for (auto& p : f.peers)
				if (p.request) CHECK_FALSE(std::holds_alternative<SetLiveSearches>(p.request->operation));
		}
	}
} // namespace
