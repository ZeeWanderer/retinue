#include <doctest/doctest.h>
#include <optional>
#include <string>
import retinue.wfgui.shell.navigation;

using namespace retinue::wfgui;

TEST_CASE("A narrow Market drawer is not a page or a permanent rail preference")
{
	Navigation n;
	CHECK(n.interests().activity);
	REQUIRE(n.select(Page::inventory));
	n.resize(1024);
	CHECK_FALSE(n.visible());
	REQUIRE(n.prices({"item", "Name", "canonical"}));
	CHECK(n.drawer());
	CHECK(n.page() == Page::inventory);
	CHECK_FALSE(n.interests().activity);
	n.present(Layer::menu);
	CHECK(n.outside_press());
	CHECK(n.drawer());
	CHECK(n.outside_press());
	CHECK_FALSE(n.visible());
	CHECK_FALSE(n.outside_press());
	n.resize(1240);
	CHECK(n.visible());
	CHECK(n.listing()->slug == "canonical");
	CHECK(n.show(Rail::activity));
	CHECK(n.interests().activity);
	n.toggle_right();
	CHECK_FALSE(n.interests().activity);
}

TEST_CASE("Cross-page targets survive focus and are replaced only by explicit jumps")
{
	Navigation n;
	REQUIRE(n.relics(Family::all, ItemTarget{"weapon/path", "Blueprint", "slug"}));
	n.present(Layer::modal);
	CHECK(n.outside_press());
	CHECK_FALSE(n.select(Page::builds));
	CHECK_FALSE(n.show(Rail::market));
	CHECK(n.escape());
	CHECK(n.select(Page::builds));
	CHECK(n.interests().builds);
	CHECK_FALSE(n.interests().relic_family);
	CHECK(n.select(Page::relics));
	REQUIRE(n.reward());
	CHECK(n.reward()->id == "weapon/path");
	CHECK(n.relics(Family::vanguard));
	CHECK(*n.interests().relic_family == "vanguard");
	CHECK_FALSE(n.reward());
	auto omnia = fissure_family("Omnia");
	REQUIRE(omnia);
	CHECK(n.relics(*omnia));
	CHECK(*n.interests().relic_family == "all");
	CHECK_FALSE(fissure_family("Unknown"));
}
