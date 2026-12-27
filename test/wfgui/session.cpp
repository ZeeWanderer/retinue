#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <doctest/doctest.h>
import retinue.wfgui.domain.session;
import retinue.wfgui.app;
import retinue.artwork;
import retinue.test;
import retinue.test.endpoint;

namespace
{
	using namespace retinue;
	using namespace retinue::service;
	using namespace retinue::wfgui;
	using namespace std::chrono_literals;

	using test::Peer;
	struct Fixture : test::Endpoint
	{
		Desktop local;
		Desktop& client;
		std::unique_ptr<session::Artwork> art;
		Interests interests;
		Time now = Time::clock::now();
		Time const started = now;

		explicit Fixture(Desktop* desktop = nullptr) : client(desktop ? *desktop : local) {}
		void pump()
		{
			client.advance(now, poll, interests, std::chrono::system_clock::time_point{} + (now - started));
			if (art) REQUIRE(art->advance(now, client.data().epoch));
			receive();
			poll.clear();
			client.watch(poll);
			if (art) art->watch(poll);
			REQUIRE(poll.wait(Time{}));
		}
		Peer& attach(std::uint64_t epoch)
		{
			auto& peer = next<AttachDesktop>();
			peer.send(DesktopLease{epoch});
			REQUIRE(&peer == &next<MarketRequest>());
			REQUIRE(std::holds_alternative<ReadMarket>(peer.as<MarketRequest>().action));
			return peer;
		}
		Peer& watch_presence()
		{
			auto& peer = next<AttachDesktop>();
			peer.send(DesktopLease{client.data().epoch});
			REQUIRE(&peer == &next<MarketRequest>());
			auto& action = peer.as<MarketRequest>().action;
			REQUIRE(std::holds_alternative<WatchPresence>(action));
			CHECK(std::get<WatchPresence>(action).applied == Cursor{});
			return peer;
		}
	};

	TEST_CASE("Same-name revisions stay distinct when selecting and confirming removal")
	{
		Fixture f;
		f.attach(31);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		tick();
		p.open("group");
		tick();
		Builds::Group group{"group", 3, "Main", "/rifle", 3, {}};
		group.document = R"({"members":[{"id":"first","name":"Config A"},
            {"id":"other","name":"Config B"},{"id":"last","name":"Config A"}]})";
		f.next<ReadBuilds>().send(Builds{{group}, {}, {31, 1}});
		for (int i = 0; i < 8 && !p.group(); ++i) tick();
		REQUIRE(p.group());
		auto& rows = p.group()->members;
		REQUIRE(rows.size() == 3);
		CHECK(rows.front().name == "1. Config A");
		CHECK(rows[1].name == "Config B");
		CHECK(rows.back().name == "2. Config A");
		CHECK(p.group()->info.document == group.document);
		p.select("first");
		p.edit(BuildEdit::remove_member, "unknown");
		CHECK_FALSE(p.draft());
		p.edit(BuildEdit::remove_member, "last");
		REQUIRE(p.draft());
		CHECK(p.draft()->title == "Remove 2. Config A from Main?");
		CHECK(p.draft()->member == "last");
		CHECK(p.selected() == "first");
	}

	TEST_CASE("Build cards follow the selected snapshot and never change the member being saved")
	{
		Fixture f;
		f.attach(31);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		tick();
		p.open("group");
		tick();
		auto& read = f.next<ReadBuilds>();
		Builds::Group group{"group", 1, "Group", "/frame", 2, {}};
		group.document = R"({"members":[
        {"id":"a","snapshot":{"shard_slots":[],"presentation":{"topology":{"layout_class":"warframe"}},
            "config":{"upgrade_slots":[{"item_type":"/mod","rank":0,"base_drain":4}]}}},
        {"id":"b","snapshot":{"presentation":{"upgrades":[
            {"kind":"arcane","canonical_id":"/arc","name":"Saved","rank":2,"topology_slot":"arcane-1","base_drain":18446744073709551615},
            {"canonical_id":"/other","effects":["Stored effect"]}]}}}]})";
		read.send(Builds{{group}, {}, {31, 1}});
		for (int i = 0; i < 8 && !p.group(); ++i) tick();
		REQUIRE(p.group());
		CHECK(p.group()->members[0].mods[0].cost == 4);
		CHECK(p.group()->members[0].shards.size() == 5);
		CHECK_FALSE(p.group()->members[1].mods[0].cost);
		auto& a = f.next<ReadUpgradeCards>();
		REQUIRE(a.as<ReadUpgradeCards>().keys.size() == 1);
		CHECK(a.as<ReadUpgradeCards>().keys.front().rank == 0);
		CHECK_FALSE(p.busy());
		p.select("b");
		tick();
		auto& b = f.next<ReadUpgradeCards>();
		CHECK(a.closed);
		auto keys = b.as<ReadUpgradeCards>().keys;
		REQUIRE(keys.size() == 2);
		CHECK(keys.front().arcane);
		CHECK_FALSE(keys.back().rank);
		b.send(UpgradeCards{{{keys.front(), "Arcane", "Rare", "Frame", "arc.png", "", 5, "+2", ""}}});
		for (int i = 0; i < 8 && !p.cards(); ++i) tick();
		REQUIRE(p.cards());
		auto& mods = p.group()->members[1].mods;
		CHECK(p.decorate(mods[0]).effects == "+2");
		CHECK(p.decorate(mods[1]).effects == "Stored effect");
		CHECK(mods[0].name == "Saved");
		CHECK(p.group()->info.document == group.document);
		p.advance(f.client, f.now, false);
		CHECK_FALSE(p.cards());
	}

	TEST_CASE("Saved members preserve source layout and apply planned swaps to empty slots too")
	{
		Fixture f;
		f.attach(31);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		tick();
		p.open("g");
		tick();
		Builds::Group group{"g", 3, "Frame", "/frame", 1, {}};
		group.document = R"({
        "baseline":{"class":"warframe","instance_id":"base","effective_polarities":[
            {"slot_id":"mod-1","polarity":1},{"slot_id":"mod-2","polarity":"none"}],
            "topology":{"regions":[{"id":"mods","slots":[
                {"id":"mod-1","role":"mod","player_index":7},
                {"id":"mod-2","role":"mod","player_index":6}]}]}},
        "members":[{"id":"a","snapshot":{
            "shard_slots":[{"index":3,"upgrade":{"UpgradeType":"/Heat"}},"/Health"],
            "presentation":{"topology":{"layout_class":"warframe","regions":[{"slots":[
                {"id":"aura","role":"aura","player_index":8,"unlocked":true},
                {"id":"mod-1","role":"mod","player_index":7},
                {"id":"arcane-1","role":"arcane","player_index":10,"unlocked":false}]}]},
                "effective_polarities":[{"slot_id":"mod-1","polarity":"naramon"}]},
            "config":{"ability_override":{"Ability":"/Ability"},"upgrade_slots":[
                {"item_type":"/mod","slot":7,"rank":4,"base_drain":-4}]}}}]})";
		f.next<ReadBuilds>().send(Builds{{group}, {}, {31, 1}});
		for (int i = 0; i < 8 && p.busy(); ++i) tick();
		REQUIRE(p.group());
		auto& member = p.group()->members.front();
		REQUIRE(member.shards.size() == 5);
		CHECK(member.shards[0].empty());
		CHECK(member.shards[1] == "/Health");
		CHECK(member.shards[3] == "/Heat");
		CHECK(member.abilities == std::vector<std::string>{"/Ability"});
		auto current = slot_regions(member, p.group()->slots, nullptr);
		REQUIRE(current.size() == 3);
		CHECK(current[0].title == "Special slots");
		CHECK(current[1].cells.front().mod.cost == 8);
		CHECK(current[1].cells.front().polarity == "naramon");
		CHECK(current[2].cells.front().locked);
		FormaPlan plan;
		plan.slots = {{"mod-2", "none", "madurai"}, {"mod-1", "madurai", "umbral"}};
		plan.operations = {{"mod-1", "mod-2", "none"}, {"mod-1", "", "umbral"}};
		plan.builds = {{"a", 60, 4, {{"mod-1", "mod-2", "madurai", 4}}}};
		auto planned = slot_regions(member, p.group()->slots, &plan);
		REQUIRE(planned.size() == 1);
		auto& cells = planned.front().cells;
		REQUIRE(cells.size() == 2);
		CHECK(cells[0].mod.name.empty());
		CHECK(cells[0].polarity == "umbral");
		CHECK(cells[1].polarity == "madurai");
		CHECK(cells[1].mod.cost == 4);
		CHECK(cells[1].mod.item == "/mod");
		CHECK(member.mods.front().slot == "mod-1");
		CHECK(p.group()->slots.front().polarity == "madurai");
		CHECK(p.group()->info.document == group.document);
	}

	TEST_CASE("Stats follow the saved member, bound effect inputs, and compare without a second read")
	{
		Fixture f;
		f.attach(31);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		auto finish = [&]
		{
			for (int i = 0; i < 8 && p.busy(); ++i) tick();
			REQUIRE_FALSE(p.busy());
		};
		tick();
		p.open("g");
		tick();
		Builds::Group group{"g", 7, "Sidearm", "/gun", 2, {}};
		group.document = R"({"members":[
        {"id":"a","snapshot":{"shard_slots":[],"presentation":{"topology":{"layout_class":"secondary"}}}},
        {"id":"b","snapshot":{"presentation":{"topology":{"layout_class":"secondary"}}}}]})";
		f.next<ReadBuilds>().send(Builds{{group}, {}, {31, 1}});
		finish();
		REQUIRE(p.group());
		REQUIRE(p.group()->baseline.empty());
		CHECK(p.group()->members.front().shards.empty());
		p.display(MemberPage::statistics);
		tick();
		auto& first = f.next<ReadStats>();
		auto& query = first.as<ReadStats>();
		REQUIRE(query.bounds);
		REQUIRE(query.selections.size() == 1);
		CHECK(query.selections.front().role == ReadStats::Role::secondary);
		auto& member = std::get<ReadStats::Member>(query.selections.front().source);
		CHECK(member.id == "a");
		CHECK(member.group.revision == 7);
		BuildStats stats;
		stats.groups.push_back({"g", 7});
		stats.target = "/gun";
		stats.rules = "Example";
		stats.conditions = {
			{"weapon/buff", 3, 1, true}, {"unavailable", 1, 0, false}, {"weapon/lone-gun", 1, 1, true, true}};
		for (unsigned i = 0; i < 4; ++i)
			stats.states.push_back({BuildStats::Mode(i), {{"critical_chance", .25}}, {{1, .25, 200, 120}}});
		first.send(stats);
		finish();
		REQUIRE(p.analysis());
		CHECK_FALSE(p.analysis()->changed(p.armor()));
		p.scenario.set(3);
		p.display(MemberPage::current);
		p.display(MemberPage::statistics);
		CHECK_FALSE(p.busy());
		CHECK(p.scenario() == 3);
		p.armor.set("-3");
		p.statistics();
		CHECK_FALSE(p.busy());
		CHECK_FALSE(p.error().empty());
		p.armor.set("100");
		p.analysis()->counts[0].set("4");
		p.statistics();
		CHECK_FALSE(p.busy());
		CHECK_FALSE(p.error().empty());
		p.analysis()->counts[0].set("3");
		CHECK(p.analysis()->changed(p.armor()));
		p.statistics();
		tick();
		auto& recalc = f.next<ReadStats>();
		REQUIRE(recalc.as<ReadStats>().effects.size() == 1);
		CHECK(recalc.as<ReadStats>().armor == 100);
		CHECK(recalc.as<ReadStats>().effects[0].count == 3);
		stats.conditions[0].selected = 3;
		recalc.send(stats);
		finish();
		REQUIRE(p.analysis());
		CHECK_FALSE(p.analysis()->changed(p.armor()));
		p.statistics();
		tick();
		auto& abandoned = f.next<ReadStats>();
		p.select("b");
		f.pump();
		CHECK(abandoned.closed);
		CHECK_FALSE(p.analysis());
		CHECK(p.page() == MemberPage::current);
		CHECK(p.armor() == "0");
		p.display(MemberPage::statistics);
		tick();
		stats.groups.front().revision = 8;
		f.next<ReadStats>().send(stats);
		finish();
		CHECK_FALSE(p.analysis());
		CHECK_FALSE(p.error().empty());
		p.statistics();
		tick();
		stats.groups.front().revision = 7;
		stats.excluded = {"No reviewed profile for this equipment"};
		stats.states.clear();
		stats.conditions.clear();
		f.next<ReadStats>().send(stats);
		finish();
		REQUIRE(p.analysis());
		CHECK(p.analysis()->result.states.empty());
		CHECK(p.analysis()->result.excluded == stats.excluded);
	}

	TEST_CASE("Direct public build previews match the requested ID and resolve equipment from the desktop catalog")
	{
		Fixture f;
		f.attach(31);
		Arsenal catalog{};
		catalog.cursor = {31, 1};
		catalog.version = "definitions";
		auto& rifle = catalog.items.emplace_back();
		rifle.id = "/rifle";
		rifle.name = "Rifle";
		rifle.category = "Primary";
		rifle.rank_limit = 30;
		f.next<WatchArsenal>().send(catalog);
		f.next<WatchArsenal>();
		REQUIRE(f.client.data().arsenal.value);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		tick();
		p.show(PlannerTab::discover);
		for (unsigned id : {7u, 19u})
		{
			p.inspect(id);
			tick();
			auto& peer = f.next<PreviewBuild>();
			REQUIRE(peer.as<PreviewBuild>().id == id);
			SourceBuilds detail{
				1, {{19, "/rifle", "Name", "Author", "", 5, 3}}, std::string(64, 'a'), "overframe:19", {}};
			detail.member = R"({"id":"overframe:19","name":"Name","snapshot":{"definition_id":"/rifle"}})";
			peer.send(std::move(detail));
			for (int i = 0; i < 8 && p.pending(); ++i) tick();
			REQUIRE_FALSE(p.pending());
			CHECK(bool(p.preview()) == (id == 19));
		}
		REQUIRE(p.preview());
		CHECK(p.discover.item->name == "Rifle");
		p.refresh();
		tick();
		CHECK_FALSE(p.connecting());
		CHECK_FALSE(p.pending());
		CHECK(&p.viewport() == &p.discover.detail);
		p.back();
		CHECK(&p.viewport() == &p.discover.list);
	}

	TEST_CASE("Build previews retain their own committed query and only confirm a compatible destination")
	{
		Fixture f;
		f.attach(31);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		tick();
		auto complete = [&](Peer& peer, Answer result)
		{
			peer.send(std::move(result));
			for (int i = 0; i < 8 && p.busy(); ++i) tick();
			REQUIRE_FALSE(p.busy());
		};
		BuildItem item{"/rifle", "Rifle", "Primary", 0};
		p.browse(PlannerTab::discover, item);
		tick();
		auto& cancelled = f.next<BrowseBuilds>();
		p.advance(f.client, f.now, false);
		f.pump();
		CHECK(cancelled.closed);
		tick();
		auto& first = f.next<BrowseBuilds>();
		REQUIRE(first.as<BrowseBuilds>().definition == item.id);
		CHECK(first.as<BrowseBuilds>().limit == 30);
		SourceBuilds list{41, {{19, item.id, "Name", "Author", "", 5, 3}}, {}, {}, {}};
		complete(first, list);
		p.title.set("edited but not searched");
		p.load_page(30);
		tick();
		auto& second = f.next<BrowseBuilds>();
		CHECK(second.as<BrowseBuilds>().title.empty());
		CHECK(second.as<BrowseBuilds>().offset == 30);
		complete(second, list);
		p.load_page(0);
		tick();
		auto& back = f.next<BrowseBuilds>();
		CHECK(back.as<BrowseBuilds>().title.empty());
		CHECK(back.as<BrowseBuilds>().offset == 0);
		complete(back, list);
		p.load_page(30);
		tick();
		complete(f.next<BrowseBuilds>(), list);
		REQUIRE(p.results());
		auto previous = p.results();
		p.discover.content.set(357);
		auto inspect = [&]
		{
			p.inspect(19);
			tick();
			auto& peer = f.next<PreviewBuild>();
			auto detail = list;
			detail.total = 1;
			detail.member_id = "overframe:19";
			detail.fingerprint = std::string(64, 'a');
			detail.member =
				R"({"id":"overframe:19","name":"Name","snapshot":{"definition_id":"/rifle","metadata":{"description":"Notes"}}})";
			complete(peer, std::move(detail));
			REQUIRE(p.preview());
			CHECK(p.preview()->member.notes == "Notes");
		};
		inspect();
		Builds groups{{{"bad", 2, "Other", "/other", 1, {}}, {"one", 5, "Main", item.id, 2, {}}}};
		p.add(groups);
		REQUIRE(p.draft());
		CHECK(p.draft()->destinations.size() == 1);
		CHECK(p.destination() == "one");
		p.name.set("Unsaved name");
		p.back();
		CHECK_FALSE(p.draft());
		CHECK(p.preview());
		p.back();
		CHECK_FALSE(p.preview());
		CHECK(p.results() == previous);
		CHECK(p.results()->query.offset == 30);
		CHECK(p.discover.content() == 357);
		CHECK(p.title() == "edited but not searched");
		p.show(PlannerTab::equipment);
		CHECK(p.equipment.item->id.empty());
		p.show(PlannerTab::discover);
		CHECK(p.results() == previous);
		inspect();
		p.add(groups);
		p.submit();
		p.submit();
		tick();
		auto& write = f.next<EditBuild>();
		auto& op = write.as<EditBuild>();
		CHECK(op.kind == BuildEdit::put_member);
		CHECK(op.id == "one");
		CHECK(op.revision == 5);
		CHECK(op.document == p.preview()->build.member);
		complete(write, BuildReceipt{"one", 6});
		CHECK(p.saved() == "one");
		CHECK(p.tab() == PlannerTab::discover);
		CHECK(p.preview());
		p.show(PlannerTab::groups);
		tick();
		auto& read = f.next<ReadBuilds>();
		CHECK(read.as<ReadBuilds>().id == "one");
		auto& row = groups.groups.back();
		row.revision = 6;
		row.document = R"({"members":[{"id":"b"},{"id":"overframe:19"}],"options":{"max_forma":0}})";
		complete(read, Builds{{row}, {}, {31, 2}});
		CHECK(p.selected() == "overframe:19");
		CHECK(p.options->budget == "0");
		p.show(PlannerTab::discover);
		p.back();
		CHECK(p.results() == previous);
	}

	TEST_CASE("Overframe identity scopes pages and previews independently of public discovery and Market")
	{
		Fixture f;
		f.attach(31);
		PlanModel p;
		using Scope = PlanModel::Scope;
		using Session = PlanModel::Session;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		auto lease = [&]
		{
			tick();
			f.next<AttachDesktop>().send(DesktopLease{31});
			tick();
			tick();
		};
		tick();
		p.browse(PlannerTab::discover, {"/rifle", "Rifle", "Primary", 0});
		tick();
		auto& page = f.next<BrowseBuilds>();
		CHECK(page.as<BrowseBuilds>().account == 0);
		SourceBuilds data{41, {{30, "/rifle", "Build", "Author", "", 5, 3}}, {}, {}, {}};
		page.send(data);
		lease();
		auto& status = f.next<OverframeSession>();
		CHECK(status.as<OverframeSession>().action == Session::status);
		status.send(OverframeProfile{});
		tick();
		auto before = p.results();
		REQUIRE(before);
		p.connect(Session::sign_in);
		lease();
		auto& login = f.next<OverframeSession>();
		CHECK(login.as<OverframeSession>().action == Session::sign_in);
		login.send(OverframeProfile{13, "Builder"});
		tick();
		REQUIRE(p.profile->account == 13);
		CHECK(p.results() == before);
		CHECK_FALSE(f.client.data().account.value);
		p.use_source(Scope::favorites);
		lease();
		auto& favorites = f.next<BrowseBuilds>();
		CHECK(favorites.as<BrowseBuilds>().scope == Scope::favorites);
		CHECK(favorites.as<BrowseBuilds>().account == 13);
		favorites.send(data);
		tick();
		p.inspect(30);
		lease();
		auto& detail = f.next<PreviewBuild>();
		CHECK(detail.as<PreviewBuild>().account == 13);
		detail.send(std::unexpected(Fault::expired));
		tick();
		CHECK_FALSE(p.results());
		CHECK_FALSE(p.preview());
		CHECK_FALSE(p.profile->account);
		CHECK_FALSE(p.account_error().empty());
		CHECK_FALSE(p.busy());
		p.connect(Session::sign_in);
		lease();
		f.next<OverframeSession>().send(OverframeProfile{98, "Other"});
		tick();
		p.use_source(Scope::mine);
		lease();
		auto& mine = f.next<BrowseBuilds>();
		CHECK(mine.as<BrowseBuilds>().account == 98);
		mine.send(SourceBuilds{});
		tick();
		REQUIRE(p.results());
		CHECK(p.results()->list.rows.empty());
		p.search();
		lease();
		f.next<BrowseBuilds>().send(data);
		tick();
		p.inspect(30);
		lease();
		auto& private_detail = f.next<PreviewBuild>();
		CHECK(private_detail.as<PreviewBuild>().account == 98);
		data.total = 1;
		data.fingerprint = std::string(64, 'a');
		data.member_id = "overframe:30";
		data.member = R"({"id":"overframe:30","name":"Build","snapshot":{"definition_id":"/rifle"}})";
		private_detail.send(std::move(data));
		tick();
		REQUIRE(p.preview());
		p.refresh();
		lease();
		auto& renewed = f.next<OverframeSession>();
		REQUIRE(renewed.as<OverframeSession>().action == Session::status);
		renewed.send(OverframeProfile{99, "New owner"});
		tick();
		CHECK(p.profile->account == 99);
		CHECK_FALSE(p.preview());
		CHECK_FALSE(p.results());
		CHECK(p.scope() == Scope::everyone);
		p.connect(Session::sign_out);
		CHECK_FALSE(p.results());
		lease();
		auto& logout = f.next<OverframeSession>();
		CHECK(logout.as<OverframeSession>().account == 99);
		logout.send(OverframeProfile{});
		tick();
		CHECK_FALSE(p.profile->account);
		p.connect(Session::sign_in);
		lease();
		auto& cancelled = f.next<OverframeSession>();
		p.show(PlannerTab::groups);
		tick();
		f.pump();
		CHECK(cancelled.closed);
		CHECK_FALSE(p.connecting());
	}

	TEST_CASE("Visible demand, refresh and subscription credits follow the current desktop")
	{
		Fixture f;
		auto const& data = f.client.data();
		auto& account = f.attach(31);
		CHECK(data.account.loading);
		CHECK_FALSE(data.account.value);
		account.send(MarketAccount{{31, 1}, {}, {}, {}, {}});
		auto& initial = f.next<WatchArsenal>();
		CHECK(initial.as<WatchArsenal>().applied == Cursor{});
		Arsenal page{};
		page.cursor = {31, 3};
		page.version = "catalog";
		initial.send(std::move(page));
		auto& follow = f.next<WatchArsenal>();
		REQUIRE(data.account.value);
		CHECK(data.account.value->account.empty());
		REQUIRE(data.arsenal.value);
		CHECK_FALSE(data.arsenal.value->observed);
		CHECK_FALSE(data.arsenal.loading);
		CHECK(follow.as<WatchArsenal>().applied == data.arsenal.value->cursor);
		f.client.refresh();
		auto& refreshed = f.next<WatchArsenal>();
		CHECK(follow.closed);
		CHECK(refreshed.as<WatchArsenal>().applied == Cursor{});
		CHECK(data.arsenal.loading);
		CHECK(data.arsenal.value);
		f.interests.activity = true;
		auto& world = f.next<WatchCalendar>();
		auto& fissures = f.next<WatchFissures>();
		f.interests = {false, "vanguard", false};
		auto& vanguard = f.next<ReadRelics>();
		CHECK(world.closed);
		CHECK(fissures.closed);
		CHECK(vanguard.as<ReadRelics>().era == "vanguard");
		CHECK(vanguard.as<ReadRelics>().planner);
		CHECK(vanguard.as<ReadRelics>().include_unowned);
		f.interests.relic_family = "all";
		auto& all = f.next<ReadRelics>();
		CHECK(vanguard.closed);
		CHECK(all.as<ReadRelics>().era == "all");
		f.interests = {false, {}, true};
		f.next<ReadBuilds>().send(Builds{{}, {}, {31, 1}});
		f.pump();
		CHECK(all.closed);
		REQUIRE(data.groups.value);
		CHECK(data.groups.value->groups.empty());
	}

	TEST_CASE("Upgrade demand switches partitions, retaining a ranked baseline across native count updates")
	{
		Fixture f;
		f.attach(77);
		f.interests.appraisal = AppraisalScope::upgrades;
		Arsenal inventory{};
		inventory.version = "v1";
		inventory.cursor = {77, 2};
		inventory.observed = true;
		inventory.upgrades = {77, 1};
		f.next<WatchArsenal>().send(inventory);
		auto& mod = f.next<ReadUpgrades>();
		CHECK_FALSE(mod.as<ReadUpgrades>().arcanes);
		f.interests.arcanes = true;
		auto& arcane = f.next<ReadUpgrades>();
		CHECK(mod.closed);
		CHECK(arcane.as<ReadUpgrades>().arcanes);
		CHECK(arcane.as<ReadUpgrades>().expected == inventory.upgrades);
		arcane.send(UpgradeInventory{inventory.upgrades, true, true, {{"a#0", "a", "Arcane", {}, 2, 0, 5, {"Frame"}}}});
		f.pump();
		auto pin = f.client.data().upgrades.value;
		REQUIRE(pin);
		REQUIRE(pin->items.size() == 1);
		CHECK(pin->items.front().rank == 0);
		CHECK(pin->items.front().equipped_in.at(0) == "Frame");
		++inventory.cursor.revision;
		f.next<WatchArsenal>().send(inventory);
		f.pump();
		CHECK(f.client.data().upgrades.value == pin);
		++inventory.upgrades.revision;
		++inventory.cursor.revision;
		f.next<WatchArsenal>().send(inventory);
		auto& replacement = f.next<ReadUpgrades>();
		CHECK_FALSE(f.client.data().upgrades.value);
		CHECK(replacement.as<ReadUpgrades>().expected == inventory.upgrades);
	}

	TEST_CASE("Collection appraisals follow accepted rows and cannot outlive scope or stock")
	{
		Fixture f;
		f.attach(77);
		f.interests.appraisal = AppraisalScope::stacks;
		Arsenal inventory{};
		inventory.version = "v1";
		inventory.cursor = {77, 2};
		inventory.observed = true;
		inventory.stacks.push_back({"/a", "A", "Components", {}, {}, 1});
		f.next<WatchArsenal>().send(inventory);
		auto& list = f.next<ReadAppraisals>();
		CHECK(list.as<ReadAppraisals>().arsenal == inventory.cursor);
		CHECK(list.as<ReadAppraisals>().focus.empty());
		Appraisals prices{inventory.cursor, AppraisalScope::stacks, {}};
		auto& row = prices.items.emplace_back();
		row.item = "/a";
		row.slug = "a";
		row.ducats = 15;
		list.send(prices);
		f.pump();
		auto& state = f.client.data();
		REQUIRE(state.estimates.contains("/a"));
		f.client.visible_values({"/not-tradable", "/a"});
		f.pump();
		f.now += 150ms;
		auto& quote = f.next<ReadAppraisals>();
		CHECK(quote.as<ReadAppraisals>().focus == "/a");
		row.platinum = 8;
		row.valid_for_ms = 1000;
		row.ducats = 99;
		quote.send(prices);
		f.pump();
		CHECK(state.estimates.at("/a")->platinum == 8);
		CHECK(state.estimates.at("/a")->ducats == 15);
		f.now += 1s;
		row.bid = 5;
		f.next<ReadAppraisals>().send(prices);
		f.pump();
		CHECK(state.estimates.at("/a")->bid == 5);
		CHECK(state.estimates.at("/a")->platinum == 8);
		CHECK(state.estimates.at("/a")->ducats == 15);
		f.now += 1s;
		row.bid.reset();
		f.next<ReadAppraisals>().send(prices);
		f.pump();
		CHECK_FALSE(state.estimates.at("/a")->bid);
		f.now += 1s;
		auto& refresh = f.next<ReadAppraisals>();
		f.interests.appraisal = AppraisalScope::mastery;
		auto& other = f.next<ReadAppraisals>();
		CHECK(refresh.closed);
		CHECK(other.as<ReadAppraisals>().scope == AppraisalScope::mastery);
		CHECK(state.estimates.empty());
		++inventory.cursor.revision;
		f.next<WatchArsenal>().send(inventory);
		f.pump();
		auto& updated = f.next<ReadAppraisals>();
		CHECK(other.closed);
		CHECK(updated.as<ReadAppraisals>().arsenal == inventory.cursor);
		updated.send(prices);
		f.pump();
		CHECK(state.estimates.empty());
	}

	TEST_CASE("Planner waits for accepted cards and retires offscreen and obsolete valuations")
	{
		Fixture f;
		f.attach(31);
		f.interests.relic_family = "all";
		auto& initial = f.next<ReadRelics>();
		CHECK_FALSE(initial.as<ReadRelics>().fetch_prices);
		CHECK(initial.as<ReadRelics>().squad_size == 4);
		auto row = [](std::string path, unsigned ttl)
		{
			RelicSelection::Row item;
			item.name = path + " Relic";
			item.item = path;
			item.family = "lith";
			item.owned = 3;
			item.valid_for_ms = ttl;
			return item;
		};
		RelicSelection base;
		base.planner = base.observed = base.needs_prices = true;
		base.items = {row("a", 0), row("b", 0), row("c", 0), row("d", 30000)};
		initial.send(base);
		f.pump();
		auto& state = f.client.data();
		REQUIRE(state.relics.value);
		auto original = state.relics.value;
		auto none = [&]
		{
			for (auto& p : f.peers)
				if (!p.closed && p.request) CHECK_FALSE(std::holds_alternative<ReadRelics>(p.request->operation));
		};
		f.now += 1s;
		f.pump();
		none();
		f.client.visible_values({"c", "a"});
		f.pump();
		f.now += 99ms;
		f.pump();
		none();
		f.now += 1ms;
		auto& c = f.next<ReadRelics>();
		CHECK(c.as<ReadRelics>().focus == "c");
		CHECK(c.as<ReadRelics>().fetch_prices);
		f.client.visible_values({"d", "b"});
		f.pump();
		CHECK(c.closed);
		f.now += 100ms;
		auto& b = f.next<ReadRelics>();
		CHECK(b.as<ReadRelics>().focus == "b");
		RelicSelection price;
		price.planner = true;
		auto& quoted = price.items.emplace_back(row("b", 20000));
		quoted.owned = 999;
		quoted.platinum = 12;
		b.send(price);
		f.pump();
		CHECK(state.relics.value == original);
		REQUIRE(state.valued.contains("b"));
		CHECK(state.valued.at("b")->owned == 3);
		CHECK(state.valued.at("b")->platinum == 12);
		f.client.visible_values({});
		f.pump();
		f.client.visible_values({"b"});
		f.pump();
		f.now += 1s;
		f.pump();
		none();
		f.now += 19s;
		auto& renewal = f.next<ReadRelics>();
		CHECK(renewal.as<ReadRelics>().focus == "b");
		f.interests.squad_size = 1;
		auto& solo = f.next<ReadRelics>();
		CHECK(renewal.closed);
		CHECK(solo.as<ReadRelics>().squad_size == 1);
		CHECK(solo.as<ReadRelics>().focus.empty());
		CHECK(state.valued.empty());
		solo.send(base);
		f.pump();
		f.client.visible_values({"a", "c"});
		f.pump();
		f.now += 100ms;
		auto& a = f.next<ReadRelics>();
		CHECK(a.as<ReadRelics>().focus == "a");
		CHECK(a.as<ReadRelics>().squad_size == 1);
		a.send(price);
		auto& other = f.next<ReadRelics>();
		CHECK(other.as<ReadRelics>().focus == "c");
		CHECK(state.valued.empty());
		f.interests.relic_family = "vanguard";
		CHECK(f.next<ReadRelics>().as<ReadRelics>().era == "vanguard");
		CHECK(other.closed);
	}

	TEST_CASE("Expired empty books do not starve unpriced visible rows")
	{
		Fixture f;
		f.attach(33).send(MarketAccount{{33, 1}, {}, {}, {}, {}});
		f.interests.relic_family = "all";
		RelicSelection page;
		page.planner = true;
		for (auto id : {"a", "b", "c"})
		{
			auto& row = page.items.emplace_back();
			row.name = row.item = id;
			row.family = "lith";
			row.valid_for_ms = 0;
		}
		f.next<ReadRelics>().send(page);
		f.pump();
		f.client.visible_values({"a", "b", "c"});
		f.pump();
		f.now += 100ms;
		for (auto const& row : page.items)
		{
			auto& request = f.next<ReadRelics>();
			REQUIRE(request.as<ReadRelics>().focus == row.item);
			RelicSelection reply;
			reply.planner = true;
			reply.items.push_back(row);
			reply.items.front().valid_for_ms = 15000;
			f.now += 16s;
			request.send(std::move(reply));
		}
		CHECK(f.next<ReadRelics>().as<ReadRelics>().focus == "a");
	}

	TEST_CASE("Only the accepted, filtered planner grid can ask for a quote")
	{
		auto resources = test::take(Resources::open());
		Preferences prefs({}, 120);
		Workbench w(resources, prefs, nullptr);
		Fixture f(&w.desktop);
		w.resize({1600, 950}, 1, false);
		w.drops(Family::lith);
		f.interests = w.demand();
		f.attach(81);
		RelicSelection page;
		page.planner = page.needs_prices = true;
		for (int i = 60; i >= 1; --i)
		{
			auto& row = page.items.emplace_back();
			row.item = "/id/" + std::to_string(i);
			row.name = "Lith Q" + std::to_string(i) + " Relic";
			row.family = "lith";
			row.valid_for_ms = 0;
			row.refinements.emplace_back(row.item, "Intact", 0, std::nullopt, 30);
		}
		f.next<ReadRelics>().send(std::move(page));
		f.pump();
		auto tree = w.compose();
		compute::Executor pool(3);
		ui::Surface surface({1600, 950});
		auto buffer = test::take(paint::Buffer::allocate({1600, 950}));
		session::Controls controls(w);
		controls.attach(&tree);
		auto present = [&](bool accept)
		{
			w.publish(f.client.data());
			compute::Graph graph;
			auto target = test::take(
				surface.draw(graph, std::move(buffer), test::take(tree.update()), {1600, 950}, resources.fonts));
			auto frame = test::take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [accept](auto const&, auto const&) noexcept { return accept; }) == accept);
			if (accept) controls.presented(surface.input());
			buffer = std::move(frame).release();
			f.pump();
			f.now += 150ms;
			f.pump();
		};
		present(true);
		auto& first = f.next<ReadRelics>();
		CHECK(first.as<ReadRelics>().focus == "/id/1");
		w.collection(Page::relics).edit([](Filter& filter) { filter.search = "Q60"; });
		present(false);
		CHECK_FALSE(first.closed);
		present(true);
		auto& last = f.next<ReadRelics>();
		CHECK(first.closed);
		CHECK(last.as<ReadRelics>().focus == "/id/60");
		w.collection(Page::relics).edit([](Filter& filter) { filter.search = "No matching item"; });
		present(false);
		CHECK_FALSE(last.closed);
		present(true);
		CHECK(last.closed);
	}

	TEST_CASE("Idle subscriptions renew immediately at the accepted cursor without a visible failure")
	{
		Fixture f;
		f.interests.activity = true;
		f.attach(31).send(MarketAccount{{31, 1}, "user", "Tenno", {}, {}});
		auto& presence = f.next<AttachDesktop>();
		presence.send(DesktopLease{31});
		REQUIRE(&f.next<MarketRequest>() == &presence);
		presence.send(MarketPresence{{31, 7}, "user", {}, {}, {}});
		auto const& data = f.client.data();
		Arsenal inventory{};
		inventory.cursor = {31, 3};
		inventory.version = "catalog";
		f.next<WatchArsenal>().send(std::move(inventory));
		f.next<WatchNotifications>().send(Notifications{{31, 4}, Mode::off, {{"all", "all", "all", "all"}}});
		f.next<WatchCalendar>().send(Calendar{{31, 5}, {}});
		f.next<WatchFissures>().send(Fissures{{31, 6}, {}});
		f.pump();
		REQUIRE(data.arsenal.value);
		REQUIRE(data.notifications.value);
		REQUIRE(data.calendar.value);
		REQUIRE(data.fissures.value);
		REQUIRE(data.presence.value);
		auto renew = [&]<class Watch>(auto const& feed)
		{
			auto& old = f.next<Watch>();
			auto page = feed.value;
			REQUIRE(page);
			old.send(std::unexpected(Fault::timeout));
			CHECK(f.next<Watch>().template as<Watch>().applied == page->cursor);
			CHECK(feed.value == page);
			CHECK(feed.error.empty());
			CHECK_FALSE(feed.loading);
		};
		for (unsigned i = 0; i < 2; ++i)
		{
			f.now += 30s;
			renew.operator()<WatchArsenal>(data.arsenal);
			renew.operator()<WatchNotifications>(data.notifications);
			renew.operator()<WatchCalendar>(data.calendar);
			renew.operator()<WatchFissures>(data.fissures);
			REQUIRE(&f.next<MarketRequest>() == &presence);
			auto page = data.presence.value;
			REQUIRE(page);
			presence.send(std::unexpected(Fault::timeout));
			REQUIRE(&f.next<MarketRequest>() == &presence);
			CHECK(std::get<WatchPresence>(presence.as<MarketRequest>().action).applied == page->cursor);
			CHECK(data.presence.value == page);
			CHECK(data.presence.error.empty());
		}
		f.next<WatchFissures>().send(Fissures{{31, 7}, {}});
		CHECK(f.next<WatchFissures>().as<WatchFissures>().applied.revision == 7);
		f.next<WatchCalendar>().send(std::unexpected(Fault::busy));
		f.pump();
		CHECK_FALSE(data.calendar.error.empty());
		f.client.refresh();
		f.next<WatchFissures>().send(std::unexpected(Fault::timeout));
		f.pump();
		CHECK_FALSE(data.fissures.error.empty());
	}

	TEST_CASE("A replacement fissure page with the same cursor can expire sooner")
	{
		Fixture f;
		f.interests.activity = true;
		f.attach(31).send(MarketAccount{{31, 1}, {}, {}, {}, {}});
		Fissures page{{31, 6}, {{"one", "Lith", "Capture", "Hepit (Void)", "A", 3000, false}}};
		f.next<WatchFissures>().send(page);
		auto& old = f.next<WatchFissures>();
		auto const& feed = f.client.data().fissures;
		auto original = feed.value;
		REQUIRE(original);
		f.client.refresh();
		auto& baseline = f.next<WatchFissures>();
		CHECK(old.closed);
		CHECK(baseline.as<WatchFissures>().applied == Cursor{});
		page.items.front().expiry_ms = 1000;
		baseline.send(page);
		auto& follow = f.next<WatchFissures>();
		auto replacement = feed.value;
		REQUIRE(replacement);
		REQUIRE(replacement != original);
		CHECK(replacement->cursor == original->cursor);
		f.now += 999ms;
		f.pump();
		CHECK(feed.value == replacement);
		f.now += 1ms;
		f.pump();
		REQUIRE(feed.value);
		CHECK(feed.value->items.empty());
		CHECK(feed.value->cursor == replacement->cursor);
		CHECK_FALSE(follow.closed);
		CHECK(follow.as<WatchFissures>().applied == replacement->cursor);
	}

	TEST_CASE("Fissure expiry survives a failed watch and a hidden rail without advancing the cursor")
	{
		Fixture f;
		f.interests.activity = true;
		f.attach(31).send(MarketAccount{{31, 1}, {}, {}, {}, {}});
		f.next<WatchFissures>().send(
			Fissures{{31, 6}, {{"later", "Meso", "Survival", "Ani (Void)", "A", 3000, true},
								  {"first", "Lith", "Capture", "Hepit (Void)", "B", 1000, false}}});
		auto& follow = f.next<WatchFissures>();
		auto const& feed = f.client.data().fissures;
		auto original = feed.value;
		REQUIRE(original);
		CHECK(follow.as<WatchFissures>().applied == original->cursor);
		follow.send(std::unexpected(Fault::provider));
		f.now += 999ms;
		f.pump();
		REQUIRE_FALSE(feed.error.empty());
		CHECK(feed.value == original);
		f.now += 1ms;
		f.pump();
		REQUIRE(feed.value);
		REQUIRE(feed.value->items.size() == 1);
		CHECK(feed.value->items.front().id == "later");
		CHECK(feed.value->cursor == original->cursor);
		CHECK(original->items.size() == 2);
		CHECK_FALSE(feed.error.empty());
		f.interests.activity = false;
		f.pump();
		f.now += 2s;
		f.pump();
		CHECK(feed.value->items.size() == 1);
		f.interests.activity = true;
		auto& baseline = f.next<WatchFissures>();
		CHECK(baseline.as<WatchFissures>().applied == Cursor{});
		REQUIRE(feed.value);
		CHECK(feed.value->items.empty());
		baseline.send(Fissures{{31, 7}, {{"new", "Neo", "Spy", "Bode (Ceres)", "C", 5000, false}}});
		CHECK(f.next<WatchFissures>().as<WatchFissures>().applied.revision == 7);
		CHECK(feed.error.empty());
		REQUIRE(feed.value->items.size() == 1);
		CHECK(feed.value->items.front().id == "new");
	}

	TEST_CASE("Desktop lease loss keeps only public events and reconnects with fresh baselines")
	{
		Fixture f;
		f.interests.activity = true;
		auto& lease = f.attach(31);
		lease.send(MarketAccount{{31, 1}, {}, {}, {}, {}});
		f.next<WatchNotifications>().send(Notifications{{31, 4}, Mode::session, {{"all", "all", "all", "all"}}});
		f.next<WatchCalendar>().send(Calendar{{31, 5}, {{"earth", "cycle", "Earth", "day", {}, 0, 60000}}});
		f.next<WatchFissures>().send(Fissures{{31, 6}, {{"one", "Lith", "Capture", "Hepit (Void)", "A", 50, false}}});
		f.pump();
		auto const& data = f.client.data();
		auto calendar = data.calendar.value;
		auto fissures = data.fissures.value;
		REQUIRE(calendar);
		REQUIRE(fissures);
		REQUIRE(data.notifications.value);
		REQUIRE(data.account.value);
		lease.drop();
		f.pump();
		f.pump();
		REQUIRE_FALSE(data.epoch);
		CHECK_FALSE(data.disconnected.empty());
		CHECK_FALSE(data.notifications.value);
		CHECK_FALSE(data.account.value);
		CHECK(data.calendar.value == calendar);
		CHECK(data.fissures.value == fissures);
		CHECK_FALSE(data.fissures.loading);
		f.now += 50ms;
		f.pump();
		REQUIRE(data.fissures.value);
		CHECK(data.fissures.value->items.empty());
		CHECK_FALSE(data.epoch);
		f.now += 100ms;
		f.attach(32);
		auto& events = f.next<WatchCalendar>();
		auto& missions = f.next<WatchFissures>();
		CHECK(events.as<WatchCalendar>().applied == Cursor{});
		CHECK(missions.as<WatchFissures>().applied == Cursor{});
		CHECK(data.calendar.value == calendar);
		CHECK(data.calendar.loading);
		events.send(Calendar{{32, 1}, {}});
		missions.send(Fissures{{32, 2}, {}});
		f.pump();
		CHECK(data.disconnected.empty());
		REQUIRE(data.calendar.value);
		REQUIRE(data.fissures.value);
		CHECK(data.calendar.value->cursor.epoch == 32);
		CHECK(data.calendar.value->items.empty());
		CHECK(data.fissures.value->cursor.epoch == 32);
		CHECK_FALSE(data.calendar.loading);
		CHECK_FALSE(data.fissures.loading);
	}

	TEST_CASE("Notification changes supersede stale watches and resume from the accepted revision")
	{
		Fixture f;
		f.attach(31);
		Notifications page{{31, 4}, Mode::off, {{"any", "any", "any", "any"}}};
		f.next<WatchNotifications>().send(page);
		auto& prior = f.next<WatchNotifications>();
		CHECK_FALSE(f.client.notifications({"edit", 1, Mode::session}));
		REQUIRE(f.client.notifications({"edit", 4, Mode::session}));
		auto& write = f.next<SetNotifications>();
		CHECK(prior.closed);
		CHECK(f.client.data().notification_pending);
		page.cursor.revision = 5;
		page.mode = Mode::session;
		write.send(page);
		auto& next = f.next<WatchNotifications>();
		CHECK(next.as<WatchNotifications>().applied == page.cursor);
		CHECK_FALSE(f.client.data().notification_pending);
		CHECK(f.client.data().notifications.value->mode == Mode::session);
	}

	TEST_CASE("The three-state chooser commits only a confirmed change and keeps displayed difficulty independent")
	{
		auto art = test::take(Resources::open());
		Preferences prefs({}, 120);
		Workbench w(art, prefs, nullptr);
		w.resize({1440, 850}, 1, false);
		Fixture f(&w.desktop);
		f.attach(31);
		ui::Rect bell{1220, 244, 79, 26};
		auto open = [&]
		{
			w.open_alert(bell, AlertField::lifetime);
		};
		open();
		CHECK_FALSE(w.capture_keyboard());
		Notifications page{{31, 4}, Mode::session, {{"all", "Capture", "all", "lith"}}};
		f.next<WatchNotifications>().send(page);
		f.next<WatchNotifications>();
		w.publish(f.client.data());
		w.difficulty.set(Difficulty::normal);
		using enum session::Key::Code;
		open();
		REQUIRE(w.capture_keyboard());
		w.alert_key({up, 0, "", true});
		w.alert_key({escape, 0, "", true});
		CHECK_FALSE(w.capture_keyboard());
		CHECK_FALSE(f.client.data().notification_pending);
		open();
		w.choose_alert(1);
		CHECK_FALSE(f.client.data().notification_pending);
		open();
		w.alert_key({down, 0, "", true});
		w.alert_key({enter, 0, "", true});
		REQUIRE(w.policy_busy());
		open();
		CHECK_FALSE(w.capture_keyboard());
		auto& update = f.next<SetNotifications>();
		auto& change = update.as<SetNotifications>();
		CHECK(change.mode == Mode::persistent);
		CHECK(change.expected == 4);
		CHECK(change.filters.empty());
		page.cursor.revision = 5;
		page.mode = Mode::persistent;
		update.send(page);
		f.next<WatchNotifications>();
		w.publish(f.client.data());
		REQUIRE_FALSE(w.policy_busy());
		CHECK(w.difficulty() == Difficulty::normal);

		w.remove_rule(0);
		CHECK_FALSE(w.rules());
		w.add_rule();
		REQUIRE(w.rules());
		open();
		CHECK_FALSE(w.capture_keyboard());
		w.open_alert(bell, AlertField::path, 1);
		REQUIRE(w.capture_keyboard());
		w.choose_alert(2);
		REQUIRE(w.rule_rows().size() == 2);
		CHECK(w.rule_rows()[1].steel_path == "steelPath");
		CHECK_FALSE(f.client.data().notification_pending);
		w.apply_rules();
		auto& save = f.next<SetNotifications>();
		auto& request = save.as<SetNotifications>();
		CHECK(request.mode == Mode::persistent);
		CHECK(request.expected == 5);
		CHECK(request.filters == w.rule_rows());
		CHECK(request.filters.front() == page.filters.front());
		page.filters = request.filters;
		page.cursor.revision = 6;
		save.send(page);
		auto& watch = f.next<WatchNotifications>();
		w.publish(f.client.data());
		CHECK_FALSE(w.rules());
		w.remove_rule(0);
		w.open_alert(bell, AlertField::location, 0);
		REQUIRE(w.capture_keyboard());
		w.alert_key({end, 0, "", true});
		auto& choice = std::get<AlertChoice>(w.menu()->subject);
		CHECK(choice.highlight() == choice.options.size() - 1);
		CHECK(choice.options[choice.highlight()] == "Zariman");
		page.cursor.revision = 7;
		page.mode = Mode::off;
		watch.send(page);
		f.next<WatchNotifications>();
		w.publish(f.client.data());
		CHECK_FALSE(w.capture_keyboard());
		CHECK_FALSE(w.rules());
		CHECK_FALSE(w.banner().empty());
		CHECK_FALSE(f.client.data().notification_pending);
	}

	TEST_CASE("Storage measurement follows Settings; confirmed removal is a one-shot request")
	{
		Fixture f;
		f.attach(42);
		auto const& state = f.client.data();
		f.interests.storage = true;
		auto& usage = f.next<ArtworkCache>();
		CHECK(usage.as<ArtworkCache>().action == ArtworkCache::Action::measure);
		CHECK(usage.as<ArtworkCache>().epoch == 42);
		CHECK(usage.as<ArtworkCache>().game == Game::warframe);
		usage.send(ArtworkUsage{42, 4, 16384, {}, Game::warframe});
		f.pump();
		auto reviewed = state.storage.value;
		REQUIRE(reviewed);
		f.client.refresh_storage();
		CHECK_FALSE(f.client.clear_artwork(reviewed));
		f.next<ArtworkCache>().send(ArtworkUsage{42, 3, 8192, {}, Game::warframe});
		f.pump();
		CHECK_FALSE(f.client.clear_artwork(reviewed));
		REQUIRE(f.client.clear_artwork(state.storage.value));
		CHECK_FALSE(f.client.clear_artwork(state.storage.value));
		auto& clear = f.next<ArtworkCache>();
		CHECK(clear.as<ArtworkCache>().action == ArtworkCache::Action::clear);
		CHECK(clear.as<ArtworkCache>().epoch == 42);
		CHECK(clear.as<ArtworkCache>().game == Game::warframe);
		f.client.refresh();
		f.pump();
		CHECK_FALSE(clear.closed);
		clear.send(ArtworkUsage{42, 0, 0, 8192, Game::warframe});
		f.pump();
		REQUIRE(state.storage.value);
		CHECK(state.storage.value->cleared_bytes == 8192);
		CHECK_FALSE(f.client.clear_artwork(state.storage.value));
		f.interests.storage = false;
		f.pump();
		CHECK_FALSE(state.storage.value);
		f.interests.storage = true;
		auto& cancelled = f.next<ArtworkCache>();
		f.interests.storage = false;
		f.pump();
		CHECK(cancelled.closed);
		f.interests.storage = true;
		f.next<ArtworkCache>().send(ArtworkUsage{42, 3, 8192, {}, Game::warframe});
		f.pump();
		REQUIRE(f.client.clear_artwork(state.storage.value));
		auto& interrupted = f.next<ArtworkCache>();
		SUBCASE("leave Settings after accepting clear")
		{
			f.interests.storage = false;
			f.pump();
			CHECK_FALSE(interrupted.closed);
		}
		SUBCASE("remain visible") {}
		interrupted.drop();
		f.pump();
		CHECK_FALSE(state.storage.value);
		f.interests.storage = true;
		auto& retry = f.next<ArtworkCache>();
		CHECK(retry.as<ArtworkCache>().action == ArtworkCache::Action::measure);
		retry.send(ArtworkUsage{42, 2, 1024, {}, Game::warframe});
		f.pump();
		REQUIRE(state.storage.value);
		CHECK_FALSE(state.storage.error.empty());
		f.client.refresh_storage();
		f.next<ArtworkCache>().send(ArtworkUsage{42, 3, 1024, {}, Game::poe2});
		f.pump();
		CHECK_FALSE(state.storage.value);
		CHECK_FALSE(state.storage.error.empty());
	}

	TEST_CASE("A source cleared before decode is re-resolved once and only while pinned")
	{
		compute::Executor executor(2);
		Fixture f;
		f.attach(42);
		static unsigned skipped;
		skipped = 0;
		f.art = test::take(session::Artwork::open(executor, [](Error const&) { ++skipped; }));
		auto file = std::filesystem::path(TEST_ART) / "warframe/platinum.png";
		auto length = std::filesystem::file_size(file);
		ImageObject missing{std::string(f.directory) + "/missing", TEST_ICON_DIGEST, length, false};
		auto until = Time::clock::now() + 5s;
		auto wait = [&]
		{
			session::Poll media;
			f.art->watch(media);
			REQUIRE(media.wait(until));
			REQUIRE(Time::clock::now() < until);
			f.pump();
		};
		auto start = [&]() -> Peer&
		{
			f.next<ReadImage>().send(missing);
			for (;;)
			{
				wait();
				for (auto& retry : f.peers)
				{
					if (retry.closed || !retry.request || !std::holds_alternative<ReadImage>(retry.request->operation))
						continue;
					CHECK(retry.as<ReadImage>().name == "test.png");
					CHECK(retry.as<ReadImage>().source == ImageSource::wf_catalog);
					return retry;
				}
			}
		};
		auto pinned = f.art->resource(ImageSource::wf_catalog, "test.png")->resolve(12);
		start().send(ImageObject{file, TEST_ICON_DIGEST, length, false});
		while (f.art->pending()) wait();
		REQUIRE((*pinned)());
		CHECK(skipped == 0);
		pinned.reset();
		f.pump();
		pinned = f.art->resource(ImageSource::wf_catalog, "test.png")->resolve(12);
		auto& cancelled = start();
		pinned.reset();
		f.pump();
		CHECK(cancelled.closed);
		CHECK_FALSE(f.art->pending());
		for (bool changed : {true, false})
		{
			pinned = f.art->resource(ImageSource::wf_catalog, "test.png")->resolve(12);
			auto unavailable = missing;
			if (changed) unavailable.digest = std::string(64, '0');
			start().send(unavailable);
			while (f.art->pending()) wait();
			CHECK_FALSE((*pinned)());
			CHECK(skipped == (changed ? 1u : 2u));
			if (!changed)
			{
				f.art->refresh();
				auto& retry = f.next<ReadImage>();
				REQUIRE(retry.as<ReadImage>().refresh);
				retry.send(ImageObject{file, TEST_ICON_DIGEST, length, false});
				while (f.art->pending()) wait();
				CHECK((*pinned)());
				CHECK(skipped == 2);
			}
			pinned.reset();
			f.pump();
		}
	}

	TEST_CASE("Local thumbnail cleanup is independent of a disconnected service")
	{
		compute::Executor executor(2);
		Fixture f;
		auto cache = f.directory + "/thumbnails";
		f.client.thumbnails(executor, cache);
		auto& primary = f.attach(42);
		f.art = test::take(session::Artwork::open(executor, {}, cache));
		auto pin = f.art->resource(ImageSource::wf_catalog, "sample.png")->resolve(16);
		auto file = std::filesystem::path(TEST_ART) / "warframe/platinum.png";
		f.next<ReadImage>().send(ImageObject{file, TEST_ICON_DIGEST, std::filesystem::file_size(file), false});
		auto until = Time::clock::now() + 5s;
		while (f.art->pending())
		{
			f.pump();
			if (!f.art->pending()) break;
			session::Poll media;
			f.art->watch(media);
			REQUIRE(media.wait(until));
			REQUIRE(Time::clock::now() < until);
		}
		REQUIRE((*pin)());
		auto const& state = f.client.data();
		primary.drop();
		f.pump();
		REQUIRE_FALSE(state.epoch);
		f.interests.storage = true;
		auto measure = [&]
		{
			f.pump();
			while (state.thumbnails.loading)
			{
				session::Poll poll;
				f.client.watch(poll);
				REQUIRE(poll.wait(until));
				REQUIRE(Time::clock::now() < until);
				f.pump();
			}
			REQUIRE(state.thumbnails.value);
		};
		measure();
		auto old = state.thumbnails.value;
		REQUIRE(old->files == 1);
		REQUIRE(old->bytes > 0);
		f.client.refresh_storage();
		CHECK_FALSE(f.client.clear_artwork(old));
		measure();
		REQUIRE(f.client.clear_artwork(state.thumbnails.value));
		CHECK_FALSE(f.client.clear_artwork(state.thumbnails.value));
		measure();
		CHECK(state.thumbnails.value->files == 0);
		CHECK(state.thumbnails.value->cleared_bytes == old->bytes);
		CHECK_FALSE(state.storage.value);
		CHECK((*pin)());
		CHECK(std::filesystem::remove(cache));
	}

	TEST_CASE("Only mounted artwork consumes source and thumbnail demand")
	{
		compute::Executor executor(2);
		Fixture f;
		f.attach(42);
		f.art = test::take(session::Artwork::open(executor));
		auto first = f.art->resource(ImageSource::wf_catalog, "example.png")->resolve(8);
		auto shared = f.art->resource(ImageSource::wf_catalog, "example.png")->resolve(8);
		auto other = f.art->resource(ImageSource::wf_catalog, "example.png")->resolve(16);
		CHECK(first == shared);
		CHECK(first != other);
		auto& initial = f.next<ReadImage>();
		REQUIRE_FALSE(initial.as<ReadImage>().refresh);
		auto file = std::filesystem::path(TEST_ART) / "warframe/platinum.png";
		initial.send(ImageObject{file, TEST_ICON_DIGEST, std::filesystem::file_size(file), true});
		auto& refresh = f.next<ReadImage>();
		REQUIRE(refresh.as<ReadImage>().refresh);
		auto until = Time::clock::now() + 5s;
		while (!(*shared)() || !(*other)())
		{
			session::Poll media;
			f.art->watch(media);
			REQUIRE(media.wait(until));
			REQUIRE(Time::clock::now() < until);
			f.pump();
		}
		CHECK(f.art->bytes() <= (8 * 8 + 16 * 16) * 4);
		CHECK((*shared)() != (*other)());
		first.reset();
		other.reset();
		f.pump();
		CHECK(f.art->bytes() <= 8 * 8 * 4);
		CHECK_FALSE(refresh.closed);
		shared.reset();
		f.pump();
		CHECK(refresh.closed);
		CHECK(f.art->bytes() == 0);
	}

	TEST_CASE("Enter signs in from the mounted password field once and a changed account retires the editor")
	{
		auto art = test::take(Resources::open());
		Preferences prefs({}, 120);
		Workbench w(art, prefs, nullptr);
		Fixture f(&w.desktop);
		w.resize({1600, 950}, 1, false);
		w.select(Page::market);
		auto& account = f.attach(31);
		auto tree = w.compose();
		compute::Executor pool(2);
		ui::Surface surface({1600, 950});
		session::Controls controls(w);
		controls.attach(&tree);
		auto render = [&]
		{
			f.pump();
			w.publish(f.client.data());
			compute::Graph graph;
			auto target = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({1600, 950})),
				test::take(tree.update(f.now)), {1600, 950}, art.fonts, {.time = f.now}));
			auto frame = test::take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			controls.presented(surface.input());
		};
		auto key = [&](session::Key::Code code, std::string text = {})
		{
			REQUIRE(controls.deliver(surface.input(), session::Key{code, 0, std::move(text), true}, f.now));
		};
		using enum session::Key::Code;
		SUBCASE("A saved but unreachable account can be signed out without displaying its orders")
		{
			account.send(MarketAccount{{31, 3}, {}, {}, {}, {}, MarketAccount::Issue::unavailable});
			render();
			auto regions = surface.accepted()->inspect();
			auto local = std::ranges::find(regions, "market.localSignOut", &ui::RegionBounds::name);
			REQUIRE(local != regions.end());
			REQUIRE(local->visible.height > 0);
			REQUIRE(w.update({LogoutMarket{w.account->value->cursor}}));
			auto& edit = f.next<MarketRequest>();
			REQUIRE(std::holds_alternative<LogoutMarket>(edit.as<MarketRequest>().action));
			edit.send(MarketAccount{{31, 4}, {}, {}, {}, {}});
			render();
			CHECK(w.account->error.empty());
			regions = surface.accepted()->inspect();
			CHECK(std::ranges::find(regions, "market.localSignOut", &ui::RegionBounds::name) == regions.end());
			return;
		}
		SUBCASE("Enter sign-in") {}
		account.send(MarketAccount{{31, 1}, {}, {}, {}, {}});
		render();
		for (int i = 0; i < 40 && !controls.editor(); ++i) key(tab);
		REQUIRE(controls.editor());
		REQUIRE_FALSE(controls.editor()->secure());
		key(other, "test@example.invalid");
		key(enter);
		CHECK_FALSE(f.client.data().account_pending);
		key(tab);
		REQUIRE(controls.editor());
		REQUIRE(controls.editor()->secure());
		key(enter);
		CHECK_FALSE(f.client.data().account_pending);
		key(other, "test-only");
		key(enter);
		REQUIRE(f.client.data().account_pending);
		CHECK(w.password().empty());
		key(enter);
		REQUIRE(&f.next<MarketRequest>() == &account);
		auto& command = account.as<MarketRequest>().action;
		REQUIRE(std::holds_alternative<LoginMarket>(command));
		CHECK(std::get<LoginMarket>(command).email == "test@example.invalid");
		CHECK(std::get<LoginMarket>(command).password == "test-only");
		account.send(MarketAccount{{31, 2}, "user", "Tenno", {}, {}});
		render();
		CHECK_FALSE(f.client.data().account_pending);
		REQUIRE(w.account->value);
		CHECK(w.account->value->account == "user");
		CHECK_FALSE(controls.editor());
		CHECK_FALSE(account.request);
	}

	TEST_CASE("A presence conflict retires the order desk before the new Market account is known")
	{
		Resources art;
		Preferences prefs;
		Workbench w(art, prefs, nullptr);
		Fixture f(&w.desktop);
		w.select(Page::market);
		f.interests.orders = true;
		auto& primary = f.attach(31);
		MarketOrder row{"one", "item", OrderSide::sell, 15, 2, true, {}, {}, {}, {}, {}, {}};
		primary.send(MarketAccount{{31, 1}, "user", "Tenno", {row}, {}});
		auto& watch = f.watch_presence();
		watch.send(MarketPresence{{31, 7}, "user", PresenceMode::online, PresencePhase::idle, {}});
		ListingInfo item{"item", "Test Mod", {}, {}, {}, true};
		f.next<ReadMarketItems>().send(MarketItems{{31, 2}, {{"test_mod", item}}});
		REQUIRE(&f.next<MarketRequest>() == &watch);
		f.client.visible_orders({row.id});
		f.pump();
		f.now += 101ms;
		auto& quote = f.next<ReadQuote>();
		auto& data = f.client.data();
		w.publish(data);
		REQUIRE(w.presence->value);
		REQUIRE(w.orders.cards());
		w.orders.toggle(row.id);
		w.post.price_input().set("33");
		w.edit(row, Intent::save, item.name);
		REQUIRE(w.navigation->layer() == Layer::modal);
		REQUIRE(w.draft().owner == "user");
		w.post.submitted.emplace("previous-post", item.name, row, data.account.value);

		watch.send(std::unexpected(Fault::conflict));
		f.pump();
		w.publish(data);
		CHECK(data.epoch == 31);
		CHECK_FALSE(data.account.value);
		CHECK(data.account.loading);
		CHECK_FALSE(data.presence.value);
		CHECK(data.presence.error.empty());
		CHECK_FALSE(data.order_items.value);
		CHECK(quote.closed);
		CHECK(w.navigation->layer() == Layer::none);
		CHECK_FALSE(w.orders.cards());
		CHECK(w.orders.selected().empty());
		CHECK(w.post.price().empty());
		CHECK(w.draft().owner.empty());
		CHECK_FALSE(w.post.submitted);
		CHECK(w.post.issue().empty());
		CHECK(w.market_busy());
		REQUIRE(&f.next<MarketRequest>() == &primary);
		REQUIRE(std::holds_alternative<ReadMarket>(primary.as<MarketRequest>().action));
		SUBCASE("logout while the daemon is finishing the account change")
		{
			primary.send(std::unexpected(Fault::busy));
			f.pump();
			CHECK_FALSE(data.account.value);
			CHECK_FALSE(f.client.account({LogoutMarket{{31, 1}}}));
			f.now += 500ms;
			REQUIRE(&f.next<MarketRequest>() == &primary);
			REQUIRE(std::holds_alternative<ReadMarket>(primary.as<MarketRequest>().action));
			primary.send(MarketAccount{{31, 2}, {}, {}, {}, {}});
			f.pump();
			f.now += 5s;
			f.pump();
			f.pump();
			REQUIRE(data.account.value);
			CHECK(data.account.value->account.empty());
			for (auto& peer : f.peers)
				if (peer.request) CHECK_FALSE(std::holds_alternative<AttachDesktop>(peer.request->operation));
		}
		SUBCASE("a different user starts with a fresh watch and no inherited orders")
		{
			primary.send(MarketAccount{{31, 3}, "other", "Another", {}, {}});
			auto& fresh = f.watch_presence();
			CHECK(std::get<WatchPresence>(fresh.as<MarketRequest>().action).account == "other");
			w.publish(data);
			REQUIRE(w.orders.cards());
			CHECK(w.orders.cards()->empty());
			CHECK_FALSE(w.market_busy());
			CHECK_FALSE(f.client.account({LogoutMarket{{31, 1}}}));
			CHECK_FALSE(f.client.account({EditOrders{"old", "user", {31, 1}, RemoveOrder{row.id}}}));
			CHECK_FALSE(data.account_pending);
		}
	}

	TEST_CASE("A presence conflict supersedes queued and in-flight Market operations")
	{
		Fixture f;
		auto& primary = f.attach(31);
		MarketAccount page{{31, 1}, "user", "Tenno", {}, {}};
		primary.send(page);
		auto& watch = f.watch_presence();
		auto edit = EditOrders{"once", page.account, page.cursor, RemoveOrder{"one"}};
		SUBCASE("queued mutation")
		{
			REQUIRE(f.client.account({edit}));
		}
		SUBCASE("framed mutation not yet written to the socket")
		{
			REQUIRE(f.client.account({edit}));
			f.pump();
			REQUIRE_FALSE(primary.request);
		}
		SUBCASE("a receipt is already readable")
		{
			REQUIRE(f.client.account({edit}));
			f.pump();
			f.pump();
			REQUIRE(primary.request);
			primary.send(EffectReceipt{edit.identity, EffectState::confirmed});
		}
		SUBCASE("refresh started before the conflict")
		{
			f.client.refresh_account();
			f.pump();
			f.pump();
			REQUIRE(primary.request);
			primary.send(page);
		}
		watch.send(std::unexpected(Fault::conflict));
		f.pump();
		auto& data = f.client.data();
		CHECK_FALSE(data.account.value);
		CHECK_FALSE(data.account_pending);
		CHECK_FALSE(data.order);
		CHECK(data.account_error.empty());
		CHECK_FALSE(primary.request);
		auto& read = f.next<MarketRequest>();
		REQUIRE(std::holds_alternative<ReadMarket>(read.as<MarketRequest>().action));
		// Even the same user returning must not resume an old operation or its lookup.
		++page.cursor.revision;
		read.send(page);
		f.watch_presence();
		CHECK_FALSE(read.request);
		CHECK_FALSE(data.order);
		CHECK_FALSE(data.account_pending);
	}

	TEST_CASE("Only a denied saved presence needs an explicit retry, and the latest status wins")
	{
		Resources art;
		Preferences prefs;
		Workbench w(art, prefs, nullptr);
		Fixture f(&w.desktop);
		w.select(Page::market);
		auto& primary = f.attach(31);
		primary.send(MarketAccount{{31, 1}, "user", "Tenno", {}, {}});
		auto& watch = f.watch_presence();
		auto choose = [&]
		{
			w.order_menu(OrderField::presence, {});
			w.order_choice(unsigned(PresenceMode::automatic));
		};
		auto& data = f.client.data();
		MarketPresence saved{{31, 7}, "user", PresenceMode::automatic, PresencePhase::idle, {}};
		watch.send(saved);
		REQUIRE(&f.next<MarketRequest>() == &watch);
		w.publish(data);
		choose();
		CHECK_FALSE(data.account_pending);
		auto denied = saved;
		++denied.cursor.revision;
		denied.phase = PresencePhase::denied;
		watch.send(denied);
		REQUIRE(&f.next<MarketRequest>() == &watch);
		CHECK_FALSE(f.client.account({SetPresence{saved.account, saved.cursor, saved.mode}}));
		w.publish(data);
		choose();
		REQUIRE(data.account_pending);
		f.pump();
		f.pump();
		REQUIRE(primary.request);
		auto& action = primary.as<MarketRequest>().action;
		REQUIRE(std::holds_alternative<SetPresence>(action));
		auto& retry = std::get<SetPresence>(action);
		CHECK(retry.account == denied.account);
		CHECK(retry.expected == denied.cursor);
		CHECK(retry.mode == denied.mode);

		saved.cursor.revision = 9;
		denied.cursor.revision = 10;
		SUBCASE("a delayed acknowledgement cannot overwrite a newer watch notification")
		{
			watch.send(denied);
			f.pump();
			primary.send(saved);
			f.pump();
			REQUIRE(data.presence.value);
			CHECK(*data.presence.value == denied);
		}
		SUBCASE("a delayed watch notification renews from the newer acknowledgement")
		{
			primary.send(denied);
			f.pump();
			watch.send(saved);
			REQUIRE(&f.next<MarketRequest>() == &watch);
			CHECK(std::get<WatchPresence>(watch.as<MarketRequest>().action).applied == denied.cursor);
			REQUIRE(data.presence.value);
			CHECK(*data.presence.value == denied);
		}
		SUBCASE("a concurrent logout wins over the acknowledgement")
		{
			primary.send(saved);
			watch.send(std::unexpected(Fault::conflict));
			f.pump();
			CHECK_FALSE(data.presence.value);
			CHECK_FALSE(data.account.value);
			auto& read = f.next<MarketRequest>();
			CHECK(std::holds_alternative<ReadMarket>(read.as<MarketRequest>().action));
		}
		CHECK_FALSE(data.account_pending);
	}

	TEST_CASE("Personal orders resolve exact IDs in bounded batches independently of the search rail")
	{
		Fixture f;
		auto& account = f.attach(31);
		MarketAccount page{{31, 1}, "user", "Tenno", {}, {}};
		auto row = MarketOrder{"one", "a", OrderSide::sell, 8, 2, true, 0, {}, {}, {}, 2, {}};
		page.orders.push_back(row);
		row.id = "two";
		row.rank = 10;
		page.orders.push_back(row);
		for (unsigned i = 0; i < ReadMarketItems::limit; ++i)
		{
			row.id = row.item = "b" + std::to_string(1000 + i);
			page.orders.push_back(row);
		}
		account.send(std::move(page));
		auto& data = f.client.data();
		f.pump();
		REQUIRE(data.account.value);
		CHECK_FALSE(data.order_items.loading);
		f.interests.orders = true;
		auto& first = f.next<ReadMarketItems>();
		auto& req = first.as<ReadMarketItems>();
		REQUIRE(req.item_ids.size() == ReadMarketItems::limit);
		CHECK(req.item_ids[0] == "a");
		CHECK(req.item_ids[1] == "b1000");
		auto& market = f.interests.market.emplace();
		market.query = "rail";
		market.submitted = 1;
		f.pump();
		MarketItems items{{31, 2}, {}};
		ListingInfo item{"a", "Test Item", "test.png", {}, {"regular", "other"}, true};
		item.limits.rank = 10;
		items.entries.push_back({"test_item", item});
		first.send(std::move(items));
		auto& rail = f.next<ReadDataset>();
		REQUIRE(rail.as<ReadDataset>().filter == "\"rail\"");
		rail.send(DatasetPage{{31, 2}, rail.as<ReadDataset>().fields, {}, 0});
		auto& last = f.next<ReadMarketItems>();
		REQUIRE(last.as<ReadMarketItems>().item_ids.size() == 1);
		CHECK(last.as<ReadMarketItems>().item_ids.front() == "b" + std::to_string(999 + ReadMarketItems::limit));
		REQUIRE(data.order_items.value);
		REQUIRE(data.order_items.value->size() == 1);
		REQUIRE(data.account.value->orders.size() == ReadMarketItems::limit + 2);
		CHECK(data.order_items.value->at("a").item == item);
		for (unsigned i = 0; i < 2; ++i)
		{
			auto target = order_target(data.account.value->orders[i], data.order_items.value.get());
			CHECK(target.name == "Test Item");
			CHECK(target.slug == "test_item");
			CHECK(target.variant.rank == (i ? 10 : 0));
		}
		auto unresolved = order_target(data.account.value->orders[2], data.order_items.value.get());
		CHECK(unresolved.name == "b1000");
		CHECK(unresolved.slug.empty());
		f.interests.orders = false;
		f.pump();
		CHECK(last.closed);
		CHECK_FALSE(data.order_items.value);
		CHECK(data.matches.value);
		CHECK(data.account.value);
	}

	TEST_CASE("Desktop searches debounce committed text and retire old variant and catalog requests")
	{
		Fixture f;
		f.attach(42).send(MarketAccount{{42, 1}, {}, {}, {}, {}});
		auto& market = f.interests.market.emplace();
		market.query = "\xc3\xa9";
		f.pump();
		f.now += 1s;
		f.pump();
		market.query = "ab";
		f.pump();
		f.now += 179ms;
		f.pump();
		for (auto& p : f.peers)
			if (p.request) CHECK_FALSE(std::holds_alternative<ReadDataset>(p.request->operation));
		f.now += 1ms;
		auto& stale = f.next<ReadDataset>();
		market.query = "a\"b";
		market.submitted = 1;
		auto& search = f.next<ReadDataset>();
		CHECK(stale.closed);
		CHECK(search.as<ReadDataset>().filter == "\"a\\\"b\"");
		DatasetPage results{{42, 3}, {"slug", "name", "image"}, {}, 1};
		results.rows.push_back({std::string("mod"), std::string("Test Mod"), std::string("mod.png")});
		search.send(std::move(results));
		f.pump();
		auto& data = f.client.data();
		REQUIRE(data.matches.value);
		REQUIRE(data.matches.value->size() == 1);
		CHECK(data.matches.value->front().slug == "mod");
		market.query.clear();
		market.book = BookKey{"mod", {}};
		auto& unfiltered = f.next<ReadQuote>();
		CHECK_FALSE(data.matches.value);
		REQUIRE(unfiltered.as<ReadQuote>().book);
		CHECK_FALSE(unfiltered.as<ReadQuote>().book->rank);
		market.book->variant.rank = 0;
		auto& rank = f.next<ReadQuote>();
		CHECK(unfiltered.closed);
		REQUIRE(rank.as<ReadQuote>().book);
		CHECK(rank.as<ReadQuote>().book->rank == 0);
		auto book = std::make_shared<PublicBook>();
		book->item.name = "Test Mod";
		book->item.image = "images/mod.png";
		book->item.bulk_tradable = true;
		book->sell.push_back({"Test", "ingame", 15, 3, 1, market.book->variant});
		rank.send(Sale{"mod", 15, 60000, book});
		f.pump();
		REQUIRE(data.book.value);
		REQUIRE(data.book.value->book);
		REQUIRE(data.book.value->book->sell.size() == 1);
		CHECK(data.book.value->book->sell.front().variant.rank == 0);
		CHECK(data.book.value->book->item.name == "Test Mod");
		CHECK(data.book.value->book->item.image == "images/mod.png");
		CHECK(data.book.value->book->item.bulk_tradable);
		auto metadata = data.book_item;
		REQUIRE(metadata);
		market.book->variant.rank = 3;
		auto& changed = f.next<ReadQuote>();
		CHECK_FALSE(data.book.value);
		CHECK(data.book_item == metadata);
		CHECK(changed.as<ReadQuote>().book->rank == 3);
		book->sell.front().variant.rank = 3;
		changed.send(Sale{"mod", 15, 60000, book});
		f.pump();
		REQUIRE(data.book.value);
		CHECK(data.book.value->book->sell.front().variant.rank == 3);
		++market.refresh;
		auto& manual = f.next<ReadQuote>();
		CHECK(manual.as<ReadQuote>().refresh);
		CHECK(data.book.value);
		CHECK(data.book.loading);
		++market.refresh;
		f.pump();
		manual.send(Sale{"mod", 13, 60000, book});
		f.pump();
		REQUIRE(data.book.value);
		CHECK(data.book.value->platinum == 13);
		CHECK_FALSE(data.book.loading);
		f.now += 60s;
		auto& refresh = f.next<ReadQuote>();
		CHECK_FALSE(refresh.as<ReadQuote>().refresh);
		CHECK(data.book.value);
		market.book = BookKey{"", {}, "/blade"};
		auto& part = f.next<ReadQuote>();
		CHECK(refresh.closed);
		CHECK_FALSE(data.book.value);
		CHECK_FALSE(data.book_item);
		CHECK(part.as<ReadQuote>().slug.empty());
		CHECK(part.as<ReadQuote>().component == "/blade");
		part.send(Sale{"blade", 15, 60000, book, "/blade"});
		f.pump();
		REQUIRE(data.book.value);
		CHECK(data.book.value->slug == "blade");
		market.book->component = "/other";
		auto& other = f.next<ReadQuote>();
		other.send(Sale{"blade", 15, 60000, book, "/blade"});
		f.pump();
		CHECK_FALSE(data.book.value);
		CHECK_FALSE(data.book.error.empty());
		market.book->component = "/ambiguous";
		f.next<ReadQuote>().send(std::unexpected(Fault::invalid));
		f.pump();
		CHECK(data.book.error == "No unique listing for this part");
		f.now += 5min;
		f.pump();
		CHECK_FALSE(data.book.loading);
		++market.refresh;
		CHECK(f.next<ReadQuote>().as<ReadQuote>().refresh);
		f.interests.market.reset();
		f.pump();
		CHECK_FALSE(data.book.value);
	}

	TEST_CASE("Order comparisons wait for visible cards and quote only the matching side, lot and rank")
	{
		Fixture f;
		auto& account = f.attach(31);
		MarketOrder sell{"sell", "item", OrderSide::sell, 8, 6, false, 0, {}, {}, {}, 3, {}};
		MarketOrder buy{"buy", "item", OrderSide::buy, 12, 1, false, 1, {}, {}, {}, {}, {}};
		account.send(MarketAccount{{31, 7}, "user", "Tenno", {sell, buy}, {}});
		f.interests.orders = true;
		auto& lookup = f.next<ReadMarketItems>();
		ListingInfo item{"item", "Test Mod", {}, {}, {}, true};
		item.limits.rank = 1;
		lookup.send(MarketItems{{31, 2}, {{"test_mod", item, OrderCategory::mods, {}, {7, 12}}}});
		f.pump();
		auto& data = f.client.data();
		REQUIRE(data.order_items.value);
		CHECK(data.order_items.value->at("item").by_rank[0] == 7);
		f.client.visible_orders({"sell"});
		f.pump();
		for (auto& peer : f.peers)
			if (peer.request) CHECK_FALSE(std::holds_alternative<ReadQuote>(peer.request->operation));
		f.now += 101ms;
		auto& quote = f.next<ReadQuote>();
		auto& op = quote.as<ReadQuote>();
		REQUIRE(op.book);
		CHECK(op.prefetch);
		CHECK(op.book->rank == 0);
		auto book = std::make_shared<PublicBook>();
		book->item = item;
		book->sell = {{"One", "online", 4, 1, 1, {}}, {"Two", "online", 11, 6, 3, {}}};
		book->buy = {{"Three", "online", 7, 1, 1, {}}};
		quote.send(Sale{"test_mod", 4, 60000, book});
		f.pump();
		REQUIRE(data.comparisons);
		CHECK(data.comparisons->at("sell") == 11);
		CHECK_FALSE(data.comparisons->contains("buy"));
		f.client.visible_orders({"buy"});
		f.pump();
		f.now += 101ms;
		auto& other = f.next<ReadQuote>();
		REQUIRE(other.as<ReadQuote>().book);
		CHECK(other.as<ReadQuote>().book->rank == 1);
		other.send(Sale{"test_mod", 4, 60000, book});
		f.pump();
		CHECK(data.comparisons->at("buy") == 7);
		f.interests.orders = false;
		f.pump();
		CHECK_FALSE(data.comparisons);
	}

	TEST_CASE("Bulk removal waits for confirmed full readback and stops on divergence or uncertainty")
	{
		auto art = test::take(Resources::open());
		Preferences prefs({}, 100);
		Workbench w(art, prefs, nullptr);
		Fixture f(&w.desktop);
		auto& account = f.attach(31);
		MarketOrder first{"one", "item", OrderSide::sell, 10, 3, true, {}, {}, {}, {}, {}, {}};
		auto second = first;
		second.id = "two";
		auto third = first;
		third.id = "three";
		account.send(MarketAccount{{31, 7}, "user", "Tenno", {first, second, third}, {}});
		auto& presence = f.next<AttachDesktop>();
		presence.send(DesktopLease{31});
		REQUIRE(&f.next<MarketRequest>() == &presence);
		auto publish = [&]
		{
			f.pump();
			w.publish(f.client.data());
		};
		// Presence has its own outstanding long poll throughout this test.
		auto next_account = [&]
		{
			for (unsigned i = 0; i < 12 && !account.request; ++i) f.pump();
			REQUIRE(account.request);
			REQUIRE(std::holds_alternative<MarketRequest>(account.request->operation));
			CHECK(std::holds_alternative<WatchPresence>(presence.as<MarketRequest>().action));
		};
		w.select(Page::market);
		w.publish(f.client.data());
		w.orders.toggle(first.id);
		w.orders.toggle(second.id);
		w.review_orders(OrderAction::remove_selected);
		REQUIRE(w.orders.proposal());
		w.navigate([](Navigation& n) { n.escape(); });
		CHECK_FALSE(w.orders.proposal());
		CHECK_FALSE(f.client.data().account_pending);
		w.review_orders(OrderAction::remove_selected);
		w.confirm_orders();
		next_account();
		auto change = std::get<EditOrders>(account.as<MarketRequest>().action);
		CHECK(std::get<RemoveOrder>(change.change).id == first.id);
		auto receipt = EffectState::confirmed;
		bool proceed = false;
		SUBCASE("confirmed with reordering")
		{
			proceed = true;
		}
		SUBCASE("other order changed")
		{
			++third.platinum;
		}
		SUBCASE("only observed")
		{
			receipt = EffectState::observed;
		}
		account.send(EffectReceipt{change.identity, receipt});
		publish();
		next_account();
		REQUIRE(std::holds_alternative<ReadMarket>(account.as<MarketRequest>().action));
		account.send(MarketAccount{{31, 8}, "user", "Tenno", {third, second}, {}});
		publish();
		if (proceed)
		{
			next_account();
			auto next = std::get<EditOrders>(account.as<MarketRequest>().action);
			CHECK(next.identity != change.identity);
			CHECK(next.expected.revision == 8);
			CHECK(std::get<RemoveOrder>(next.change).id == second.id);
			account.send(EffectReceipt{next.identity, EffectState::confirmed});
			publish();
			next_account();
			account.send(MarketAccount{{31, 9}, "user", "Tenno", {third}, {}});
			publish();
			CHECK(w.banner() == "Orders updated.");
		}
		else CHECK(w.banner().contains("Review remaining orders"));
		CHECK_FALSE(w.orders.sequence);
		CHECK_FALSE(f.client.data().account_pending);
		publish();
		CHECK_FALSE(account.request);
	}

	TEST_CASE("Order edits validate catalog terms before sending the captured account revision")
	{
		auto art = test::take(Resources::open());
		Preferences prefs({}, 100);
		Workbench w(art, prefs, nullptr);
		Fixture f(&w.desktop);
		auto& account = f.attach(31);
		MarketOrder row{"order", "item", OrderSide::sell, 40, 9, false, 0, {}, {}, {}, 3, {}};
		account.send(MarketAccount{{31, 7}, "user", "Tenno", {row}, {}});
		auto& presence = f.next<AttachDesktop>();
		presence.send(DesktopLease{31});
		REQUIRE(&f.next<MarketRequest>() == &presence);
		w.select(Page::market);
		f.interests.orders = true;
		auto& lookup = f.next<ReadMarketItems>();
		ListingInfo item{"item", "Test Mod", {}, {}, {}, true};
		item.limits.rank = 10;
		lookup.send(MarketItems{{31, 2}, {{"test_mod", item}}});
		f.pump();
		w.publish(f.client.data());
		w.edit(row, Intent::save, item.name);
		REQUIRE(w.draft->item == item);
		w.draft.binding<&OrderDraft::rank>().set("11");
		w.submit();
		CHECK_FALSE(f.client.data().account_pending);
		REQUIRE(w.navigation->layer() == Layer::modal);
		w.draft.binding<&OrderDraft::rank>().set("5");
		w.draft.binding<&OrderDraft::lot>().set("4");
		w.draft.binding<&OrderDraft::quantity>().set("8");
		w.submit();
		CHECK(w.navigation->layer() == Layer::none);
		f.pump();
		f.pump();
		REQUIRE(account.request);
		auto& change = std::get<EditOrders>(account.as<MarketRequest>().action);
		CHECK(change.account == "user");
		CHECK(change.expected.revision == 7);
		row.rank = 5;
		row.per_trade = 4;
		row.quantity = 8;
		CHECK(std::get<MarketOrder>(change.change) == row);
	}

	TEST_CASE("Order completion requires a whole available lot and sends exactly the confirmed order")
	{
		auto art = test::take(Resources::open());
		Preferences prefs({}, 120);
		Workbench w(art, prefs, nullptr);
		Fixture f(&w.desktop);
		auto& account = f.attach(31);
		MarketOrder row{"order", "item", OrderSide::buy, 40, 9, false, 0, {}, {}, {}, 3, {}};
		account.send(MarketAccount{{31, 7}, "user", "Tenno", {row}, {}});
		auto& presence = f.next<AttachDesktop>();
		presence.send(DesktopLease{31});
		REQUIRE(&f.next<MarketRequest>() == &presence);
		w.publish(f.client.data());
		w.select(Page::market);
		REQUIRE(w.demand().orders);
		w.edit(row, Intent::close, "Test Mod");
		REQUIRE(w.navigation->layer() == Layer::modal);
		CHECK(w.draft->quantity == "3");
		CHECK(order_detail(w.draft->order) == "Rank 0 / 3 per trade");
		auto enter = [&](std::string text)
		{
			w.draft.update(
				[&](auto& d)
				{
					d.quantity = text;
					return true;
				});
			w.submit();
		};
		for (auto invalid : {"1", "0", "12", "4.5"})
		{
			enter(invalid);
			CHECK_FALSE(w.validation().empty());
			CHECK_FALSE(f.client.data().account_pending);
			CHECK(w.navigation->layer() == Layer::modal);
		}
		enter("6");
		CHECK(w.navigation->layer() == Layer::none);
		f.pump();
		f.pump();
		REQUIRE(account.request);
		auto& change = std::get<EditOrders>(account.as<MarketRequest>().action);
		CHECK(change.account == "user");
		CHECK(change.expected.revision == 7);
		auto& close = std::get<CloseOrder>(change.change);
		CHECK(close.id == "order");
		CHECK(close.quantity == 6);
	}

	TEST_CASE("An interrupted order is reconciled by identity, never submitted twice")
	{
		Fixture f;
		auto& account = f.attach(31);
		account.send(MarketAccount{{31, 1}, "user", "Test", {}, {}});
		auto& presence = f.next<AttachDesktop>();
		presence.send(DesktopLease{31});
		REQUIRE(&f.next<MarketRequest>() == &presence);
		REQUIRE(std::holds_alternative<WatchPresence>(presence.as<MarketRequest>().action));
		REQUIRE(f.client.account(MarketRequest{EditOrders{"once", "user", {31, 1}, RemoveOrder{"key"}}}));
		f.pump();
		f.pump();
		REQUIRE(account.request);
		REQUIRE(std::holds_alternative<EditOrders>(account.as<MarketRequest>().action));
		account.drop();
		f.pump();
		auto const& data = f.client.data();
		CHECK(data.epoch == 0);
		CHECK_FALSE(data.account.value);
		CHECK(presence.closed);
		REQUIRE(data.order);
		CHECK(data.order->state == EffectState::unknown);
		f.now += 300ms;
		auto& resumed = f.attach(47);
		resumed.send(MarketAccount{{47, 1}, "user", "Test", {}, {}});
		REQUIRE(&f.next<MarketRequest>() == &resumed);
		auto& action = resumed.as<MarketRequest>().action;
		REQUIRE(std::holds_alternative<LookupOrderChange>(action));
		CHECK(std::get<LookupOrderChange>(action).identity == "once");
		resumed.send(EffectReceipt{"once", EffectState::confirmed});
		REQUIRE(&f.next<MarketRequest>() == &resumed);
		CHECK(std::holds_alternative<ReadMarket>(resumed.as<MarketRequest>().action));
		REQUIRE(data.order);
		CHECK(data.order->state == EffectState::confirmed);
		resumed.send(MarketAccount{{47, 2}, "other", "Another", {}, {}});
		f.pump();
		CHECK_FALSE(data.order);
		resumed.drop();
		f.pump();
		f.pump();
		CHECK_FALSE(data.account.value);
		CHECK_FALSE(data.epoch);
	}

	TEST_CASE("Group list credits cover complete editions, never a partial or superseded page")
	{
		Fixture f;
		f.attach(31);
		f.interests.builds = true;
		auto& feed = f.client.data().groups;
		Builds::Group a{"a", 1, "A", "/frame", 0, {}}, b{"b", 1, "B", "/frame", 0, {}};
		f.next<ReadBuilds>().send(Builds{{a}, {}, {31, 1}});
		auto& watch = f.next<ReadBuilds>();
		CHECK(watch.as<ReadBuilds>().applied == Cursor{31, 1});
		auto original = feed.value;
		REQUIRE(original);
		watch.send(std::unexpected(Fault::timeout));
		auto& again = f.next<ReadBuilds>();
		CHECK(again.as<ReadBuilds>().applied == Cursor{31, 1});
		CHECK(feed.error.empty());
		again.send(Builds{{a}, "tail", {31, 2}});
		auto& tail = f.next<ReadBuilds>();
		CHECK(tail.as<ReadBuilds>().after == "tail");
		CHECK(feed.value == original);
		tail.send(std::unexpected(Fault::conflict));
		auto& restart = f.next<ReadBuilds>();
		CHECK(restart.as<ReadBuilds>().after.empty());
		CHECK(restart.as<ReadBuilds>().applied == Cursor{});
		CHECK(feed.value == original);
		a.name = "Updated";
		restart.send(Builds{{a}, "fresh-tail", {31, 3}});
		f.next<ReadBuilds>().send(Builds{{b}, {}, {31, 3}});
		auto& latest = f.next<ReadBuilds>();
		CHECK(latest.as<ReadBuilds>().applied == Cursor{31, 3});
		REQUIRE(feed.value->groups.size() == 2);
		CHECK(feed.value->groups.front().name == "Updated");
		CHECK_FALSE(feed.loading);
		f.interests.builds = false;
		f.pump();
		CHECK(latest.closed);
	}

	TEST_CASE("Planner follows peer edits without rebasing drafts or discarding unrelated results")
	{
		Fixture f;
		auto& primary = f.attach(31);
		f.interests.builds = true;
		PlanModel p;
		auto tick = [&]
		{
			for (int i = 0; i < 6; ++i)
			{
				f.pump();
				p.advance(f.client, f.now, true);
			}
		};
		auto read = [&](std::string_view id = "") -> Peer&
		{
			tick();
			for (auto& peer : f.peers)
				if (!peer.closed && peer.request && std::holds_alternative<ReadBuilds>(peer.request->operation) &&
					peer.as<ReadBuilds>().id == id)
					return peer;
			FAIL("Missing saved group request");
			std::abort();
		};
		Builds::Group row{"g", 1, "Main", "/frame", 2, {}};
		auto detail = [&](Cursor edition)
		{
			auto data = row;
			data.document = R"({"members":[{"id":"a"},{"id":"b"}]})";
			read("g").send(Builds{{data}, {}, edition});
			tick();
		};
		read().send(Builds{{row}, {}, {31, 1}});
		tick();
		p.open("g", "b");
		auto& late = read("g");
		auto old = row;
		old.document = R"({"members":[{"id":"old"}]})";
		row.revision++;
		read().send(Builds{{row}, {}, {31, 2}});
		tick();
		late.send(Builds{{old}, {}, {31, 1}});
		tick();
		CHECK_FALSE(p.group());
		detail({31, 2});
		REQUIRE(p.group());
		CHECK(p.selected() == "b");
		auto active = p.group();
		auto plan = std::make_shared<FormaPlan>();
		p.plan.set(plan);
		read().send(Builds{{row, {"h", 1, "Another", "/frame", 1, {}}}, {}, {31, 3}});
		tick();
		CHECK(p.group() == active);
		CHECK(p.plan() == plan);
		p.edit(BuildEdit::rename);
		p.name.set("My draft");
		p.submit();
		tick();
		auto& save = f.next<EditBuild>();
		row.revision++;
		row.name = "Peer name";
		read().send(Builds{{row}, {}, {31, 4}});
		tick();
		save.send(std::unexpected(Fault::conflict));
		tick();
		CHECK_FALSE(p.plan());
		REQUIRE(p.draft());
		CHECK(p.name() == "My draft");
		CHECK(p.superseded());
		p.submit();
		CHECK_FALSE(p.busy());
		p.back();
		detail({31, 4});
		REQUIRE(p.group());
		CHECK(p.group()->info.name == "Peer name");
		CHECK(p.selected() == "b");
		p.show_options.set(true);
		p.options.set(BuildOptions{.budget = "8"});
		primary.drop();
		tick();
		CHECK_FALSE(f.client.data().epoch);
		f.now += 1s;
		f.attach(32);
		row.revision++;
		read().send(Builds{{row}, {}, {32, 1}});
		tick();
		CHECK(p.show_options());
		CHECK(p.options->budget == "8");
		CHECK(p.superseded());
		p.back();
		detail({32, 1});
		REQUIRE(p.group());
		CHECK(p.group()->info.revision == 4);
		CHECK(p.selected() == "b");
		read().send(Builds{{}, {}, {32, 2}});
		tick();
		CHECK_FALSE(p.group());
		CHECK_FALSE(p.error().empty());
	}

	TEST_CASE("Mastery loads independently of prices, follows the Arsenal and releases hidden work")
	{
		Fixture f;
		f.attach(27);
		f.interests.appraisal = AppraisalScope::mastery;
		Arsenal inventory{};
		inventory.version = "test";
		inventory.observed = inventory.equipment_observed = true;
		inventory.cursor = {27, 4};
		f.next<WatchArsenal>().send(inventory);
		auto& progress = f.next<ReadMastery>();
		CHECK(progress.as<ReadMastery>().arsenal == inventory.cursor);
		MasterySummary facts{inventory.cursor};
		facts.chart.emplace(17, 12, 5, 2, 30, 7, 41);
		facts.railjack = 40;
		facts.duviri = 0;
		facts.rank.emplace(1250, 2500);
		progress.send(facts);
		f.pump();
		auto& state = f.client.data();
		REQUIRE(state.mastery.value);
		REQUIRE(state.mastery.value->rank);
		REQUIRE(state.mastery.value->chart);
		CHECK(state.mastery.value->rank->current == 1250);
		CHECK(state.mastery.value->chart->steel_junctions == 2);
		CHECK(state.mastery.value->chart->nodes_total == 30);
		CHECK(state.mastery.value->duviri == 0);
		CHECK(state.mastery.value->railjack == 40);
		CHECK(state.pending_prices == 0);
		Appraisals prices{inventory.cursor, AppraisalScope::mastery, {}};
		auto& row = prices.items.emplace_back();
		row.item = "/a";
		f.next<ReadAppraisals>().send(prices);
		f.pump();
		REQUIRE(state.estimates.contains("/a"));
		f.client.visible_values({"/a", "/missing"});
		f.pump();
		CHECK(state.pending_prices == 1);
		f.now += 150ms;
		auto& quote = f.next<ReadAppraisals>();
		CHECK(quote.as<ReadAppraisals>().focus == "/a");
		f.client.visible_values({});
		f.pump();
		CHECK(quote.closed);
		CHECK(state.pending_prices == 0);
		inventory.cursor.revision++;
		f.next<WatchArsenal>().send(inventory);
		auto& newer = f.next<ReadMastery>();
		CHECK(newer.as<ReadMastery>().arsenal == inventory.cursor);
		CHECK_FALSE(state.mastery.value);
		f.interests.appraisal.reset();
		f.pump();
		CHECK(newer.closed);
		CHECK_FALSE(state.mastery.loading);
	}

	TEST_CASE("Opening a listing renews Market identity without refreshing public data or replaying a post")
	{
		Resources art;
		Preferences prefs;
		Workbench w(art, prefs, nullptr);
		Fixture f(&w.desktop);
		auto& primary = f.attach(31);
		auto publish = [&]
		{
			f.interests = w.demand();
			f.pump();
			w.publish(f.client.data());
		};
		auto next = [&]() -> MarketRequest const&
		{
			for (unsigned i = 0; i < 12 && !primary.request; ++i) publish();
			REQUIRE(primary.request);
			REQUIRE(std::holds_alternative<MarketRequest>(primary.request->operation));
			return primary.as<MarketRequest>();
		};
		primary.send(MarketAccount{{31, 1}, {}, {}, {}, {}});
		publish();
		REQUIRE(w.account->value);
		CHECK(w.account->value->account.empty());
		w.prices({"item", "Test Mod", "test_mod"});
		REQUIRE(std::holds_alternative<ReadMarket>(next().action));
		CHECK(w.account->loading);
		auto book = std::make_shared<PublicBook>();
		book->item.name = "Test Mod";
		book->item.item_id = "item";
		book->sell.push_back({"Test", "ingame", 15, 3, 1, {}});
		f.next<ReadQuote>().send(Sale{"test_mod", 15, 60000, book});
		publish();
		REQUIRE(w.book->value);
		auto listing = w.book->value;
		// A second navigation while checking the account shares the outstanding read.
		w.prices({"item", "Test Mod", "test_mod"});
		MarketOrder old{"original", "item", OrderSide::sell, 19, 2, true, {}, {}, {}, {}, {}, {}};
		MarketAccount page{{31, 2}, "owner", "Tenno", {old}, {}};
		primary.send(page);
		publish();
		REQUIRE(w.account->value);
		CHECK(w.account->value->account == "owner");
		CHECK(w.book->value == listing);
		CHECK_FALSE(w.market_busy());
		CHECK_FALSE(primary.request);
		w.post.price_input().set("19");
		w.post.quantity_input().set("2");
		w.start_order(OrderSide::sell);
		REQUIRE(w.navigation->layer() == Layer::modal);
		w.submit();
		REQUIRE(w.navigation->layer() == Layer::none);
		REQUIRE(std::holds_alternative<EditOrders>(next().action));
		auto edit = std::get<EditOrders>(next().action);
		CHECK(edit.account == page.account);
		CHECK(edit.expected == page.cursor);
		REQUIRE(w.post.submitted);
		auto added = std::get<MarketOrder>(edit.change);
		CHECK(added.id.empty());
		added.id = "new";
		++page.cursor.revision;
		SUBCASE("rejection remains visible after account refresh")
		{
			primary.send(EffectReceipt{edit.identity, EffectState::rejected});
			REQUIRE(std::holds_alternative<ReadMarket>(next().action));
			primary.send(page);
			publish();
			CHECK(w.post.issue().contains("rejected"));
		}
		SUBCASE("provider error stays on the originating rail")
		{
			primary.send(std::unexpected(Fault::invalid));
			REQUIRE(std::holds_alternative<ReadMarket>(next().action));
			primary.send(page);
			publish();
			CHECK(w.post.issue().contains("Test Mod"));
		}
		SUBCASE("a matching pre-existing row cannot verify a new listing")
		{
			primary.send(EffectReceipt{edit.identity, EffectState::confirmed});
			REQUIRE(std::holds_alternative<ReadMarket>(next().action));
			primary.send(page);
			publish();
			CHECK(w.post.issue().contains("not verified"));
		}
		SUBCASE("retry after failed readback sends only a read and verifies the new row")
		{
			primary.send(EffectReceipt{edit.identity, EffectState::confirmed});
			REQUIRE(std::holds_alternative<ReadMarket>(next().action));
			primary.send(std::unexpected(Fault::invalid));
			publish();
			CHECK(w.post.issue().contains("refresh orders"));
			w.start_order(OrderSide::sell);
			CHECK(w.navigation->layer() == Layer::none);
			w.desktop.refresh_account();
			REQUIRE(std::holds_alternative<ReadMarket>(next().action));
			added.per_trade = 1;
			page.orders.push_back(added);
			primary.send(page);
			publish();
			CHECK(w.post.issue().empty());
		}
		publish();
		CHECK_FALSE(w.post.submitted);
		CHECK_FALSE(primary.request);
		CHECK(w.navigation->page() == Page::foundry);
		CHECK(w.book->value == listing);
		CHECK(w.post.price() == "19");
		CHECK(w.post.quantity() == "2");
		w.prices({"item", "Test Mod", "test_mod"});
		REQUIRE(std::holds_alternative<ReadMarket>(next().action));
		primary.send(MarketAccount{{31, 4}, {}, {}, {}, {}});
		publish();
		CHECK(w.account->value->account.empty());
		CHECK(w.post.issue().empty());
		CHECK(w.post.quantity() == "1");
	}

	TEST_CASE("A planner selection follows the same owned copy without retargeting the open draft")
	{
		Fixture f;
		f.attach(31);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		Arsenal catalog{};
		catalog.cursor = {31, 1};
		catalog.version = "definitions";
		catalog.observed = catalog.equipment_observed = true;
		auto& rifle = catalog.items.emplace_back();
		rifle.id = "/rifle";
		rifle.name = "Rifle";
		rifle.category = "Primary";
		rifle.rank_limit = 30;
		auto publish = [&](unsigned owned)
		{
			++catalog.cursor.revision;
			rifle.owned = owned;
			catalog.instances = {31, 10 + catalog.cursor.revision};
			f.next<WatchArsenal>().send(catalog);
			f.next<WatchArsenal>();
			tick();
		};
		auto choices = [&]
		{
			tick();
			auto& peer = f.next<ReadDataset>();
			auto& query = peer.as<ReadDataset>();
			REQUIRE(query.dataset == "equipment_choices");
			CHECK(query.filter == "item=\"/rifle\"");
			std::vector<std::string> fields{"instance", "index", "name", "upgrades", "custom_name"};
			CHECK(query.fields == fields);
			REQUIRE(query.expected);
			CHECK(*query.expected == catalog.instances);
			DatasetPage list{catalog.instances, query.fields, {}, 2};
			list.rows.push_back({std::string("other"), std::uint64_t(0), std::string("Config A"), std::uint64_t(0),
				std::string("First rifle")});
			list.rows.push_back(
				{std::string("empty"), std::monostate{}, std::string("Spare"), std::monostate{}, std::string("Spare")});
			peer.send(std::move(list));
			for (int i = 0; i < 8 && !p.configs(); ++i) tick();
			REQUIRE(p.configs());
			REQUIRE(p.configs()->rows.size() == 2);
			CHECK(p.configs()->rows.front().name == "Config A");
			CHECK(p.configs()->rows.front().custom_name == "First rifle");
			CHECK(p.configs()->rows.back().name == "No configurations");
			CHECK(p.configs()->rows.back().custom_name == "Spare");
		};
		auto detail = [&](std::string baseline)
		{
			tick();
			auto& peer = f.next<ReadGear>();
			auto& read = peer.as<ReadGear>();
			CHECK(read.expected == p.configs()->cursor);
			CHECK(read.instance == "empty");
			CHECK_FALSE(read.snapshot);
			GearDetail data{};
			data.cursor = read.expected;
			data.gear.id = read.instance;
			data.gear.item = "/rifle";
			data.gear.name = "Spare";
			data.gear.collection = "LongGuns";
			data.capacity = 30;
			data.baseline = baseline;
			peer.send(std::move(data));
			for (int i = 0; i < 8 && !p.gear(); ++i) tick();
			REQUIRE(p.gear());
			CHECK_FALSE(p.config());
			CHECK(p.gear()->baseline == baseline);
		};

		publish(0);
		p.browse(PlannerTab::equipment, {"/rifle", "Rifle", "Primary", 0});
		CHECK_FALSE(p.pending());
		publish(2);
		CHECK(p.equipment.item->owned == 2);
		choices();
		auto stale = p.configs()->rows.front();
		p.load_gear(p.configs()->rows.back());
		detail("initial");
		auto unchanged = p.gear();
		++catalog.cursor.revision;
		f.next<WatchArsenal>().send(catalog);
		f.next<WatchArsenal>();
		tick();
		CHECK_FALSE(p.pending());
		CHECK(p.gear() == unchanged);
		p.add(Builds{});
		CHECK_FALSE(p.draft());
		p.add(Builds{}, true);
		REQUIRE(p.draft());
		p.name.set("Unfinished group");
		rifle.name = "Renamed";
		publish(3);
		CHECK(p.draft()->baseline == "initial");
		CHECK(p.name() == "Unfinished group");
		CHECK_FALSE(p.pending());
		p.back();
		tick();
		CHECK(p.equipment.item->name == "Renamed");
		CHECK_FALSE(p.gear());
		choices();
		detail("revised");
		p.load_gear(stale);
		CHECK_FALSE(p.pending());
		publish(1);
		auto& changed = f.next<ReadDataset>();
		DatasetPage updated{catalog.instances, changed.as<ReadDataset>().fields, {}, 1};
		updated.rows.push_back({std::string("empty"), std::uint64_t(0), std::string("New config"), std::uint64_t(0),
			std::string("Spare")});
		changed.send(std::move(updated));
		for (int i = 0; i < 8 && !p.configs(); ++i) tick();
		REQUIRE(p.configs());
		CHECK_FALSE(p.gear());
		CHECK_FALSE(p.pending());
		CHECK(p.error().contains("configuration"));
		publish(0);
		CHECK_FALSE(p.gear());
		CHECK_FALSE(p.configs());
		CHECK_FALSE(p.pending());
		CHECK(p.equipment.item->id == "/rifle");
		CHECK(p.equipment.item->owned == 0);
	}

	// Both desktops use the same listener. Deliver complete directory editions
	// separately from named documents and exact result reads, in either order.
	struct PlanDesk : Fixture
	{
		PlanModel local_planner, b;
		PlanModel& a;
		Desktop second;
		session::Poll other;
		bool paired{}, visible{true};
		Cursor edition{31, 0};
		Builds::Group row{"g", 7, "Main", "/gun", 2, {}};

		explicit PlanDesk(Workbench* app = nullptr)
			: Fixture(app ? &app->desktop : nullptr), a(app ? app->planner : local_planner)
		{
		}

		void tick()
		{
			for (int i = 0; i < 8; ++i)
			{
				pump();
				a.advance(client, now, visible);
				if (!paired) continue;
				second.advance(now, other, interests);
				b.advance(second, now, true);
				other.clear();
				second.watch(other);
				REQUIRE(other.wait(Time{}));
			}
		}

		template <class T>
		std::vector<Peer*> requests(unsigned count, std::string_view id = {})
		{
			tick();
			std::vector<Peer*> found;
			for (auto& peer : peers)
			{
				if (peer.closed || !peer.request || !std::holds_alternative<T>(peer.request->operation)) continue;
				if constexpr (std::is_same_v<T, ReadBuilds>)
					if (peer.as<ReadBuilds>().id != id) continue;
				found.push_back(&peer);
			}
			REQUIRE(found.size() == count);
			return found;
		}

		void connect()
		{
			interests.builds = true;
			for (auto* peer : requests<AttachDesktop>(paired ? 2 : 1)) peer->send(DesktopLease{edition.epoch});
			tick();
			REQUIRE(client.data().epoch == edition.epoch);
			if (paired) REQUIRE(second.data().epoch == edition.epoch);
		}

		void publish(std::uint64_t stamp)
		{
			row.plan_stamp = stamp;
			++edition.revision;
			Builds index{{row}, {}, edition};
			for (auto* peer : requests<ReadBuilds>(paired ? 2 : 1)) peer->send(index);
			tick();
		}

		void detail()
		{
			auto group = row;
			group.document = R"({
				"baseline":{"instance_id":"copy","definition_id":"/gun","capacity":30,
					"topology":{"layout_class":"primary","regions":[{"slots":[
						{"id":"original","role":"mod","player_index":3,"planner":true},
						{"id":"empty","role":"mod","planner":true}]}]}},
				"members":[{"id":"a","name":"First","kind":"source_revision",
					"snapshot":{"presentation":{"upgrades":[]}}},
					{"id":"b","name":"Second","kind":"player_config","snapshot":{
						"config":{"upgrade_slots":[{"slot":3,"name":"Mod","cost":10,"polarity":"madurai"}]}}}]})";
			for (auto* read : requests<ReadBuilds>(paired ? 2 : 1, "g")) read->send(Builds{{group}, {}, edition});
			tick();
		}

		void open()
		{
			a.open("g", "b");
			if (paired) b.open("g", "b");
			detail();
			REQUIRE(a.group());
			if (paired) REQUIRE(b.group());
		}

		FormaPlan result(std::uint64_t stamp) const
		{
			FormaPlan plan;
			plan.saved.emplace(row.id, row.revision);
			plan.status = FormaPlan::Status::optimal;
			plan.plan_stamp = stamp;
			plan.basis = FormaPlan::Basis::snapshot;
			plan.slots = {{"empty", "none", "none"}, {"original", "none", "none"}};
			plan.builds = {{"a", 30, 0, {}}, {"b", 30, 10, {{"original", "original", "none", 10}}}};
			return plan;
		}

		Peer& solve()
		{
			a.calculate();
			auto& peer = *requests<PlanBuild>(1).front();
			auto* saved = std::get_if<BuildReceipt>(&peer.as<PlanBuild>().input);
			REQUIRE(saved);
			CHECK(saved->id == row.id);
			CHECK(saved->revision == row.revision);
			return peer;
		}

		std::vector<Peer*> reads(std::uint64_t stamp, unsigned count = 1)
		{
			auto found = requests<PlanBuild>(count);
			for (auto* peer : found)
			{
				auto* read = std::get_if<ReadPlan>(&peer->as<PlanBuild>().input);
				REQUIRE(read);
				CHECK(read->stamp == stamp);
				CHECK(read->group.id == row.id);
				CHECK(read->group.revision == row.revision);
			}
			return found;
		}

		void restore(std::uint64_t stamp, unsigned count = 1)
		{
			for (auto* read : reads(stamp, count)) read->send(result(stamp));
			requests<PlanBuild>(0);
		}
	};

	TEST_CASE("Equipment labels distinguish copies with shared prefixes and preserve UTF-8 suffixes")
	{
		CHECK(copy_label("same-prefix-123456", "Spare") == "Spare (123456)");
		CHECK(copy_label("same-prefix-654321", "Spare") == "Spare (654321)");
		CHECK(copy_label("prefix-\u0416"
						 "12345",
				  "") == "Copy (\u0416"
						 "12345)");
		CHECK(copy_label("abc", "") == "Copy (abc)");
	}

	TEST_CASE("A saved baseline displays the current name only for the matching item and instance")
	{
		PlanDesk f;
		f.connect();
		f.publish(0);
		f.open();
		auto& p = f.a;
		auto saved = p.group();
		Arsenal catalog{};
		catalog.cursor = {31, 1};
		catalog.version = "definitions";
		catalog.observed = catalog.equipment_observed = true;
		auto resolve = [&](std::string id, std::string item, std::string name)
		{
			++catalog.cursor.revision;
			catalog.instances = {31, 10 + catalog.cursor.revision};
			f.requests<WatchArsenal>(1).front()->send(catalog);
			auto& peer = *f.requests<ReadDataset>(1).front();
			auto& read = peer.as<ReadDataset>();
			CHECK(read.dataset == "instances");
			CHECK(read.filter == "id=\"copy\"");
			CHECK(read.expected == catalog.instances);
			CHECK(read.limit == 1);
			CHECK_FALSE(p.busy());
			CHECK(p.baseline_name().empty());
			peer.send(DatasetPage{catalog.instances, read.fields, {{id, item, name}}, 1});
			f.tick();
			CHECK(p.group() == saved);
		};
		resolve("copy", "/gun", "Main");
		CHECK(p.baseline_name() == "Main");
		resolve("copy", "/gun", "Renamed");
		CHECK(p.baseline_name() == "Renamed");
		resolve("copy", "/other", "Different weapon");
		CHECK(p.baseline_name().empty());
		resolve("other", "/gun", "Different copy");
		CHECK(p.baseline_name().empty());
		f.requests<ReadGear>(0);
	}

	TEST_CASE("Choose config follows the group's baseline across pages without picking a replacement")
	{
		PlanDesk f;
		f.connect();
		f.publish(0);
		f.open();
		auto& p = f.a;
		REQUIRE(p.group()->baseline == "copy");
		Cursor cursor{31, 8};
		BuildItem item{"/gun", "Gun", "Primary", 2};
		SUBCASE("An unrelated item never inherits the group selection")
		{
			item.id = "/other";
		}
		SUBCASE("Ordinary Equipment browsing does not follow the retained group")
		{
			p.show(PlannerTab::equipment);
		}
		SUBCASE("Choose config")
		{
			p.browse(PlannerTab::equipment, item);
			auto& first = *f.requests<ReadDataset>(1).front();
			auto& query = first.as<ReadDataset>();
			CHECK(query.filter == "item=\"/gun\"");
			CHECK(query.order == "instance");
			CHECK(query.offset == 0);
			REQUIRE(query.limit == 20);
			DatasetPage page{cursor, query.fields, {}, 21};
			for (unsigned i = 0; i < query.limit; ++i)
				page.rows.push_back({std::string("another"), std::uint64_t(i), std::string("Config"), std::uint64_t(0),
					std::string("Spare")});
			first.send(std::move(page));
			f.requests<ReadGear>(0);
			auto& second = *f.requests<ReadDataset>(1).front();
			auto& next = second.as<ReadDataset>();
			CHECK(next.offset == 20);
			CHECK(next.expected == cursor);
			CHECK_FALSE(p.configs());
			DatasetPage last{cursor, next.fields, {}, 21};
			std::string id = "copy";
			bool configured = true;
			SUBCASE("The saved copy has a nonzero configuration index") {}
			SUBCASE("The saved copy has no configurations")
			{
				configured = false;
			}
			SUBCASE("The saved copy vanished")
			{
				id = "replacement";
			}
			SUBCASE("The inventory changed between pages")
			{
				++last.cursor.revision;
			}
			bool stale = last.cursor != cursor;
			if (configured)
				last.rows.push_back(
					{id, std::uint64_t(7), std::string("Night"), std::uint64_t(0), std::string("Main")});
			else
				last.rows.push_back({id, std::monostate{}, std::string("Main"), std::monostate{}, std::string("Main")});
			second.send(std::move(last));
			if (stale || id != "copy")
			{
				f.requests<ReadGear>(0);
				CHECK_FALSE(p.gear());
				CHECK_FALSE(p.config());
				CHECK_FALSE(p.busy());
				CHECK_FALSE(p.error().empty());
				CHECK(p.group()->baseline == "copy");
				if (!stale)
				{
					REQUIRE(p.configs());
					CHECK(p.configs()->rows.front().key.instance == "replacement");
					CHECK(p.error().contains("saved baseline"));
				}
				return;
			}
			auto& peer = *f.requests<ReadGear>(1).front();
			auto& read = peer.as<ReadGear>();
			CHECK(read.instance == "copy");
			CHECK(read.expected == cursor);
			if (configured) CHECK(read.snapshot == 7);
			else CHECK_FALSE(read.snapshot);
			GearDetail data{};
			data.cursor = cursor;
			data.gear.id = "copy";
			data.gear.item = "/gun";
			data.gear.collection = "LongGuns";
			data.gear.name = "Main";
			data.baseline = "current";
			if (configured)
			{
				data.member_id = "saved-config";
				data.member = R"({"id":"saved-config","kind":"player_config","name":"Night"})";
			}
			peer.send(std::move(data));
			f.tick();
			REQUIRE(p.gear());
			CHECK(p.gear()->gear.name == "Main");
			CHECK(bool(p.config()) == configured);
			p.back();
			REQUIRE(p.configs());
			CHECK(p.configs()->offset == 20);
			CHECK(p.configs()->rows.front().custom_name == "Main");
			f.requests<ReadGear>(0);
			return;
		}
		p.browse(PlannerTab::equipment, item);
		auto& peer = *f.requests<ReadDataset>(1).front();
		DatasetPage page{cursor, peer.as<ReadDataset>().fields, {}, 1};
		page.rows.push_back({std::string("copy"), std::monostate{}, std::string{}, std::monostate{}, std::string{}});
		peer.send(std::move(page));
		f.requests<ReadGear>(0);
		REQUIRE(p.configs());
		CHECK(p.error().empty());
	}

	TEST_CASE("Two desktops restore one committed Forma plan on notification, reopen and service replacement")
	{
		PlanDesk f;
		f.paired = true;
		f.connect();
		f.publish(0);
		f.open();
		auto original = f.b.group();
		auto& solve = f.solve();
		SUBCASE("Directory first")
		{
			f.publish(91);
			solve.send(f.result(91));
		}
		SUBCASE("Calculation first")
		{
			solve.send(f.result(91));
			f.tick();
			REQUIRE(f.a.plan());
			f.publish(0); // unrelated edition before the commit notification
			CHECK(f.a.page() == MemberPage::planned);
			f.publish(91);
		}
		f.restore(91);
		REQUIRE(f.a.plan());
		REQUIRE(f.b.plan());
		CHECK(f.a.page() == MemberPage::planned);
		CHECK(f.b.page() == MemberPage::current);
		CHECK(f.b.group() == original);
		CHECK(f.b.selected() == "b");
		f.b.display(MemberPage::planned);
		f.publish(91);
		f.requests<PlanBuild>(0);
		f.publish(92);
		f.restore(92, 2);
		CHECK(f.a.page() == MemberPage::planned);
		CHECK(f.b.page() == MemberPage::planned);
		f.a.back();
		f.b.back();
		f.open();
		f.restore(92, 2);
		CHECK(f.a.page() == MemberPage::current);
		CHECK(f.b.page() == MemberPage::current);

		for (auto& p : f.peers) p.drop();
		f.tick();
		CHECK_FALSE(f.a.plan());
		CHECK_FALSE(f.b.plan());
		f.now += 1s;
		f.edition = {32, 0};
		f.connect();
		f.publish(92);
		f.detail();
		f.restore(92, 2);
		for (auto* p : {&f.a, &f.b})
		{
			REQUIRE(p->plan());
			CHECK(p->plan()->plan_stamp == 92);
			CHECK(p->plan()->basis == FormaPlan::Basis::snapshot);
			CHECK(p->selected() == "b");
			CHECK(p->page() == MemberPage::current);
		}
		f.requests<ReadUpgradeCards>(0);
		f.requests<ReadGear>(0);
		f.requests<BrowseBuilds>(0);
	}

	TEST_CASE("Result-only changes defer and coalesce without rebasing reviewed inputs or Stats")
	{
		PlanDesk f;
		f.connect();
		f.publish(0);
		f.open();
		auto& p = f.a;
		auto current = p.group();
		p.detail.set(72);
		p.display(MemberPage::statistics);
		auto& stats = *f.requests<ReadStats>(1).front();
		f.publish(11);
		f.requests<PlanBuild>(0);
		BuildStats analysis;
		analysis.groups.push_back({"g", 7});
		analysis.target = "/gun";
		analysis.rules = "Example";
		analysis.conditions = {{"weapon/buff", 3, 1, true}};
		for (unsigned i = 0; i < 4; ++i)
			analysis.states.push_back({BuildStats::Mode(i), {{"critical_chance", .25}}, {{1, .25, 200, 120}}});
		stats.send(analysis);
		f.restore(11);
		REQUIRE(p.analysis());
		auto saved = p.analysis();
		p.armor.set("123");
		p.scenario.set(3);
		saved->counts[0].set("2");

		SUBCASE("Rename")
		{
			p.edit(BuildEdit::rename);
			p.name.set("My rename");
			f.publish(12);
			f.publish(13);
			f.requests<PlanBuild>(0);
			REQUIRE(p.draft());
			CHECK_FALSE(p.superseded());
			CHECK(p.name() == "My rename");
			p.back();
		}
		SUBCASE("Options")
		{
			p.show_options.set(true);
			p.options.set(BuildOptions{.budget = "8"});
			f.publish(13);
			f.requests<PlanBuild>(0);
			CHECK(p.show_options());
			CHECK(p.options->budget == "8");
			CHECK_FALSE(p.superseded());
			p.back();
		}
		SUBCASE("Reviewing a baseline or member in Equipment")
		{
			bool baseline = false;
			SUBCASE("Baseline")
			{
				baseline = true;
			}
			SUBCASE("Add member")
			{
				baseline = false;
			}
			p.show(PlannerTab::equipment);
			p.equipment.item.set({"/gun", "Weapon", "Primary", 0});
			auto gear = std::make_shared<GearDetail>();
			gear->baseline = "reviewed";
			gear->member_id = "new";
			gear->member = "original";
			p.gear.set(gear);
			p.config.set(std::make_shared<SavedMember>());
			p.add(*f.client.data().groups.value, baseline);
			auto draft = p.draft();
			REQUIRE(draft);
			p.use_baseline.set(false);
			f.publish(13);
			CHECK(p.draft() == draft);
			CHECK(p.destination() == "g");
			CHECK_FALSE(p.use_baseline());
			CHECK_FALSE(p.superseded());
			p.back();
			f.requests<PlanBuild>(0);
			p.show(PlannerTab::groups);
		}
		SUBCASE("Discover and another application page")
		{
			p.show(PlannerTab::discover);
			f.publish(12);
			f.visible = false;
			p.show(PlannerTab::groups);
			f.publish(13);
			f.requests<PlanBuild>(0);
			f.visible = true;
		}
		f.restore(13);
		REQUIRE(p.plan());
		CHECK(p.plan()->plan_stamp == 13);
		f.publish(0);
		f.requests<PlanBuild>(0);
		CHECK_FALSE(p.plan());
		CHECK(p.group() == current);
		CHECK(p.selected() == "b");
		CHECK(p.page() == MemberPage::statistics);
		CHECK(p.analysis() == saved);
		CHECK(p.armor() == "123");
		CHECK(p.scenario() == 3);
		CHECK(saved->counts[0]() == "2");
		CHECK(p.detail() == 72);
	}

	TEST_CASE("Accepted directory evidence wins over delayed group, stored result and solve replies")
	{
		PlanDesk f;
		f.connect();
		f.publish(20);
		auto& p = f.a;
		p.open("g", "b");
		auto& doc = *f.requests<ReadBuilds>(1, "g").front();
		auto row = f.row;
		row.document = R"({"baseline":{"instance_id":"copy","topology":{"regions":[{"slots":[
			{"id":"original","role":"mod"},{"id":"empty","role":"mod"}]}]}},
			"members":[{"id":"a"},{"id":"b"}]})";
		auto edition = f.edition;
		f.publish(21);
		doc.send(Builds{{row}, {}, edition});
		auto& read = *f.reads(21).front();
		REQUIRE(p.group());
		CHECK_FALSE(p.busy());
		auto& directory = *f.requests<ReadBuilds>(1).front();
		SUBCASE("Replaced result with the old reply already queued")
		{
			f.row.plan_stamp = 22;
			directory.send(Builds{{f.row}, {}, {31, 3}});
			read.send(f.result(21));
			f.tick();
			CHECK_FALSE(p.plan());
			auto newer = f.result(22);
			newer.builds.back().assignments.clear();
			f.reads(22).front()->send(newer);
			f.tick();
			REQUIRE(p.plan());
			CHECK(p.plan()->plan_stamp == 22);
			CHECK(p.page() == MemberPage::current);
		}
		SUBCASE("Deleted during restoration")
		{
			directory.send(Builds{{}, {}, {31, 3}});
			read.send(f.result(21));
			f.tick();
			CHECK_FALSE(p.group());
			CHECK_FALSE(p.plan());
		}
		SUBCASE("Peer edit during local calculation with Options open")
		{
			auto& solve = f.solve();
			CHECK(read.closed);
			p.show_options.set(true);
			p.options.set(BuildOptions{.budget = "3"});
			auto old = f.result(22);
			++f.row.revision;
			f.row.plan_stamp = 0;
			f.edition.revision = 3;
			directory.send(Builds{{f.row}, {}, f.edition});
			solve.send(old);
			f.tick();
			REQUIRE(p.group());
			CHECK(p.group()->info.revision == 7);
			CHECK(p.options->budget == "3");
			CHECK(p.superseded());
			CHECK_FALSE(p.busy());
			CHECK_FALSE(p.plan());
			p.back();
			f.detail();
			REQUIRE(p.group());
			CHECK(p.group()->info.revision == 8);
			CHECK(p.selected() == "b");
		}
		SUBCASE("Newer peer result while solving")
		{
			auto& solve = f.solve();
			f.publish(23);
			solve.send(f.result(22));
			f.tick();
			CHECK_FALSE(p.plan());
			f.restore(23);
			REQUIRE(p.plan());
			CHECK(p.plan()->plan_stamp == 23);
			CHECK(p.page() == MemberPage::current);
		}
		f.requests<PlanBuild>(0);
	}

	TEST_CASE("An unavailable or malformed exact plan is consumed once until explicit refresh or new evidence")
	{
		PlanDesk f;
		f.connect();
		f.publish(41);
		f.open();
		auto& p = f.a;
		auto& read = *f.reads(41).front();
		SUBCASE("Expired")
		{
			read.send(std::unexpected(Fault::expired));
		}
		SUBCASE("Superseded")
		{
			read.send(std::unexpected(Fault::conflict));
		}
		SUBCASE("Wrong stamp")
		{
			read.send(f.result(40));
		}
		SUBCASE("Wrong revision")
		{
			auto result = f.result(41);
			++result.saved->revision;
			read.send(result);
		}
		SUBCASE("Corrupt target")
		{
			auto result = f.result(41);
			result.basis = FormaPlan::Basis::owned;
			result.target = "{";
			read.send(result);
		}
		SUBCASE("Lost reply")
		{
			read.drop();
		}
		f.tick();
		CHECK_FALSE(p.plan());
		CHECK_FALSE(p.plan_issue().empty());
		f.publish(41);
		f.requests<PlanBuild>(0);
		p.refresh();
		f.restore(41);
		REQUIRE(p.plan());
		CHECK(p.plan_issue().empty());
		p.display(MemberPage::planned);
		CHECK(p.page() == MemberPage::planned);
		f.publish(0);
		CHECK_FALSE(p.plan());
		CHECK(p.page() == MemberPage::current);
		f.requests<PlanBuild>(0);
	}

	TEST_CASE("Instance evidence revalidates an owned plan without changing Current or disabling saved planning")
	{
		auto art = test::take(Resources::open());
		Preferences prefs({}, 100);
		Workbench w(art, prefs, nullptr);
		w.resize({1600, 1000}, 1, false);
		w.select(Page::builds);
		auto tree = w.compose();
		PlanDesk f(&w);
		f.connect();
		Arsenal catalog{};
		catalog.cursor = {31, 1};
		catalog.version = "definitions";
		auto inventory = [&](Cursor instances)
		{
			++catalog.cursor.revision;
			catalog.instances = instances;
			catalog.observed = catalog.equipment_observed = instances.revision != 0;
			f.requests<WatchArsenal>(1).front()->send(catalog);
			f.tick();
		};
		auto mounted = [&]
		{
			w.publish(w.desktop.data());
			auto frame = test::take(tree.update());
			std::string text;
			auto visit = [&](auto& self, ui::ir::Snapshot const& node) -> void
			{
				auto& body = *node->body;
				for (unsigned i = 0; i < body.size(); ++i)
					if (auto label = body[i].op.label()) text += label->text + "\n";
				for (auto& child : node->children) self(self, child);
			};
			visit(visit, frame);
			return text;
		};
		inventory({31, 8});
		f.publish(70);
		f.open();
		auto& p = w.planner;
		auto owned = f.result(70);
		owned.basis = FormaPlan::Basis::owned;
		owned.target = R"({"definition_id":"/gun","instance_id":"copy","capacity":60,
			"topology":{"regions":[{"slots":[
				{"id":"new-left","role":"mod","planner":true},
				{"id":"new-right","role":"mod","player_index":3,"planner":true},
				{"id":"arcane-1","role":"arcane","unlocked":false}]}]}})";
		owned.slots = {{"new-right", "madurai", "none"}, {"new-left", "none", "madurai"}};
		owned.operations = {{"new-right", "new-left", "none"}};
		owned.builds.back() = {"b", 60, 5, {{"new-right", "new-left", "madurai", 5}}};
		f.reads(70).front()->send(owned);
		f.tick();
		REQUIRE(p.plan());
		auto before = mounted();
		CHECK(before.contains("Verified owned copy"));
		CHECK(before.contains("Planned capacity: 5 / 60"));
		CHECK(before.contains("Original\n"));
		CHECK_FALSE(before.contains("New left\n"));
		p.display(MemberPage::planned);
		auto after = mounted();
		CHECK(after.contains("New left\n"));
		CHECK(after.contains("New right\n"));
		CHECK(after.contains("Locked\n"));
		CHECK_FALSE(after.contains("Original\n"));
		CHECK(p.group()->slots.front().id == "original");
		CHECK(p.group()->members.back().mods.front().slot == "original");
		auto previous = p.plan();
		inventory({31, 8}); // count-only change
		f.requests<PlanBuild>(0);
		CHECK(p.plan() == previous);
		inventory({31, 9}); // different instances revision, no change to this copy
		f.requests<PlanBuild>(0);
		CHECK(p.plan() == previous);
		auto& solve = f.solve();
		inventory({31, 10});
		CHECK(p.busy());
		CHECK(p.plan() == previous);
		solve.send(owned);
		f.tick();
		CHECK(p.page() == MemberPage::planned);
		f.requests<PlanBuild>(0);
		inventory({});
		f.reads(70).front()->send(std::unexpected(Fault::expired));
		f.tick();
		CHECK_FALSE(p.plan());
		CHECK(p.page() == MemberPage::current);
		inventory({31, 11});
		f.reads(70).front()->send(owned);
		f.tick();
		REQUIRE(p.plan());
		f.publish(0);
		CHECK_FALSE(p.plan());
		f.solve().send(f.result(71)); // confirmed missing or replaced copy
		f.publish(71);
		CHECK(mounted().contains("Saved baseline only"));
		inventory({});
		f.requests<PlanBuild>(0);
		CHECK(mounted().contains("Saved baseline only"));
		f.publish(0); // consumed catalog evidence withdrawn
		f.requests<PlanBuild>(0);
		CHECK_FALSE(p.plan());
		f.solve().send(f.result(72)); // unobserved inventory
		f.tick();
		CHECK(p.page() == MemberPage::planned);
		CHECK(mounted().contains("Saved baseline only"));
		f.requests<ReadGear>(0);
		f.requests<ReadUpgradeCards>(0);
		f.requests<PreviewBuild>(0);
	}

	TEST_CASE("Incomplete attempts are diagnostic and unstamped obsolete solutions never enable Planned")
	{
		PlanDesk f;
		f.connect();
		f.publish(0);
		f.open();
		auto& p = f.a;
		FormaPlan diagnostic;
		diagnostic.saved.emplace("g", 7);
		diagnostic.basis = FormaPlan::Basis::snapshot;
		diagnostic.detail = "Missing mod identity";
		f.solve().send(diagnostic);
		f.tick();
		REQUIRE(p.plan());
		CHECK(p.plan()->detail == diagnostic.detail);
		CHECK_FALSE(p.fit());
		CHECK(p.page() == MemberPage::current);
		f.solve().send(f.result(0));
		f.tick();
		CHECK_FALSE(p.plan());
		CHECK_FALSE(p.plan_issue().empty());
		f.publish(90);
		f.restore(90);
		auto saved = p.plan();
		REQUIRE(saved);
		f.solve().send(diagnostic);
		f.tick();
		CHECK(p.plan() == saved);
		CHECK(p.plan_issue().contains(diagnostic.detail));
		f.requests<PlanBuild>(0);
	}
	TEST_CASE("Account builds keeps the cross-equipment page and binds imports to the previewed row")
	{
		Fixture f;
		f.attach(31);
		Arsenal catalog{};
		catalog.cursor = {31, 1};
		catalog.version = "definitions";
		auto& gun = catalog.items.emplace_back();
		gun.id = "/pistol";
		gun.name = "Pistol";
		gun.category = "Secondary";
		gun.rank_limit = 30;
		f.next<WatchArsenal>().send(catalog);
		f.next<WatchArsenal>();
		REQUIRE(f.client.data().arsenal.value);
		PlanModel p;
		auto tick = [&]
		{
			p.advance(f.client, f.now, true);
		};
		auto lease = [&]
		{
			tick();
			f.next<AttachDesktop>().send(DesktopLease{31});
			tick();
			tick();
		};
		tick();
		p.show(PlannerTab::discover);
		p.discover.filter.set("Rifle");
		p.browse_account();
		REQUIRE_FALSE(p.picking_item());
		lease();
		f.next<OverframeSession>().send(OverframeProfile{});
		tick();
		p.search();
		CHECK_FALSE(p.busy());
		p.connect(PlanModel::Session::sign_in);
		lease();
		f.next<OverframeSession>().send(OverframeProfile{13, "Builder"});
		// Sign-in queues the private page after this turn's page read.
		tick();
		REQUIRE(p.profile->account == 13);
		REQUIRE(p.busy());
		lease();
		auto& mine = f.next<BrowseBuilds>();
		CHECK(mine.as<BrowseBuilds>().definition.empty());
		CHECK(mine.as<BrowseBuilds>().scope == PlanModel::Scope::mine);
		CHECK(mine.as<BrowseBuilds>().account == 13);
		mine.send(SourceBuilds{});
		tick();
		p.title.set("Test");
		p.use_source(PlanModel::Scope::favorites);
		lease();
		auto& favorites = f.next<BrowseBuilds>();
		CHECK(favorites.as<BrowseBuilds>().title == "Test");
		CHECK(favorites.as<BrowseBuilds>().scope == PlanModel::Scope::favorites);
		CHECK(favorites.as<BrowseBuilds>().definition.empty());
		favorites.send(SourceBuilds{
			2, {{1, "/rifle", "First", "Author", "", 2, 3}, {2, "/pistol", "Second", "Author", "", 3, 1}}, {}, {}, {}});
		tick();
		auto page = p.results();
		REQUIRE(page);
		for (auto gear : {std::string("/rifle"), std::string("/pistol")})
		{
			p.inspect(2);
			lease();
			auto& peer = f.next<PreviewBuild>();
			CHECK(peer.as<PreviewBuild>().account == 13);
			SourceBuilds detail{1, {{2, gear, "Second", "Author", "", 3, 1}}, std::string(64, 'f'), "overframe:2", {}};
			detail.member = R"({"id":"overframe:2","name":"Second","snapshot":{"definition_id":")" + gear + R"("}})";
			peer.send(std::move(detail));
			tick();
			CHECK(bool(p.preview()) == (gear == "/pistol"));
		}
		REQUIRE(p.preview());
		CHECK(p.discover.item->id == "/pistol");
		p.add(Builds{});
		REQUIRE(p.draft());
		CHECK(p.draft()->definition == "/pistol");
		p.back();
		p.back();
		CHECK(p.results() == page);
		CHECK(p.title() == "Test");
		CHECK(p.discover.item->id.empty());
		CHECK_FALSE(p.picking_item());
		p.refresh();
		lease();
		f.next<OverframeSession>().send(OverframeProfile{});
		tick();
		CHECK_FALSE(p.results());
		CHECK_FALSE(p.profile->account);
		CHECK(p.title().empty());
		p.back();
		CHECK(p.picking_item());
		CHECK(p.discover.filter() == "Rifle");
	}
} // namespace
