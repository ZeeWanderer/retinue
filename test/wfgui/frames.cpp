#include <algorithm>
#include <array>
#include <cmath>
#include <expected>
#include <optional>
#include <string_view>
#include <utility>

import retinue.test.frames;
import retinue.wfgui.app;
import retinue.wfgui.examples;

namespace
{
	using namespace retinue;
	using namespace retinue::wfgui;
	using Move = session::Pointer;
	constexpr char const* cases[]{"foundry", "mastery", "inventory", "relics", "hover", "foundry-repaint",
		"relics-repaint", "drag", "drag-over-grid", "rails", "foundry-reflow", "detent", "idle"};

	struct Desktop : bench::Trace
	{
		Workbench& app;
		Page page;
		DesktopState data;
		std::string_view name;
		ui::Point a{}, b{}, thumb{}, last{};
		double before{}, step{}, travel{}, previous_width{};
		bool drag;
		Desktop(Workbench& app, Page page, bench::Options const& options)
			: app(app), page(page), data(example(page, 0, 6)), name(options.name), step(14. * options.scale / 100),
			  drag(name.starts_with("drag"))
		{
			ticks = name == "idle" || name == "detent";
		}

		Status input(unsigned n, ui::Time now, session::Controls& controls, ui::Interaction& input) override
		{
			if (name.ends_with("-repaint") || name == "idle" || name == "foundry-reflow") return {};
			if (name == "rails")
			{
				if (n % 16 == 1)
					app.navigate(
						[](Navigation& nav)
						{
							nav.toggle_left();
							nav.toggle_right();
						});
				return {};
			}
			if (name == "hover") return controls.deliver(input, Move{Move::Phase::move, n % 2 ? b : a}, now);
			auto& geometry = app.collection(page).accepted;
			before = geometry.offset;
			if (name == "detent")
			{
				// Eight fractional events make one detent. Let the curve settle before reversing.
				if ((n - 1) % 40 >= 8) return {};
				auto delta = (n - 1) / 40 % 2 ? -.125 : .125;
				auto ok = controls.deliver(input, session::Wheel{a, delta, true}, now);
				if (!ok) return ok;
				if (!controls.moving()) return fail(Errc::invalid, "wheel animation did not start", n);
				return {};
			}
			if (drag)
			{
				if (n == 1)
				{
					auto ok = controls.deliver(input, Move{Move::Phase::press, thumb, ui::PointerButton::primary}, now);
					if (!ok) return ok;
				}
				for (unsigned i = 1; i <= 8; ++i)
				{
					auto phase = ((n - 1) * 8 + i) % 512;
					auto y = thumb.y + travel * std::min(phase, 512 - phase) / 256.;
					auto x = name == "drag-over-grid" ? a.x : thumb.x;
					last = {x, y};
					auto ok = controls.deliver(input, Move{Move::Phase::move, last}, now);
					if (!ok) return ok;
				}
				return {};
			}
			if (before + step > geometry.content - geometry.viewport || before + step < 0) step = -step;
			return controls.deliver(input, session::Wheel{a, step, false}, now);
		}
		void resize(paint::Extent size) override
		{
			app.resize(size, 1, false);
		}
		void publish() override
		{
			app.publish(data);
		}

		Status finish(ui::Time now, session::Controls& controls, ui::Interaction& input) override
		{
			if (!drag) return {};
			auto ok = controls.deliver(input, Move{Move::Phase::release, last, ui::PointerButton::primary}, now);
			if (!ok) return ok;
			if (input.captured().control) return fail(Errc::invalid, "thumb remained captured after release");
			return {};
		}

		Status accepted(unsigned n, ui::Interaction const& input, bench::Run& run) override
		{
			auto& geometry = app.collection(page).accepted;
			if (!geometry.grid || !geometry.visibleItems || geometry.visibleItems->end <= geometry.visibleItems->first)
				return fail(Errc::invalid, "no cards in accepted frame", n);
			first = geometry.visibleItems->first;
			if (!n)
			{
				if (name == "detent" && geometry.content - geometry.viewport < 60)
					return fail(Errc::invalid, "one detent requires 60 scrollable units");
				run.items = geometry.grid->count;
				run.columns = geometry.grid->columns;
				run.visible = geometry.visibleItems->end - first;
				auto regions = input.accepted()->inspect();
				auto point = [&](std::string_view label, ui::Point& dst)
				{
					auto i = std::ranges::find(regions, label, &ui::RegionBounds::name);
					if (i == regions.end()) return false;
					auto r = i->visible;
					dst = {r.x + r.width / 2, r.y + r.height / 2};
					return true;
				};
				if (name == "hover" ? !(point("page.filter", a) && point("rail.alerts", b)) : !point("page.grid", a))
					return fail(Errc::invalid, "desktop workload target missing");
				if (drag || name == "rails")
				{
					auto area = input.accepted()->scroll_at(a);
					if (!area || area->thumb.empty()) return fail(Errc::invalid, "grid track missing");
					thumb = {area->thumb.x + area->thumb.width / 2, area->thumb.y + area->thumb.height / 2};
					travel = area->track.height - area->thumb.height;
					previous_width = area->viewport.width;
				}
			}
			else if (name == "idle")
			{
				if (geometry.offset != 0) return fail(Errc::invalid, "idle grid moved", n);
			}
			else if (name == "foundry-reflow")
			{
				if (input.accepted()->size.width != app.screen->width || app.displayed_scale() != app.scale())
					return fail(Errc::invalid, "grid did not follow configured width", n);
			}
			else if (name == "detent")
			{
				auto phase = (n - 1) % 40;
				bool reverse = (n - 1) / 40 % 2;
				auto progress = reverse ? 60. - geometry.offset : geometry.offset;
				if (progress < -.001 || progress > 60.001 ||
					(reverse ? geometry.offset > before + .001 : geometry.offset < before - .001) ||
					(phase == 0 && progress > .001) || (phase == 8 && !(progress > 0 && progress < 60)) ||
					(phase >= 32 && std::abs(progress - 60) > .001))
					return fail(Errc::invalid, "grid did not follow the wheel curve", n);
			}
			else if (name == "rails")
			{
				if (n % 16 == 12)
				{
					auto grid = input.accepted()->scroll_at(a);
					if (!grid || std::abs(previous_width - grid->viewport.width) < 1)
						return fail(Errc::invalid, "rails did not resize the accepted grid", n);
					previous_width = grid->viewport.width;
				}
			}
			else if (drag)
			{
				if (!input.captured().control || std::abs(geometry.offset - before) < .001)
					return fail(Errc::invalid, "grid did not follow the captured thumb", n);
			}
			else if (name != "hover" && !name.ends_with("-repaint") && std::abs(geometry.offset - before - step) > .001)
				return fail(Errc::invalid, "accepted grid did not follow input", n);
			return {};
		}
	};

	Result<bench::Run> replay(bench::Options const& options)
	{
		auto resources = Resources::open();
		if (!resources) return std::unexpected(resources.error());
		Preferences prefs({}, options.scale);
		Workbench w(*resources, prefs, nullptr);
		w.resize(options.size, 1, false);
		if (w.displayed_scale() != options.scale) return fail(Errc::invalid, "window limits requested UI scale");
		auto page = options.name.starts_with("relics") ? Page::relics :
		            options.name == "mastery"          ? Page::mastery :
		            options.name == "inventory"        ? Page::inventory :
		                                                 Page::foundry;
		w.select(page);
		Desktop desktop(w, page, options);
		desktop.publish();
		auto tree = w.compose();
		compute::Executor executor(4, 2);
		return bench::measure(options, executor, w, tree, resources->fonts, desktop);
	}
} // namespace

int main(int argc, char** argv)
{
	return retinue::bench::run(argc, argv, "bench-wfgui", cases, {1600, 950}, replay);
}
