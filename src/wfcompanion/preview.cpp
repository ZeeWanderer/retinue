module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wf.overlay;
import retinue.preview;
import retinue.wayland;
import retinue.compute;

namespace retinue::wf
{
	namespace
	{
		using namespace std::chrono_literals;
		using namespace std::string_view_literals;

		struct Scenario
		{
			std::string_view name;
			unsigned fps{}, seconds{};
		};
		constexpr Scenario cases[]{{"ducat-tooltip-loading"}, {"ducat-tooltip-unlisted"}, {"ducat-tooltip"},
			{"relic-loading", 10, 2}, {"relic-rewards"}, {"relic-suggestions", 5, 4}, {"notification"}};

		Panel suggestions()
		{
			auto panel = std::make_shared<RelicPanel>();
			panel->kind = RelicPanel::Kind::suggestions;
			panel->traces = "1842";
			auto rows = std::make_shared<std::vector<Suggestion>>();
			auto add =
				[&](std::string name, unsigned owned, bool vaulted, bool favorite, unsigned platinum, unsigned ducats)
			{
				rows->push_back({rows->size() + 1, std::move(name), std::to_string(owned) + "x",
					std::to_string(platinum), std::to_string(ducats), vaulted, favorite});
			};
			add("Axi A18", 7, false, true, 18, 31);
			add("Axi G15", 3, true, false, 16, 42);
			add("Axi L7", 12, false, false, 14, 36);
			add("Axi S17", 2, true, true, 13, 48);
			add("Axi T12", 5, true, false, 12, 39);
			add("Axi B9", 6, false, false, 10, 52);
			add("Axi M1", 1, true, false, 9, 25);
			add("Axi E2", 3, false, true, 8, 37);
			panel->suggestions = std::move(rows);
			return panel;
		}

		Result<Panel> rewards(Art const& art)
		{
			std::vector<RewardSlot> slots;
			RewardContext data;
			data.platinum = 124;
			data.ducats = 915;
			struct Piece
			{
				char const* name;
				unsigned owned, required = 1;
			};
			auto add = [&](std::string label, std::string slug, unsigned price, unsigned ducats, unsigned set,
						   bool crafted, bool vaulted, unsigned owned, unsigned required,
						   std::initializer_list<Piece> parts)
			{
				bool forma = slug == "forma_blueprint";
				slots.push_back({label, slug, forma, ducats});
				if (forma) data.forma_blueprints = owned;
				auto& item = data.items.emplace_back();
				item.slug = slug;
				item.part = service::Sale{slug, price, 60000};
				item.crafted = crafted;
				item.vaulted = vaulted;
				if (set) item.set_price = service::Sale{slug + "_set", set, 60000};
				for (auto part : parts)
				{
					bool current = label.contains(part.name) && part.name != "Blueprint"sv;
					item.components.push_back({current ? slug : "", part.name, {}, current ? required : part.required,
						current ? owned : part.owned});
				}
			};
			add("Lex Prime Barrel", "lex_prime_barrel", 15, 15, 78, false, true, 2, 2,
				{{"Blueprint", 1}, {"Barrel", 2, 2}, {"Receiver", 0}});
			add("Gara Prime Systems Blueprint", "gara_prime_systems_blueprint", 8, 100, 42, true, false, 1, 1,
				{{"Blueprint", 1}, {"Chassis", 1}, {"Neuroptics", 1}, {"Systems", 1}});
			add("Inaros Prime Systems Blueprint", "inaros_prime_systems_blueprint", 12, 100, 51, false, true, 0, 1,
				{{"Blueprint", 1}, {"Chassis", 0}, {"Neuroptics", 2}, {"Systems", 0}});
			add("Forma Blueprint", "forma_blueprint", 2, 0, 0, true, false, 4, 1, {});
			auto panel = project(slots, &data);
			for (auto& reward : panel->rewards)
			{
				for (auto& part : reward.parts)
				{
					auto name = part.name;
					name.front() += 'a' - 'A';
					auto sample = paint::Image::open((art.root / "preview" / (name + ".png")).c_str());
					if (!sample) return std::unexpected(sample.error());
					part.picture.set(std::make_shared<paint::Image>(std::move(*sample)));
				}
			}
			return panel;
		}

		Overlay fixture(std::string_view name, int width, int height)
		{
			Overlay overlay;
			if (name.starts_with("ducat-"))
			{
				float unit = width / 2560.f;
				auto box = [unit](float x, float y, float r, float b)
				{
					return warframe::ui::Bounds{x * unit, y * unit, r * unit, b * unit};
				};
				PriceTag tag{{"Lex Prime Barrel", 15, unsigned(width), unsigned(height),
								 box(934.4f, 264, 1494.4f, 516.8f), box(958.4f, 344, 1078.4f, 386.88f), 1.6f * unit},
					Badges{true, true, false}, name != "ducat-tooltip-unlisted", {}, name == "ducat-tooltip-loading"};
				if (name == "ducat-tooltip") tag.platinum = 8;
				overlay.tooltip.set(std::move(tag));
			}
			else if (name == "relic-loading") overlay.relic.set(std::make_shared<RelicPanel>());
			else if (name == "relic-suggestions") overlay.relic.set(suggestions());
			else if (name == "notification")
				overlay.notice.set(Notice{"retinue-daemon " RETINUE_VERSION " - connected",
					"Warframe running (pid 12345)", "retinue warframe companion hud hide"});
			return overlay;
		}

		// Preview queries have no event loop or game, but use the same request and
		// resolution state machine as an observed panel.
		Result<Panel> query(compute::Executor& executor, RelicLabels labels)
		{
			Relics relics;
			PanelChecks checks;
			ScreenSample screen;
			screen.relic = std::move(labels);
			auto now = Clock::now();
			screen.relic->opening.observed = now;
			relics.observe(screen, now);
			session::Poll poll;
			while (relics.pending())
			{
				relics.tick(Clock::now(), checks);
				if (!relics.pending()) break;
				poll.clear();
				std::optional<Time> until;
				relics.watch(poll, until);
				if (auto ok = poll.wait(until); !ok) return std::unexpected(ok.error());
			}
			if (relics.error()) return std::unexpected(*relics.error());
			auto panel = project(relics);
			if (!panel) return fail(Errc::io, "relic preview expired");
			auto files = artwork(panel, relics);
			if (!files.empty())
			{
				auto pictures = session::Pictures::open(executor);
				if (!pictures) return std::unexpected(pictures.error());
				if (auto ok = (*pictures)->demand(files); !ok) return std::unexpected(ok.error());
				while ((*pictures)->busy())
				{
					poll.clear();
					(*pictures)->watch(poll);
					if (auto ok = poll.wait(); !ok) return std::unexpected(ok.error());
					if (auto ok = (*pictures)->advance(); !ok) return std::unexpected(ok.error());
				}
			}
			return panel;
		}
	} // namespace

	Status replay(char const* path, bool selection)
	{
		// Keep replay local to a normal window. It must not attach to the game,
		// publish a live observation or claim the running companion's shortcut.
		struct Replay : session::Controller
		{
			Overlay model;
			bool closed{};
			bool window_shortcut(session::Key const& key) override
			{
				if (key.code == session::Key::Code::escape) closed = true;
				else if (key.code == session::Key::Code::tab && key.control && !key.alt)
				{
					if (model.interactive()) model.deactivate();
					else model.interactive.set(true);
				}
				else return false;
				return true;
			}
		} replay;
		auto kind = selection ? warframe::Signal::selection : warframe::Signal::rewards;
		auto labels = recognize({kind, Clock::now(), {}}, path);
		if (!labels) return std::unexpected(labels.error());
		auto image = paint::Image::open(path);
		if (!image) return std::unexpected(image.error());
		auto art = open_art();
		if (!art) return std::unexpected(art.error());
		compute::Executor executor(3);
		auto panel = query(executor, std::move(*labels));
		if (!panel) return std::unexpected(panel.error());
		replay.model.relic.set(std::move(*panel));

		auto display = wayland::Display::connect();
		if (!display) return std::unexpected(display.error());
		auto window = wayland::Window::open(*display, executor,
			{.application = "wfcompanion",
				.title = "Retinue - Relic replay",
				.initial = {1280, 720},
				.controller = &replay});
		if (!window) return std::unexpected(window.error());
		auto& surface = **window;
		std::optional<Viewport> mounted;
		session::Poll poll;
		while (!surface.closed())
		{
			auto now = Clock::now();
			if (auto ok = surface.advance(now); !ok) return ok;
			if (replay.closed || replay.model.dismissed()) break;
			if (surface.configured())
			{
				auto [width, height] = surface.extent();
				Viewport current{width, height, surface.scale()};
				if (mounted != current)
				{
					auto view = replay.model.compose(*art, current, *image);
					if (auto ok = surface.mount(std::move(view), (*art)->fonts); !ok) return ok;
					mounted = current;
					if (auto ok = surface.advance(now); !ok) return ok;
				}
			}
			poll.clear();
			surface.watch(poll);
			if (auto ok = display->dispatch(poll); !ok) return ok;
		}
		return {};
	}

	void list_previews(bool animated)
	{
		for (auto& scene : cases)
			if (!animated || scene.fps) std::puts(scene.name.data());
	}

	Status preview(bool video, std::string_view name, char const* target, char const* background, char const* era,
		char const* scan)
	{
		if (name != "all" && !std::ranges::any_of(cases, [&](auto& c) { return c.name == name && (!video || c.fps); }))
			return fail(Errc::invalid, "unknown preview or not an animated scenario");
		if (background && name == "all") return fail(Errc::invalid, "--background requires a single preview");
		if (era && (name != "relic-suggestions" || video))
			return fail(Errc::invalid, "--era requires a relic-suggestions image");
		if (scan && (era || video || (name != "relic-suggestions" && name != "relic-rewards")))
			return fail(Errc::invalid, "--scan requires a single relic image without --era");
		if (!target || !*target) return fail(Errc::invalid, "missing preview output");
		auto size =
			preview::dimensions(std::getenv("WFCOMPANION_PREVIEW_SIZE"), std::getenv("WFCOMPANION_KSCREEN_DOCTOR"));
		if (!size) return std::unexpected(size.error());
		auto [w, h] = *size;
		std::optional<paint::Image> backdrop;
		if (background)
		{
			auto image = paint::Image::open(background);
			if (!image) return std::unexpected(image.error());
			backdrop = std::move(*image);
		}
		auto art = open_art();
		if (!art) return std::unexpected(art.error());
		compute::Executor executor(3);
		for (auto& scene : cases)
		{
			if ((name != "all" && name != scene.name) || (video && !scene.fps)) continue;
			auto model = fixture(scene.name, w, h);
			if (scan || era)
			{
				auto type = scene.name == "relic-suggestions" ? warframe::Signal::selection : warframe::Signal::rewards;
				Opening opening{type, Clock::now(), {}};
				Result<RelicLabels> labels = scan ? recognize(opening, scan) : RelicLabels{opening, era, {}, {}};
				if (!labels) return std::unexpected(labels.error());
				auto live = query(executor, std::move(*labels));
				if (!live) return std::unexpected(live.error());
				model.relic.set(*live);
			}
			else if (scene.name == "relic-rewards")
			{
				auto example = rewards(**art);
				if (!example) return std::unexpected(example.error());
				model.relic.set(*example);
			}
			auto sample = [&model](double time)
			{
				model.scroll.set(68 * (1 - std::cos(time * 1.5707963267948966)));
			};
			auto path = std::filesystem::path(target);
			if (name == "all") path /= std::string(scene.name) + (video ? ".webm" : ".png");
			auto ok = preview::render(executor, model.compose(*art, {w, h}, backdrop), (*art)->fonts, *size, path,
				video ? scene.fps : 0, scene.seconds, sample, std::getenv("WFCOMPANION_FFMPEG"));
			if (!ok) return ok;
			std::printf("saved %s (%dx%d)\n", path.c_str(), w, h);
		}
		return {};
	}
} // namespace retinue::wf
