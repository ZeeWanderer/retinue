#include <array>
#include <cmath>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import retinue.test.frames;
import retinue.poe2.companion.overlay;

namespace
{
	using namespace retinue;
	using namespace retinue::poe2::companion;
	constexpr char const* cases[]{"listing-scroll", "listing-hover", "evaluate-repaint", "scale-change", "replacement"};
	constexpr unsigned count = 32;

	struct Evaluate : bench::Trace
	{
		Panels panels{Workspace{}};
		std::string_view name;
		ui::Point point{};
		double scale, stride{}, step{}, expected{}, limit{}, previous_width{};

		Evaluate(bench::Options const& options) : name(options.name), scale(options.scale / 100.)
		{
			panels.model.update(
				[&](Model& m)
				{
					m.files.settings.scale = scale;
					m.open(Panel::evaluate);
					auto& trade = m.front().trade_view;
					auto& item = trade.item.emplace();
					item.name = "Gloom Finger";
					item.base = "Gold Ring";
					item.rarity = "Rare";
					item.level = 82;
					for (auto text : {"+80 to maximum Life", "+35% to Fire Resistance", "+28% to Cold Resistance"})
					{
						auto& mod = item.modifiers.emplace_back();
						mod.id = std::to_string(item.modifiers.size());
						mod.section = "explicit";
						mod.text = text;
						mod.resolution = "resolved";
						mod.fuzzy.min = 20;
					}
					trade.draft.league = "Example League";
					trade.draft.currency = "exalted";
					trade.draft.sort = "price";
					auto& table = trade.results.emplace();
					table.total = count;
					for (unsigned i = 0; i < count; ++i)
					{
						auto& listing = table.listings.emplace_back();
						listing.item = item;
						listing.item.name.clear();
						listing.item.level = 80 + i % 5;
						listing.amount = i + 3;
						listing.currency = "exalted";
						listing.online = true;
						listing.account = "Seller" + std::to_string(i);
						listing.whisper = "Example";
					}
					trade.expanded = true;
					return true;
				});
		}
		Status input(unsigned n, ui::Time now, session::Controls& controls, ui::Interaction& input) override
		{
			if (name == "listing-scroll")
			{
				if (expected + step > limit || expected + step < 0) step = -step;
				expected += step;
				return controls.deliver(input, session::Wheel{point, step, false}, now);
			}
			if (name == "listing-hover")
			{
				auto next = point;
				next.y += n % 2 * stride;
				return controls.deliver(input, session::Pointer{session::Pointer::Phase::move, next}, now);
			}
			if (name == "scale-change" || (name == "replacement" && n % 24 == 1))
				panels.model.update(
					[&](Model& m)
					{
						if (name == "scale-change") m.files.settings.scale = n % 2 ? scale - .1 : scale;
						else m.front().trade_view.expanded = !m.front().trade_view.expanded;
						return true;
					});
			return {};
		}

		Status accepted(unsigned n, ui::Interaction const& input, bench::Run& run) override
		{
			auto bounds = input.accepted()->hit_bounds();
			if (bounds.empty()) return fail(Errc::invalid, "missing Evaluate panel", n);
			if (name == "scale-change" && n && std::abs(bounds.width - previous_width) < 1)
				return fail(Errc::invalid, "Evaluate did not rescale", n);
			previous_width = bounds.width;
			if (!n)
			{
				auto area = bench::lower_list(input);
				if (!area) return std::unexpected(area.error());
				run.items = count;
				stride = area->content_height / count;
				if (stride < 1 || area->viewport.height < 2 * stride)
					return fail(Errc::invalid, "two visible listings required");
				run.visible = std::size_t(area->viewport.height / stride);
				limit = area->maximum;
				step = stride / 3;
				point = {area->viewport.x + 20, area->viewport.y + stride * .5};
				return {};
			}
			if (name == "listing-scroll" || name == "listing-hover")
			{
				auto list = input.accepted()->scroll_at(point);
				if (!list || std::abs(list->offset - expected) > .001)
					return fail(Errc::invalid, "results did not follow input", n);
				first = std::size_t((expected + .001) / stride);
				auto y = point.y + (name == "listing-hover" ? n % 2 * stride : 0.);
				auto row = unsigned(std::floor((list->offset + y - list->viewport.y) / stride));
				if (panels.model->front().comparison() != row)
					return fail(Errc::invalid, "comparison did not follow listing", n);
			}
			return {};
		}
	};

	Result<bench::Run> replay(bench::Options const& options)
	{
		auto art = open_art();
		if (!art) return std::unexpected(art.error());
		Evaluate trace(options);
		if (overlay_scale(options.size.width, options.size.height, trace.scale) != trace.scale)
			return fail(Errc::invalid, "window limits requested Evaluate scale");
		auto tree = overlay(trace.panels, *art, options.size.width, options.size.height);
		compute::Executor executor(2, 3);
		return bench::measure(options, executor, trace.panels, tree, (*art)->fonts, trace, 1, 60);
	}
} // namespace

int main(int argc, char** argv)
{
	return retinue::bench::run(argc, argv, "bench-poe2companion", cases, {1920, 1080}, replay);
}
