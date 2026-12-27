#include <algorithm>
#include <args.hxx>
#include <array>
#include <charconv>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import retinue.wfgui.app;
import retinue.wfgui.capture;
import retinue.wfgui.examples;
import retinue.arguments;
import retinue.compute;
import retinue.paths;
import retinue.preview;
import retinue.browser;

namespace
{
	using namespace retinue;
	using namespace retinue::wfgui;

	constexpr std::array pages{"foundry", "mastery", "inventory", "relics", "market", "builds", "settings"};
	Status run(std::string const& initial, std::optional<unsigned> scale, paint::Extent extent,
		std::string const& output, bool live, CaptureOptions const& options)
	{
		unsigned category = initial == "inventory:mods"    ? 2 :
		                    initial == "inventory:arcanes" ? 3 :
		                    initial == "inventory:sets"    ? 5 :
		                                                     0;
		auto tab = initial == "builds:equipment" ? PlannerTab::equipment :
		           initial == "builds:discover"  ? PlannerTab::discover :
		                                           PlannerTab::groups;
		bool plan = (((initial == "builds:plan" || initial == "builds:stats") && !live) || initial == "builds:card") &&
		            !output.empty();
		bool book = (initial == "market:book" || initial == "market:search") && !live && !output.empty();
		bool orders = book || ((initial == "market:orders" || options.order) && !output.empty());
		bool loading = initial == "foundry:loading" && !live && !output.empty();
		bool popup = (initial == "foundry:part" || initial == "foundry:filters" || initial == "mastery:filters" ||
						 initial == "inventory:filters" || initial == "relics:filters" || initial == "mastery:menu" ||
						 initial == "inventory:menu" || initial == "relics:menu") &&
		             !output.empty();
		bool confirm = initial == "settings:confirm" && !output.empty();
		bool activity = loading || initial == "foundry:activity";
		auto key = std::string_view(initial);
		if (activity || popup || category || orders || confirm || tab != PlannerTab::groups || plan)
			key = key.substr(0, key.find(':'));
		auto page = std::ranges::find(pages, key);
		if (page == pages.end() && (initial != "all" || output.empty())) return fail(Errc::invalid, "unknown page");
		if (options.category && category) return fail(Errc::invalid, "category already selected by page");
		category = options.category.value_or(category);
		bool interaction = popup || confirm || (initial == "builds:card" && options.hover.empty());
		if ((interaction && (!options.animation.empty() || !options.hover.empty())) ||
			(!options.animation.empty() && !options.hover.empty()))
			return fail(Errc::invalid, "choose one preview interaction");
		if (page != pages.end())
		{
			if (auto ok = options.validate(Page(page - pages.begin()), category, live); !ok) return ok;
		}
		else
		{
			if (auto ok = options.validate(Page::settings, 0, live); !ok) return ok;
		}
		auto art = Resources::open();
		if (!art) return std::unexpected(art.error());
		std::string thumbnails;
		std::filesystem::path preferences;
		if (output.empty())
		{
			auto paths = session::Paths::discover();
			if (!paths) return std::unexpected(paths.error());
			preferences = paths->config / "games/warframe/gui.json";
			thumbnails = paths->cache / "games/warframe/thumbnails";
		}
		compute::Executor executor(4, 2);
		auto artwork = session::Artwork::open(
			executor,
			[](Error const& error)
			{
				auto what = error.operation;
				std::fprintf(
					stderr, "wfgui: thumbnail skipped: %.*s (%u)\n", int(what.size()), what.data(), error.detail);
			},
			thumbnails);
		if (!artwork) return std::unexpected(artwork.error());
		if (!output.empty())
		{
			Preferences isolated({}, scale);
			for (unsigned i = 0; i < pages.size(); ++i)
			{
				if (initial != "all" && page != pages.begin() + i) continue;
				Workbench w(*art, isolated, live ? artwork->get() : nullptr);
				w.resize(extent, 1, false);
				w.select(Page(i));
				if (activity) w.navigate([](Navigation& n) { n.show(Rail::activity); });
				options.prepare(w, category);
				DesktopState data;
				if (!live)
				{
					data = example(Page(i), category);
					if (loading)
					{
						data.calendar = {};
						data.fissures = {};
						data.notifications = {};
					}
					if (orders) example_orders(data);
					if (book) example_book(w, data, initial == "market:search");
					w.publish(data);
					if (initial == "market:search") w.lookup.move(true);
				}
				if (Page(i) == Page::builds) w.planner.show(tab);
				if (initial == "builds:card" && options.selection.empty())
				{
					SavedMember::Mod mod{"Galvanized Hell", "madurai", "mod-1", 10, 14, 7, "", "Rare", "galvanized",
						"WeaponFireIterationsSPMod.jpg", "Shotgun",
						"+110% Multishot\nOn Kill:\n+30% Multishot for 20s. Stacks up to 4x.", 10};
					auto group = std::make_shared<BuildGroup>();
					group->info = {
						"demo", 1, "Shotguns", live ? "/Lotus/Weapons/Tenno/Shotgun/PrimeBoar" : "Boar Prime", 1, {}};
					group->layout = "primary";
					SavedMember::Mod point{"Primed Point Blank", "madurai", "mod-2", 10, 14, 2, "", "Legendary",
						"standard", "", "Shotgun", "+165% Damage", 10};
					SavedMember::Mod long_card{"Galvanized Savvy", "vazarin", "mod-3", 10, 12, 3, "", "Rare",
						"galvanized", "", "Shotgun",
						"+80% Status Chance\n\nOn Kill:\n+40% Direct Damage per Status "
						"Type affecting the target for 20s.\nStacks up to 2x.",
						10};
					group->members.push_back({"A", "Multishot", "", {mod, point, long_card}});
					w.planner.group.set(group);
					w.planner.selected.set("A");
				}
				else if (plan && !live) example_plan(w.planner, initial == "builds:stats");
				auto path = std::filesystem::path(output);
				if (initial == "all") path /= std::string(pages[i]) + ".png";
				auto action = interaction ? std::string_view(initial) : std::string_view{};
				if (auto ok = capture(executor, w, extent, path, action, options, category, data); !ok) return ok;
			}
			return {};
		}
		Preferences prefs(preferences, scale);
		auto display = wayland::Display::connect();
		if (!display) return std::unexpected(display.error());
		Workbench w(*art, prefs, artwork->get());
		w.desktop.thumbnails(executor, std::move(thumbnails));
		if (category) w.collection(Page::inventory).edit([&](Filter& f) { f.category = category; });
		w.select(Page(page - pages.begin()));
		w.planner.show(tab);
		auto surface = wayland::Window::open(*display, executor,
			{.application = "wfgui",
				.title = "Retinue - Warframe",
				.initial = extent,
				.controller = &w,
				.resize_border = [&w] { return w.resize_border(); }});
		if (!surface) return std::unexpected(surface.error());
		auto& window = **surface;
		w.surface = &window;
		window.minimum_size(w.minimum_size());
		w.resize(window.configured_extent(), window.scale(), false);
		if (activity) w.navigate([](Navigation& n) { n.show(Rail::activity); });
		if (auto ok = window.mount(w.compose(), art->fonts); !ok) return ok;
		session::Poll poll;
		session::Operation<int> browser;
		auto drive = [&]() -> Status
		{
			while (!window.closed() && !w.closing)
			{
				auto now = Time::clock::now();
				if (auto ok = window.deliverInput(now); !ok) return ok;
				if (w.closing) break;
				w.resize(window.configured_extent(), window.scale(), window.maximized());
				w.desktop.advance(now, poll, w.demand());
				w.planner.advance(w.desktop, now, w.navigation->page() == Page::builds);
				if (auto opened = browser.take(); opened && (!*opened || **opened != 0))
					w.banner.set("Could not open the browser");
				if (!browser.busy() && !w.website.empty())
				{
					if (!session::open_browser(browser, executor, std::exchange(w.website, {})))
						w.banner.set("Could not open the browser");
				}
				prefs.advance(executor, now);
				w.publish(w.desktop.data());
				if (auto ok = window.advance(now); !ok) return ok;
				if (auto ok = (*artwork)->advance(now, w.desktop.data().epoch); !ok) return ok;
				w.desktop.images((*artwork)->take_outcomes(), now);
				poll.clear();
				w.desktop.watch(poll);
				w.planner.watch(poll);
				browser.watch(poll);
				(*artwork)->watch(poll);
				prefs.watch(poll);
				window.watch(poll);
				if (auto ok = display->dispatch(poll); !ok) return ok;
			}
			return {};
		};
		auto done = drive();
		if (auto saved = prefs.flush(executor); !saved) return saved;
		return done;
	}
} // namespace

int main(int argc, char** argv)
{
	arguments::Parser parser("wfgui", "Retinue for Warframe.");
	arguments::Option page(parser, "page",
		"foundry[:activity], mastery, inventory[:mods|:arcanes|:sets], relics, market, builds[:equipment|:discover] or settings; previews: all, :filters on collections, :menu on mastery/inventory/relics, foundry:part or :loading, market:orders, :edit, :remove, :book or :search, builds:plan, :stats or :card, settings:confirm",
		{"page"});
	arguments::Option scale(parser, "percent", "UI scale (75 to 200)", {"scale"});
	arguments::Option size(parser, "WxH", "Initial window or preview size", {"size"});
	arguments::Option output(parser, "path", "Preview PNG, or a directory for --page all", {"preview"});
	args::Flag live(
		parser, "live", "Use current service data in the preview (may show personal information)", {"live"});
	arguments::Option target(
		parser, "region", "Capture one visible region, e.g. page.grid or page.card#1 (zero based)", {"target"});
	arguments::Option report(
		parser, "path", "Write the accepted preview layout and visible target names as JSON", {"report"});
	arguments::Option hover(parser, "region", "Move the pointer over a named region in the preview", {"hover"});
	arguments::Option animation(
		parser, "action", "Preview a transition: left, right, both, search or category", {"animate"});
	arguments::Option elapsed(parser, "ms", "Time since preview interaction (0 to 10000 ms)", {"at-ms"});
	arguments::Option collapse(parser, "rails", "Start preview with left, right or both rails collapsed", {"collapse"});
	arguments::Option search(parser, "query", "Filter the preview collection or personal orders", {"search"});
	arguments::Option selection(parser, "name or ID",
		"Preview a saved group, equipment or public build ID with --live, or an order with market:edit or market:remove (no submission)",
		{"select"});
	arguments::Option listing(parser, "slug", "Show a public listing in the Market rail with --live", {"market-item"});
	arguments::Option offset(parser, "points", "Scroll the preview page by this many logical points", {"scroll"});
	arguments::Option category(parser, "index", "Select a preview category (zero based)", {"category"});
	arguments::Option from(parser, "index", "Starting category for --animate category (default 0)", {"from-category"});
	if (auto status = parser.parse(argc, argv)) return *status;
	auto initial = page ? args::get(page) : "foundry";
	bool single = target || report || hover || animation || elapsed || search || offset || category || from ||
	              selection || listing;
	if ((single && initial == "all") || ((single || live || collapse) && !output))
	{
		std::fputs("Specify --preview and a single page for targeted previews\n", stderr);
		return 2;
	}
	if (report)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		auto json = fs::absolute(args::get(report), ec).lexically_normal();
		if (ec || json == fs::absolute(args::get(output), ec).lexically_normal() || ec ||
			fs::equivalent(args::get(output), json, ec))
		{
			std::fputs("Choose different paths for the PNG and JSON files\n", stderr);
			return 2;
		}
	}
	CaptureOptions options;
	options.target = args::get(target);
	options.report = args::get(report);
	options.hover = args::get(hover);
	options.animation = args::get(animation);
	options.collapsed = args::get(collapse);
	options.query = args::get(search);
	options.selection = args::get(selection);
	options.listing = args::get(listing);
	if (initial == "market:edit") options.order = Intent::save;
	if (initial == "market:remove") options.order = Intent::remove;
	options.elapsed = animation ? 85 : hover ? 700 : 240;
	auto number = [](arguments::Option& option, unsigned& result)
	{
		auto& text = args::get(option);
		auto end = text.data() + text.size();
		auto r = std::from_chars(text.data(), end, result);
		return r.ec == std::errc{} && r.ptr == end;
	};
	if ((offset && !number(offset, options.scroll)) || (elapsed && !number(elapsed, options.elapsed)) ||
		(category && !number(category, options.category.emplace())) || (from && !number(from, options.from.emplace())))
	{
		std::fputs("Expected a non-negative integer for preview position, time or category\n", stderr);
		return 2;
	}
	auto extent = preview::dimensions(size ? args::get(size).c_str() : "1440x900", nullptr);
	if (!extent || extent->width < Screen::canvas.width || extent->height < Screen::canvas.height)
	{
		std::fputs("Invalid window size\n", stderr);
		return 2;
	}
	std::optional<unsigned> percent;
	if (scale)
	{
		auto& value = args::get(scale);
		auto end = value.data() + value.size();
		auto r = std::from_chars(value.data(), end, percent.emplace());
		if (r.ec != std::errc{} || r.ptr != end || *percent < 75 || *percent > 200)
		{
			std::fputs("Invalid UI scale\n", stderr);
			return 2;
		}
	}
	auto result = run(initial, percent, *extent, output ? args::get(output) : "", bool(live), options);
	if (result) return 0;
	auto message = result.error().operation;
	std::fprintf(stderr, "wfgui: %.*s (%u)\n", int(message.size()), message.data(), result.error().detail);
	return 1;
}
