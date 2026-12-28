#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>
#include <doctest/doctest.h>

import retinue.wf.stock;
import retinue.player.archive;

namespace
{
	using namespace retinue;
	using namespace retinue::wf;
	using namespace std::chrono_literals;
	constexpr auto inventory =
		R"({"LastInventorySync":{"$oid":"sync"},"Recipes":[],"PlayerLevel":18,"future":{"x":1}})";

	struct Session
	{
		session::ProcessId process;
		Clock::time_point now = Clock::now();
		static session::ProcessId self()
		{
			auto process = session::identify(::getpid());
			REQUIRE(bool(process));
			return *process;
		}
		Session() : process(self()) {}

		warframe::responses::Sample response(std::string body = inventory) const
		{
			return {process, {std::make_shared<std::string const>(std::move(body)), true, true}, now,
				std::chrono::system_clock::now(), 1};
		}
		NativeRead native(unsigned count = 3) const
		{
			warframe::player::Inventory data{"sync", {{"part", count}}, {}, {}};
			data.pending.emplace("job", warframe::player::Job{"blueprint", 1234, "target", "", ""});
			return {process, now, now + 1ms, std::chrono::system_clock::now(), std::move(data)};
		}
	};

	auto decode(Publication const& publication)
	{
		auto& value = publication.body;
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
			yyjson_read(value.data(), value.size(), 0), yyjson_doc_free);
		REQUIRE(bool(doc));
		return doc;
	}

	TEST_CASE("Only complete stack collections survive a handoff, then native observations replace them")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		for (auto incomplete :
			{inventory, R"({"LastInventorySync":"sync","MiscItems":[{"ItemType":"a"}],"Recipes":[]})",
				R"({"LastInventorySync":"sync","MiscItems":[],"Recipes":[{"ItemType":"b","ItemCount":-1}]})"})
		{
			REQUIRE(stream->accept(game.response(incomplete), "") == Change::published);
			CHECK_FALSE(bool(stream->latest().stock));
		}
		auto valid = R"({"LastInventorySync":"sync","MiscItems":[],"Recipes":[{"ItemType":"b","ItemCount":2}]})";
		REQUIRE(stream->accept(game.response(valid), "") == Change::published);
		auto saved = stream->latest().checkpoint();
		REQUIRE(bool(saved));
		auto restored = InventoryStream::start(game.process, 2, *saved);
		REQUIRE(bool(restored));
		auto http = restored->latest().stock;
		REQUIRE(bool(http));
		CHECK(http->items.empty());
		CHECK(http->recipes == warframe::player::Inventory::Stacks{{"b", 2}});
		REQUIRE(restored->accept(game.native()) == Change::published);
		REQUIRE(bool(restored->latest().stock));
		CHECK(restored->latest().stock->items == warframe::player::Inventory::Stacks{{"part", 3}});
		CHECK(restored->latest().stock->recipes.empty());
		CHECK(http->recipes.size() == 1);
	}

	TEST_CASE("inventory retains typed native fields, raw extensions and observation identity")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 2);
		REQUIRE(bool(stream));
		REQUIRE(stream->accept(game.native()) == Change::unrelated);
		auto first = game.response(std::string(R"({"reply":[{"InventoryJSON":)") + inventory + "}]}");
		REQUIRE(stream->accept(first, "player") == Change::published);
		REQUIRE(stream->accept(game.response(), "player") == Change::repeated);
		game.now += 10ms;
		REQUIRE(stream->accept(game.native()) == Change::published);
		REQUIRE(stream->accept(game.native()) == Change::repeated);
		auto pair = stream->latest();
		REQUIRE(bool(pair.baseline));
		REQUIRE(bool(pair.native));
		auto a = decode(*pair.baseline);
		auto* full = yyjson_doc_get_root(a.get());
		CHECK(yyjson_get_uint(yyjson_ptr_get(full, "/raw/future/x")) == 1);
		CHECK(yyjson_get_uint(yyjson_ptr_get(full, "/profile/player_level")) == 18);
		CHECK(yyjson_equals_str(yyjson_ptr_get(full, "/profile/player_name"), "player"));
		CHECK(pair.native == 2);
		REQUIRE(bool(pair.native_source));
		auto native = decode({player::archive::unpack(*pair.native_source), pair.native});
		auto* value = yyjson_doc_get_root(native.get());
		CHECK(yyjson_get_uint(yyjson_ptr_get(value, "/observation/baseline")) == 1);
		CHECK(yyjson_get_uint(yyjson_ptr_get(value, "/observation/sequence")) == 2);
		CHECK(yyjson_get_uint(yyjson_ptr_get(value, "/fields/MiscItems/0/ItemCount")) == 3);
		CHECK(pair.stock->pending.at("job").recipe == "blueprint");
		CHECK(pair.stock->items.at("part") == 3);
		CHECK(pair.stock->recipes.empty());
		CHECK(pair.stock->sync == "sync");
		CHECK(pair.baseline->sequence == 1);
	}

	TEST_CASE("inventory archives retain player extensions but exclude credentials before handoff")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		REQUIRE(stream->accept(game.response(R"({
        "LastInventorySync":{"$oid":"sync"},"Recipes":[],"VoidTokens":8,
        "Auth_Token":"never-store","future":[{"Cookie":"never-store","x":7}],
        "config":"{\"accessToken\":\"never-store\",\"lvl\":4}",
        "header":"bearer never-store","url":"https://example.invalid/a?api_key=never-store"
    })"),
					"Pilot") == Change::published);
		auto pair = stream->latest();
		auto plain = player::archive::unpack(pair.baseline->packed);
		CHECK(plain == pair.baseline->body);
		CHECK_FALSE(plain.contains("never-store"));
		auto saved = pair.checkpoint();
		REQUIRE(bool(saved));
		CHECK_FALSE(saved->contains("never-store"));
		auto doc = decode(*pair.baseline);
		auto* root = yyjson_doc_get_root(doc.get());
		CHECK(yyjson_get_uint(yyjson_ptr_get(root, "/raw/future/0/x")) == 7);
		CHECK(yyjson_get_uint(yyjson_ptr_get(root, "/raw/VoidTokens")) == 8);
		CHECK(yyjson_equals_str(yyjson_ptr_get(root, "/raw/config"), R"({"lvl":4})"));
		CHECK(player::archive::unpack(pair.baseline->packed + "junk").empty());
		CHECK(player::archive::unpack("\xff\xff\xff\xff!").empty());
	}

	TEST_CASE("inventory rejects foreign, invalid and oversized observations without losing the last pair")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		auto encoded = R"({"InventoryJSON":"{\"LastInventorySync\":\"sync\",\"MiscItems\":[]}"})";
		REQUIRE(stream->accept(game.response(encoded), "") == Change::published);
		REQUIRE(stream->accept(game.native()) == Change::published);
		auto known = stream->latest();
		SUBCASE("partial body")
		{
			CHECK_FALSE(bool(stream->accept(game.response(R"({"LastInventorySync":"sync"})"), "")));
		}
		SUBCASE("not a daemon sync key")
		{
			CHECK_FALSE(bool(stream->accept(game.response(R"({"LastInventorySync":123,"XPInfo":[]})"), "")));
		}
		SUBCASE("larger than observation limit")
		{
			auto body = R"({"LastInventorySync":"new","Suits":[],"other":")" +
			            std::string(warframe::responses::max_body, 'a') + R"("})";
			CHECK_FALSE(bool(stream->accept(game.response(std::move(body)), "")));
		}
		SUBCASE("stale lifetime")
		{
			game.process.started++;
			CHECK_FALSE(bool(stream->accept(game.native())));
			CHECK_FALSE(bool(stream->accept(game.response(), "")));
		}
		SUBCASE("mismatched sync")
		{
			auto read = game.native(4);
			read.fields.sync = "other";
			CHECK(stream->accept(std::move(read)) == Change::unrelated);
		}
		SUBCASE("overlaps baseline")
		{
			auto read = game.native(4);
			read.started -= 1ms;
			CHECK(stream->accept(std::move(read)) == Change::unrelated);
		}
		CHECK(stream->latest().baseline == known.baseline);
		CHECK(stream->latest().native == known.native);
	}

	TEST_CASE("typed stock chunks preserve equipment, profile, mod slots and acknowledgement dependencies")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		std::string payload = R"({
        "LastInventorySync":"sync","Recipes":[],"MiscItems":[],
        "PlayerLevel":18,"PremiumCredits":0,
        "Suits":[{"ItemId":{"$oid":"a"},"ItemType":"suit","XP":4,"Polarized":2,
            "Polarity":[{"Slot":6,"Value":"AP_ANY"}],
            "ArchonCrystalUpgrades":[{"UpgradeType":"/shard"}],
            "Configs":[{"Name":"One","Upgrades":[null,{"$oid":"m"},"/definition"]}]}],
        "RawUpgrades":[{"ItemType":"/mod","ItemCount":4}],
        "Upgrades":[{"ItemId":{"$oid":"m"},"ItemType":"/mod","UpgradeFingerprint":"{\"lvl\":3}"},
            {"ItemId":"n","ItemType":"/mod","UpgradeFingerprint":{"lvl":3}},
            {"ItemId":"x","ItemType":"/mod","UpgradeFingerprint":"unknown"}],
        "LongGuns":[)";
		for (int i = 0; i < 900; ++i)
		{
			if (i) payload += ',';
			payload += R"({"ItemId":")" + std::to_string(i) + R"(","ItemType":"/gun","Features":512})";
		}
		payload += "]}";
		REQUIRE(stream->accept(game.response(payload), "Pilot") == Change::published);
		StockPublisher cursor;
		auto take = [&]
		{
			auto op = cursor.next(stream->latest());
			REQUIRE(bool(op));
			auto bytes = service::frame(service::Request{17, std::move(*op)});
			REQUIRE(bytes.size() > 4);
			CHECK(bytes.size() <= service::max_frame + 4);
			CHECK(bytes.find("LastInventorySync") == std::string::npos);
			auto decoded = service::request(std::string_view(bytes).substr(4));
			REQUIRE(bool(decoded));
			return std::get<service::ObserveStock>(std::move(decoded->operation));
		};
		auto a = take();
		REQUIRE(a.more);
		REQUIRE(a.has_upgrades);
		REQUIRE(a.upgrades.size() == 3);
		CHECK_FALSE(a.upgrades.at(0).rank.has_value());
		CHECK(a.upgrades.at(1).rank == 0);
		CHECK(a.upgrades.at(1).owned == 4);
		CHECK(a.upgrades.at(2).rank == 3);
		CHECK(a.upgrades.at(2).owned == 2);
		REQUIRE(a.profile.has_value());
		CHECK(a.profile->platinum == 0);
		CHECK(a.profile->name == "Pilot");
		CHECK(a.profile->level == 18);
		REQUIRE(a.instances.size() == 512);
		CHECK(a.has_instances);
		REQUIRE(a.instances.front().configs.size() == 1);
		auto& mods = a.instances.front().configs.front().upgrades;
		REQUIRE(mods.size() == 2);
		CHECK(mods[0].slot == 1);
		CHECK(mods[0].instance == "m");
		CHECK(mods[0].rank == 3);
		CHECK(mods[1].item == "/definition");
		CHECK(a.instances.front().overrides.at(0).slot == 6);
		CHECK(a.instances.front().shards.at(0) == "/shard");
		CHECK_FALSE(cursor.accept({1, 1, false}));
		CHECK_FALSE(cursor.accept({1, 0, true}));
		REQUIRE(cursor.accept({1, 0, false}));
		SUBCASE("replacement mid-upload starts part zero with all gear")
		{
			REQUIRE(stream->accept(game.native()) == Change::published);
			auto replacement = take();
			CHECK(replacement.part == 0);
			CHECK(replacement.sequence == 2);
			CHECK(replacement.has_instances);
			CHECK(replacement.instances.size() == 512);
		}
		SUBCASE("only a final ack allows reusing gear, and only until reconnect")
		{
			auto b = take();
			CHECK_FALSE(b.more);
			CHECK_FALSE(b.has_instances);
			CHECK(b.instances.size() == 389);
			REQUIRE(cursor.accept({1, 1, true}));
			CHECK_FALSE(cursor.next(stream->latest()));
			REQUIRE(stream->accept(game.native()) == Change::published);
			auto update = take();
			CHECK(update.sequence == 2);
			CHECK(update.baseline == 1);
			CHECK(update.equipment.empty());
			CHECK(update.instances.empty());
			CHECK_FALSE(update.has_upgrades);
			CHECK(update.upgrades.empty());
			REQUIRE(update.profile.has_value());
			CHECK(update.profile->pending.at(0) == "blueprint");
			cursor = {};
			auto again = take();
			CHECK(again.has_instances);
			CHECK(again.has_upgrades);
			CHECK(again.upgrades.size() == 3);
			CHECK(again.sequence == 2);
			CHECK(again.baseline == 1);
		}
	}

	TEST_CASE("Saved inventory distinguishes replaced ability slots from unindexed lists")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		auto sample = game.response(R"({
        "LastInventorySync":"sync","MiscItems":[],"Recipes":[],
        "Suits":[{"ItemId":"copy","ItemType":"/frame","Configs":[
            {"AbilityOverride":{"Ability":"/a","Index":0}},
            {"AbilityOverride":["/a","/b"]},
            {"AbilityOverride":{"Ability":"/b","Index":3}},
            {}
        ]}]})");
		REQUIRE(stream->accept(sample, "Pilot") == Change::published);
		auto update = StockPublisher{}.next(stream->latest());
		REQUIRE(bool(update));
		auto& stock = std::get<service::ObserveStock>(*update);
		REQUIRE(stock.has_instances);
		auto restored = service::decode_inventory(service::encode_inventory({1, std::move(stock)}));
		REQUIRE(bool(restored));
		REQUIRE(restored->stock.instances.size() == 1);
		auto& configs = restored->stock.instances.front().configs;
		REQUIRE(configs.size() == 4);
		CHECK(configs[0].abilities == std::vector<std::string>{"/a"});
		CHECK(configs[0].replaced_slot == 0);
		CHECK(configs[1].abilities == std::vector<std::string>{"/a", "/b"});
		CHECK_FALSE(configs[1].replaced_slot.has_value());
		CHECK(configs[2].abilities == std::vector<std::string>{"/b"});
		CHECK(configs[2].replaced_slot == 3);
		CHECK(configs[3].abilities.empty());
		CHECK_FALSE(configs[3].replaced_slot.has_value());
	}

	TEST_CASE("Empty special weapon configurations preserve unrelated gear and config slots after reload")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		auto sample = game.response(R"({
        "LastInventorySync":"sync","MiscItems":[],"Recipes":[],
        "LongGuns":[{"ItemId":"karak","ItemType":"/rifle","Configs":[{},{"Upgrades":["/damage"]}]}],
        "SpecialItems":[{"ItemId":"blade","ItemType":"/blade","Configs":[[],null,{"Name":"Third"}]}]
    })");
		REQUIRE(stream->accept(sample, "Pilot") == Change::published);
		auto saved = stream->latest().checkpoint();
		REQUIRE(bool(saved));
		auto resumed = InventoryStream::start(game.process, 2, *saved);
		REQUIRE(bool(resumed));
		for (auto const& pair : {stream->latest(), resumed->latest()})
		{
			auto update = StockPublisher{}.next(pair);
			REQUIRE(bool(update));
			auto& stock = std::get<service::ObserveStock>(*update);
			REQUIRE(stock.has_instances);
			auto restored = service::decode_inventory(service::encode_inventory({1, std::move(stock)}));
			REQUIRE(bool(restored));
			auto& gear = restored->stock.instances;
			REQUIRE(gear.size() == 2);
			REQUIRE(gear[0].configs.size() == 2);
			REQUIRE(gear[0].configs[1].upgrades.size() == 1);
			CHECK(gear[0].configs[1].upgrades[0].item == "/damage");
			REQUIRE(gear[1].configs.size() == 2);
			CHECK(gear[1].configs[0].index == 0);
			CHECK(gear[1].configs[0].upgrades.empty());
			CHECK(gear[1].configs[1].index == 2);
			CHECK(gear[1].configs[1].name == "Third");
		}
	}

	TEST_CASE("Missing, empty and invalid equipment are distinct observations")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		auto read = [&](std::string fields)
		{
			std::string body = R"({"LastInventorySync":"sync","MiscItems":[],"Recipes":[])";
			REQUIRE(stream->accept(game.response(body + fields + "}"), "Pilot") == Change::published);
			auto pair = stream->latest();
			REQUIRE(bool(pair.baseline));
			REQUIRE(bool(pair.account));
			CHECK(pair.account->gear.empty());
			return pair.account->gear_status;
		};
		CHECK(read("") == GearStatus::unobserved);
		CHECK(read(R"(,"LongGuns":[])") == GearStatus::complete);
		CHECK(read(R"(,"LongGuns":{})") == GearStatus::invalid_collection);
		for (auto bad : {R"([[{}]])", R"([false])", R"({})"})
		{
			std::string fields = R"(,"LongGuns":[{"ItemId":"a","ItemType":"/rifle","Configs":[{}]}],
                "SpecialItems":[{"ItemId":"b","ItemType":"/blade","Configs":)";
			CHECK(read(fields + bad + "}]") == GearStatus::invalid_instance);
		}
	}

	TEST_CASE("An invalid ability replacement withholds the gear projection, not the source")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		for (auto bad :
			{R"({"Ability":"/a"})", R"({"Index":0})", R"({"Ability":"","Index":0})", R"({"Ability":"/a","Index":-1})",
				R"({"Ability":"/a","Index":4})", R"({"Ability":"/a","Index":4294967296})"})
		{
			std::string body = R"({"LastInventorySync":"sync","MiscItems":[],"Recipes":[],
                "Suits":[{"ItemId":"copy","ItemType":"/frame","Configs":[{"AbilityOverride":)";
			body += bad;
			body += "}]}]}";
			REQUIRE(stream->accept(game.response(std::move(body)), "Pilot") == Change::published);
			auto pair = stream->latest();
			REQUIRE(bool(pair.baseline));
			REQUIRE(bool(pair.account));
			CHECK(pair.account->gear_status == GearStatus::invalid_instance);
			CHECK(pair.account->gear.empty());
			CHECK(pair.account->equipment.contains("/frame"));
		}
	}

	TEST_CASE("The gear codec accepts a replaced slot only for one nonempty ability")
	{
		service::GearInstance gear;
		gear.id = "copy";
		gear.item = "/frame";
		gear.collection = "Suits";
		auto& config = gear.configs.emplace_back();
		config.replaced_slot = 0;
		CHECK(service::instance_bytes(gear) == 0);
		config.abilities = {""};
		CHECK(service::instance_bytes(gear) == 0);
		config.abilities = {"/a", "/b"};
		CHECK(service::instance_bytes(gear) == 0);
		config.abilities = {"/a"};
		CHECK(service::instance_bytes(gear) > 0);
		config.replaced_slot = 4;
		CHECK(service::instance_bytes(gear) == 0);
	}

	TEST_CASE("A delayed login revises the profile without replacing gear or inventing a native sample")
	{
		Session game;
		auto stream = InventoryStream::start(game.process, 1);
		REQUIRE(bool(stream));
		auto sample =
			game.response(R"({"LastInventorySync":"sync","MiscItems":[],"Recipes":[],"Suits":[{"ItemType":"/suit"}]})");
		REQUIRE(stream->accept(sample, "") == Change::published);
		StockPublisher cursor;
		auto first = cursor.next(stream->latest());
		REQUIRE(bool(first));
		REQUIRE(cursor.accept({1, 0, true}));
		REQUIRE(stream->identify("Pilot"));
		CHECK_FALSE(stream->identify("Pilot"));
		auto pair = stream->latest();
		CHECK_FALSE(pair.native);
		auto update = cursor.next(pair);
		REQUIRE(bool(update));
		auto& data = std::get<service::ObserveStock>(*update);
		CHECK(data.sequence == 2);
		CHECK(data.baseline == 1);
		CHECK(data.equipment.empty());
		REQUIRE(data.profile.has_value());
		CHECK(data.profile->name == "Pilot");
		auto saved = pair.checkpoint();
		REQUIRE(bool(saved));
		auto resumed = InventoryStream::start(game.process, 2, *saved);
		REQUIRE(bool(resumed));
		REQUIRE(bool(resumed->latest().account));
		CHECK(resumed->latest().account->profile.name == "Pilot");
		REQUIRE(stream->accept(game.native()) == Change::published);
		CHECK(stream->latest().revision() == 3);
	}

	TEST_CASE("replacement resumes only the same game's baseline, never an old native read")
	{
		Session game;
		auto writer = InventoryStream::start(game.process, 23);
		REQUIRE(bool(writer));
		REQUIRE(writer->accept(game.response(), "player") == Change::published);
		REQUIRE(writer->accept(game.native()) == Change::published);
		auto saved = writer->latest().checkpoint();
		REQUIRE(bool(saved));
		REQUIRE(InventoryStream::compatible(*saved));
		CHECK_FALSE(InventoryStream::compatible("{"));
		CHECK_FALSE(InventoryStream::compatible(R"({"sequence":7,"http":"{}"})"));

		auto resumed = InventoryStream::start(game.process, 24, *saved);
		REQUIRE(bool(resumed));
		REQUIRE(bool(resumed->latest().baseline));
		CHECK_FALSE(bool(resumed->latest().native));
		game.now += 1ms;
		CHECK(resumed->accept(game.response(), "player") == Change::repeated);
		REQUIRE(resumed->accept(game.native()) == Change::published);
		auto fresh = resumed->latest();
		REQUIRE(bool(fresh.native));
		CHECK(fresh.native == 3);
		auto doc = decode(*fresh.baseline);
		auto* stamp = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "observation");
		CHECK(yyjson_get_uint(yyjson_obj_get(stamp, "generation")) == 23);
		CHECK(yyjson_get_uint(yyjson_obj_get(stamp, "baseline")) == 1);

		auto foreign = *saved;
		auto pid = std::to_string(game.process.pid);
		auto pos = foreign.find("process_pid");
		REQUIRE(pos != std::string::npos);
		pos = foreign.find(pid, pos);
		REQUIRE(pos != std::string::npos);
		foreign.replace(pos, pid.size(), std::to_string(game.process.pid + 1));
		auto next = InventoryStream::start(game.process, 24, foreign);
		REQUIRE(bool(next));
		CHECK_FALSE(bool(next->latest().baseline));
		CHECK(next->accept(game.native()) == Change::unrelated);
	}
} // namespace
