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
import retinue.wf.host;

namespace
{
	using namespace retinue;
	using namespace retinue::wf;
	constexpr char const* cases[]{"suggestion-scroll", "suggestion-repaint", "loading", "scene-change", "tooltip-move",
		"tooltip-price", "tooltip-toggle"};

	struct Warframe : bench::Trace
	{
		Interaction app;
		std::string_view name;
		Panel suggestions, rewards;
		ui::Point point{};
		double limit{}, step{12}, before{};

		Warframe(bench::Options const& options) : name(options.name)
		{
			if (name.starts_with("tooltip-"))
			{
				app.model.tooltip.set(
					PriceTag{{"Prime part", 15, unsigned(options.size.width), unsigned(options.size.height),
								 {60, 10, 420, 180}, {70, 20, 140, 60}, 1},
						Badges{true, true, false}, true, 8, false});
				return;
			}
			auto panel = std::make_shared<RelicPanel>();
			if (name == "loading")
			{
				panel->message = "Loading relic rewards";
				app.model.relic.set(panel);
				return;
			}
			auto rows = std::make_shared<std::vector<Suggestion>>();
			for (unsigned i = 0; i < 32; ++i)
				rows->push_back({i + 1, "Lith B" + std::to_string(i + 1), std::to_string(i % 12 + 1) + "x",
					std::to_string(i + 5), "25", i % 3 == 0, i % 5 == 0});
			panel->kind = RelicPanel::Kind::suggestions;
			panel->suggestions = rows;
			panel->traces = "835";
			suggestions = panel;
			auto other = std::make_shared<RelicPanel>();
			other->kind = RelicPanel::Kind::rewards;
			for (unsigned i = 0; i < 4; ++i)
			{
				auto& card = other->rewards.emplace_back();
				card.name = i == 0 ? "Forma Blueprint" : "Akstiletto Prime Barrel";
				card.platinum = i * 3;
				card.ducats = 15;
				card.best = i == 3;
			}
			rewards = other;
			app.model.relic.set(suggestions);
			app.model.interactive.set(true);
		}

		Status input(unsigned n, ui::Time now, session::Controls& controls, ui::Interaction& input) override
		{
			if (name == "suggestion-scroll")
			{
				before = app.model.scroll();
				if (before + step > limit || before + step < 0) step = -step;
				return controls.deliver(input, session::Wheel{point, step, false}, now);
			}
			if (name == "scene-change") app.model.relic.set(n % 2 ? rewards : suggestions);
			if (name.starts_with("tooltip-"))
			{
				auto tag = *app.model.tooltip();
				if (name == "tooltip-move")
				{
					auto offset = n % 2 ? 32 : -32;
					for (int edge : {0, 2})
					{
						tag.hover.panel[edge] += offset;
						tag.hover.price[edge] += offset;
					}
				}
				else if (name == "tooltip-toggle") tag.platinum = n % 2 ? std::nullopt : std::optional{8u};
				else tag.platinum = 8 + n % 10;
				app.model.tooltip.set(std::move(tag));
			}
			return {};
		}
		Status accepted(unsigned n, ui::Interaction const& input, bench::Run& run) override
		{
			if (input.accepted()->ink->bounds().empty()) return fail(Errc::invalid, "empty Warframe overlay", n);
			if (!name.starts_with("suggestion-")) return {};
			if (!n)
			{
				auto list = bench::lower_list(input);
				if (!list) return std::unexpected(list.error());
				limit = list->maximum;
				point = {list->viewport.x + 40, list->viewport.y + 26};
				run.items = suggestions->suggestions->size();
			}
			else if (name == "suggestion-scroll")
			{
				auto area = input.accepted()->scroll_at(point);
				if (!area || std::abs(area->offset - before - step) > .001)
					return fail(Errc::invalid, "suggestion did not scroll", n);
			}
			return {};
		}
	};

	Result<bench::Run> replay(bench::Options const& options)
	{
		auto art = open_art();
		if (!art) return std::unexpected(art.error());
		Warframe trace(options);
		auto scale = options.scale / 100.;
		Viewport view{
			int(std::lround(options.size.width / scale)), int(std::lround(options.size.height / scale)), scale};
		auto tree = trace.app.model.compose(*art, view);
		compute::Executor executor(2, 3);
		return bench::measure(options, executor, trace.app, tree, (*art)->fonts, trace, scale, 60);
	}
} // namespace

int main(int argc, char** argv)
{
	return retinue::bench::run(argc, argv, "bench-wfcompanion", cases, {1920, 1080}, replay);
}
