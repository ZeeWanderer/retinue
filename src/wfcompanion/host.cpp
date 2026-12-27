module;

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <utility>

module retinue.wf.host;
import retinue.compute;
import retinue.desktop;
import retinue.launch;

namespace retinue::wf
{
	namespace
	{
		using namespace std::chrono_literals;

		void report(Error error)
		{
			std::fprintf(
				stderr, "wfcompanion: %.*s (%u)\n", int(error.operation.size()), error.operation.data(), error.detail);
		}
	} // namespace

	void Interaction::update(Relics const& relics, Ducats const& ducats)
	{
		bool changed = opening_ != relics.opening();
		if (changed)
		{
			deactivate();
			model.scroll.set(0);
			opening_ = relics.opening();
			model.dismissed.set(false);
		}
		if (changed || relic_revision_ != relics.revision())
		{
			relic_revision_ = relics.revision();
			if (!model.dismissed()) model.relic.set(project(relics));
			if (!available()) deactivate();
		}
		if (tooltip_revision_ != ducats.revision())
		{
			tooltip_revision_ = ducats.revision();
			model.tooltip.set(ducats.tag());
		}
	}

	bool Interaction::available() const
	{
		auto& panel = model.relic();
		return panel && (panel->kind == RelicPanel::Kind::suggestions || panel->kind == RelicPanel::Kind::rewards);
	}

	void Interaction::deactivate()
	{
		model.deactivate();
	}

	void Interaction::toggle()
	{
		if (model.interactive()) deactivate();
		else if (available()) model.interactive.set(true);
	}

	struct Host::State
	{
		session::ProcessId game;
		Interaction input;
		std::unique_ptr<session::GameFocus> focus;
		std::unique_ptr<session::GlobalShortcut> shortcut;
		bool attempted{};
		std::optional<wayland::Display> display;
		compute::Executor& executor;
		std::unique_ptr<session::Pictures> pictures;
		std::uint64_t image_revision{};
		Assets art;
		std::unique_ptr<wayland::Window> window;
		std::optional<Viewport> mounted;
		Time retry{};
		bool active{};

		State(session::ProcessId process, compute::Executor& pool) : game(process), executor(pool) {}

		void update(Relics const& relics, Ducats const& ducats)
		{
			auto previous = input.model.relic();
			input.update(relics, ducats);
			if (previous != input.model.relic() || image_revision != relics.art_revision())
			{
				image_revision = relics.art_revision();
				auto files = artwork(input.model.relic(), relics);
				if (!files.empty() && !pictures)
				{
					auto loader = session::Pictures::open(executor);
					if (!loader) return report(loader.error());
					pictures = std::move(*loader);
				}
				if (pictures)
				{
					if (auto ok = pictures->demand(files); !ok) report(ok.error());
				}
			}
			if (pictures && pictures->busy())
			{
				if (auto ok = pictures->advance(); !ok) report(ok.error());
			}
		}

		void notice(Presence state)
		{
			bool show = state.hud;
#ifdef NDEBUG
			show &= !input.model.relic();
#endif
			if (!show)
			{
				input.model.notice.set(std::nullopt);
				return;
			}
			std::string title = "retinue-daemon";
			if (!state.version.empty()) title += " " + std::string(state.version);
			title += state.connected ? " - connected" : " - disconnected";
			std::string line = state.launcher ? "Warframe launcher" : "Warframe";
			line += " running (pid " + std::to_string(game.pid) + ")";
#ifdef NDEBUG
			std::string hint = "retinue warframe companion hud hide";
#else
			title.insert(0, "DEV | ");
			std::string hint = state.bridge ? "DBWIN on" : "DBWIN off";
			hint += " | dbg " + std::to_string(state.debug_lines) + " | relic ";
			if (auto& panel = input.model.relic(); panel)
			{
				switch (panel->kind)
				{
				case RelicPanel::Kind::loading: hint += "reading"; break;
				case RelicPanel::Kind::suggestions: hint += "suggestions"; break;
				case RelicPanel::Kind::rewards: hint += "rewards"; break;
				case RelicPanel::Kind::message: hint += "error"; break;
				}
			}
			else hint += "idle";
			hint += state.inventory ? " | inventory on" : " | inventory off";
#endif
			input.model.notice.set(Notice{std::move(title), std::move(line), std::move(hint)});
		}

		void withdraw()
		{
			active = false;
			input.deactivate();
			window.reset();
			mounted.reset();
		}
		void lost(Time now, Error reason)
		{
			report(reason);
			withdraw();
			display.reset();
			focus.reset();
			retry = now + 5s;
		}

		bool activation(Time now)
		{
			if (now < retry) return false;
			if (!focus)
			{
				auto link = session::GameFocus::connect(game_class);
				if (!link)
				{
					lost(now, link.error());
					return false;
				}
				focus = std::move(*link);
			}
			auto visible = focus->sample(game.pid, now);
			if (!visible)
			{
				lost(now, visible.error());
				return false;
			}
			return window ? window->overlayActive(*visible, now) : *visible;
		}

		void shortcut_events(Time now)
		{
			if (active && input.available() && !attempted)
			{
				attempted = true;
				auto result = session::GlobalShortcut::bind(
					{application, "interaction-mode", "Toggle overlay interaction mode", "CTRL+Tab", false, true});
				if (!result) report(result.error());
				else shortcut = std::move(*result);
			}
			if (!shortcut) return;
			auto count = shortcut->drain(now);
			if (!count)
			{
				report(count.error());
				input.deactivate();
				shortcut.reset();
				return;
			}
			if (active && *count % 2) input.toggle();
		}

		Status draw(Time now)
		{
			if (!display)
			{
				auto connection = wayland::Display::connect();
				if (!connection) return std::unexpected(connection.error());
				if (!connection->overlays()) return fail(Errc::io, "missing Wayland layer shell");
				display.emplace(std::move(*connection));
			}
			if (!art)
			{
				auto result = open_art();
				if (!result) return std::unexpected(result.error());
				art = std::move(*result);
			}
			if (!window)
			{
				auto opened = wayland::Window::open(
					*display, executor, {wayland::WindowOptions::Role::overlay, application, "Warframe", {}, &input});
				if (!opened) return std::unexpected(opened.error());
				window = std::move(*opened);
			}
			if (window->closed()) return fail(Errc::io, "overlay closed");
			if (auto ok = window->advance(now); !ok) return ok;
			if (!window->configured()) return {};
			auto [width, height] = window->extent();
			Viewport current{width, height, window->scale()};
			if (mounted != current)
			{
				if (auto ok = window->mount(input.model.compose(art, current), art->fonts); !ok) return ok;
				mounted = current;
				return window->advance(now);
			}
			return {};
		}
	};

	Host::Host(compute::Executor& pool) : executor_(pool) {}
	Host::~Host() = default;
	void Host::release() noexcept
	{
		state_.reset();
	}

	service::ReportArtwork Host::take_outcomes()
	{
		return state_ && state_->pictures ? state_->pictures->take_outcomes() : service::ReportArtwork{};
	}
	std::optional<Opening> Host::dismissed() const
	{
		return state_ ? state_->input.dismissed() : std::nullopt;
	}
	bool Host::holding() const
	{
		return state_ && state_->window && state_->input.available();
	}

	Host::Mode Host::presented() const
	{
		auto* input = state_ && state_->window ? state_->window->input() : nullptr;
		if (!input || !input->accepted()) return Mode::hidden;
		return input->accepted()->hit_bounds().empty() ? Mode::passive : Mode::interactive;
	}

	void Host::advance(Presence presence, Relics const& relics, Ducats const& ducats, Time now)
	{
		auto process = presence.process;
		if (state_ && process != state_->game) release();
		if (!process || !std::getenv("WAYLAND_DISPLAY") || !std::getenv("DISPLAY")) return;
		if (!state_) state_ = std::make_unique<State>(*process, executor_);
		auto& s = *state_;
		s.update(relics, ducats);
		s.notice(presence);
		bool visible = presence.overlay && (s.input.model.relic() || s.input.model.tooltip() || s.input.model.notice());
		s.active = visible && s.activation(now);
		s.shortcut_events(now);
		if (!s.active)
		{
			if (s.window) s.withdraw();
			if (!visible) s.focus.reset();
			return;
		}
		if (auto ok = s.draw(now); !ok) s.lost(now, ok.error());
	}

	Status Host::wait(session::Poll& poll, std::optional<Time> until)
	{
		if (!state_) return poll.wait(until);
		auto& s = *state_;
		if (s.focus) s.focus->watch(poll, until);
		if (s.shortcut) s.shortcut->watch(poll, until);
		if (s.pictures) s.pictures->watch(poll);
		if (s.window) s.window->watch(poll);
		if (s.retry > Clock::now()) wake_at(until, s.retry);
		if (!s.display) return poll.wait(until);
		if (auto ok = s.display->dispatch(poll, until); !ok) s.lost(Clock::now(), ok.error());
		return {};
	}
} // namespace retinue::wf
