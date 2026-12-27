#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <doctest/doctest.h>
import retinue.test;
import retinue.wfgui.app;

using namespace retinue;
using namespace std::chrono_literals;
using wfgui::Preferences;
namespace fs = std::filesystem;
namespace
{
	struct Documents
	{
		std::string root = (fs::temp_directory_path() / "retinue-preferences-XXXXXX").string();
		fs::path file;
		Documents()
		{
			REQUIRE(::mkdtemp(root.data()));
			file = fs::path(root) / "gui.json";
		}
		~Documents()
		{
			std::error_code ec;
			fs::remove_all(root, ec);
		}
	};
} // namespace

TEST_CASE("Independent desktops merge only edited keys, including while a save is in flight")
{
	Documents doc;
	std::ofstream(doc.file) << R"({"favorites":["a"],"ui_scale":115,"extra":"untouched"})";
	Preferences a(doc.file), b(doc.file, 145);
	CHECK(a.scale() == 115);
	CHECK(b.scale() == 145);
	compute::Executor pool(1);
	auto now = Preferences::Time::clock::now();
	a.scale(125, now);
	a.toggle("a", now);
	a.toggle("b", now);
	REQUIRE(a.flush(pool));
	b.toggle("c", now);
	b.advance(pool, now + 250ms);
	b.toggle("d", now + 251ms);
	REQUIRE(b.flush(pool));
	Preferences read(doc.file);
	CHECK(read.error().empty());
	CHECK(read.scale() == 125);
	CHECK_FALSE(read.favorite("a"));
	CHECK(read.favorite("b"));
	CHECK(read.favorite("c"));
	CHECK(read.favorite("d"));
	std::string contents;
	std::getline(std::ifstream(doc.file), contents);
	CHECK(contents.contains("untouched"));
	struct stat before{}, after{};
	REQUIRE(::stat(doc.file.c_str(), &before) == 0);
	read.toggle("e", now);
	read.toggle("e", now);
	REQUIRE(read.flush(pool));
	REQUIRE(::stat(doc.file.c_str(), &after) == 0);
	CHECK(before.st_ino == after.st_ino);
}

TEST_CASE("First launch persists real edits but a capture never opens a document")
{
	Documents doc;
	compute::Executor pool(1);
	Preferences isolated({}, 120);
	isolated.toggle("part", {});
	isolated.scale(75, {});
	CHECK_FALSE(isolated.dirty());
	CHECK_FALSE(fs::exists(doc.file));
	Preferences saved(doc.file, 120);
	saved.toggle("part", {});
	REQUIRE(saved.flush(pool));
	Preferences read(doc.file);
	CHECK(read.scale() == 100);
	CHECK(read.favorite("part"));
}

TEST_CASE("Malformed local preferences cannot be destroyed by the first edit")
{
	Documents doc;
	std::ofstream(doc.file) << "broken";
	compute::Executor pool(1);
	Preferences prefs(doc.file);
	CHECK_FALSE(prefs.error().empty());
	prefs.toggle("part", {});
	CHECK_FALSE(prefs.flush(pool));
	CHECK(prefs.dirty());
	std::string disk;
	std::getline(std::ifstream(doc.file), disk);
	CHECK(disk == "broken");
}

TEST_CASE("Restored scale and favorites drive desktop layout, filters and projections across launches")
{
	using namespace wfgui;
	Documents doc;
	std::ofstream(doc.file) << R"({"favorites":["/part"],"ui_scale":200})";
	Resources art;
	compute::Executor pool(1);
	DesktopState data;
	auto stock = std::make_shared<service::Arsenal>();
	stock->observed = stock->equipment_observed = true;
	auto& item = stock->items.emplace_back();
	item.id = "/tool";
	item.name = "Tool";
	item.owned = 1;
	item.rank = 24;
	item.rank_limit = 30;
	item.mastery_per_rank = 100;
	item.components = {{"/part", "Handle", "", "handle", 1, 1}};
	data.arsenal.value = stock;
	{
		Preferences prefs(doc.file);
		Workbench w(art, prefs, nullptr);
		auto min = w.minimum_size();
		CHECK(min.width == 1280);
		CHECK(min.height == 920);
		w.resize(min, 1.25, false);
		CHECK(w.screen->scale == 2);
		CHECK(w.navigation->compact());
		w.resize({800, 540}, 2, true);
		CHECK(w.displayed_scale() == 117);
		CHECK(w.scale() == 200);
		CHECK_FALSE(prefs.dirty());
		w.resize({2400, 1200}, 2, false);
		CHECK(w.displayed_scale() == 200);
		CHECK(w.navigation->supports_dock());
		w.resize({800, 540}, 2, true);
		w.zoom_out();
		CHECK(w.displayed_scale() == 115);
		w.select(Page::foundry);
		auto& foundry = w.collection(Page::foundry);
		foundry.toggle(Facet::favorite);
		w.publish(data);
		REQUIRE(foundry.catalog()->rows->size() == 1);
		CHECK_FALSE(foundry.catalog()->rows->front().favorite);
		w.select(Page::mastery);
		auto& mastery = w.collection(Page::mastery);
		mastery.toggle(Facet::favorite);
		w.publish(data);
		CHECK(mastery.catalog()->rows->empty());
		CHECK(mastery.catalog()->progress.favored == 0);
		w.toggle_favorite("/tool");
		w.publish(data);
		REQUIRE(mastery.catalog()->rows->size() == 1);
		CHECK(mastery.catalog()->rows->front().favorite);
		CHECK(mastery.catalog()->progress.favored == 600);
		w.toggle_favorite("/part");
		REQUIRE(prefs.flush(pool));
	}
	Preferences restored(doc.file);
	Workbench next(art, restored, nullptr);
	next.resize({800, 540}, 1, false);
	CHECK(next.displayed_scale() == 115);
	CHECK(next.favorite("/tool"));
	CHECK_FALSE(next.favorite("/part"));
	next.select(Page::foundry);
	next.publish(data);
	auto& rows = *next.collection(Page::foundry).catalog()->rows;
	REQUIRE(rows.size() == 1);
	CHECK(rows.front().favorite);
}
