#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <unistd.h>
#include <xcb/xcb.h>

import retinue.wf.host;
import retinue.desktop;
import retinue.launch;

namespace
{
	using namespace retinue;
	using namespace std::chrono_literals;
	using Mode = wf::Host::Mode;

	Status check()
	{
		auto* screen = std::getenv("RETINUE_TEST_XVFB");
		auto* display = std::getenv("WAYLAND_DISPLAY");
		if (!screen || !display || std::strcmp(display, "retinue-warframe-test") || !std::getenv("XDG_RUNTIME_DIR") ||
			!std::getenv("HOME") || std::strcmp(std::getenv("XDG_RUNTIME_DIR"), std::getenv("HOME")))
			return fail(Errc::invalid, "requires an isolated desktop");
		::setenv("DISPLAY", screen, 1);
		std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> server(
			xcb_connect(nullptr, nullptr), xcb_disconnect);
		auto* x = server.get();
		if (!x || xcb_connection_has_error(x)) return fail(Errc::io, "test display");
		auto root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
		auto game = xcb_generate_id(x);
		xcb_create_window(x, XCB_COPY_FROM_PARENT, game, root, 0, 0, 100, 100, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
			XCB_COPY_FROM_PARENT, 0, nullptr);
		auto atom = [&](char const* name)
		{
			auto* reply = xcb_intern_atom_reply(x, xcb_intern_atom(x, false, std::strlen(name), name), nullptr);
			auto id = reply ? reply->atom : 0;
			std::free(reply);
			return id;
		};
		auto active = atom("_NET_ACTIVE_WINDOW");
		auto pid = ::getpid();
		auto focus = [&](xcb_window_t window)
		{
			xcb_change_property(x, XCB_PROP_MODE_REPLACE, root, active, XCB_ATOM_WINDOW, 32, 1, &window);
			xcb_flush(x);
		};
		xcb_change_property(x, XCB_PROP_MODE_REPLACE, game, atom("_NET_WM_PID"), XCB_ATOM_CARDINAL, 32, 1, &pid);
		focus(game);

		{
			auto reader = session::GameFocus::connect("unmatched");
			if (!reader) return std::unexpected(reader.error());
			auto settled = [&](bool expected, bool wait_edge = false) -> Status
			{
				session::Poll events;
				auto stop = wf::Clock::now() + 2s;
				while (wf::Clock::now() < stop)
				{
					if (!wait_edge)
					{
						auto result = (*reader)->sample(pid, wf::Clock::now());
						if (!result) return std::unexpected(result.error());
						std::optional<session::Poll::Clock::time_point> due;
						(*reader)->watch(events, due);
						if (!due && *result == expected) return {};
					}
					else
					{
						std::optional<session::Poll::Clock::time_point> due;
						(*reader)->watch(events, due);
						if (due) return fail(Errc::invalid, "unexpected idle activation wake");
						wait_edge = false;
					}
					if (auto ok = events.wait(stop); !ok) return ok;
					events.clear();
				}
				return fail(Errc::io, "event-driven game activation");
			};
			if (auto ok = settled(true); !ok) return ok;
			xcb_delete_property(x, game, atom("_NET_WM_PID"));
			xcb_flush(x);
			if (auto ok = settled(false, true); !ok) return ok;
			xcb_change_property(x, XCB_PROP_MODE_REPLACE, game, atom("_NET_WM_PID"), XCB_ATOM_CARDINAL, 32, 1, &pid);
			xcb_flush(x);
			if (auto ok = settled(true, true); !ok) return ok;
		}

		compute::Executor executor(2);
		wf::Host host(executor);
		wf::Relics relics;
		wf::Ducats ducats;
		wf::PanelChecks checks;
		wf::ScreenSample sample;
		auto start = wf::Clock::now();
		sample.relic = wf::RelicLabels{{warframe::Signal::selection, start, {}}, "lith", {}, {}};
		relics.observe(sample, start);
		wf::Recommendations rows;
		for (unsigned i = 0; i < 6; ++i) rows.items.push_back({"Lith A" + std::to_string(i), 1, false, 13, 20});
		relics.apply(*relics.opening(), std::move(rows), checks);

		session::Poll poll;
		wf::Presence presence{.process = session::ProcessId{pid, 1}, .connected = true, .version = "test"};
		unsigned step = 0;
		auto deadline = start + 10s;
		while (wf::Clock::now() < deadline)
		{
			host.advance(presence, relics, ducats, wf::Clock::now());
			auto mode = host.presented();
			if (step == 0 && mode == Mode::passive && host.holding()) ++step;
			if (step == 1 && mode == Mode::interactive)
			{
				focus(root);
				++step;
			}
			else if (step == 2 && mode == Mode::hidden && !host.holding())
			{
				char const klass[] = "game\0Steam_App_230410";
				xcb_delete_property(x, game, atom("_NET_WM_PID"));
				xcb_change_property(
					x, XCB_PROP_MODE_REPLACE, game, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, sizeof(klass), klass);
				focus(game);
				++step;
			}
			else if (step == 3 && mode == Mode::passive && host.holding())
			{
				presence.overlay = false;
				host.advance(presence, relics, ducats, wf::Clock::now());
				if (host.holding() || host.presented() != Mode::hidden) return fail(Errc::invalid, "hide active panel");
				presence.overlay = true;
				++step;
				continue;
			}
			else if (step == 4 && mode == Mode::passive && host.holding())
			{
				relics.observe({}, wf::Clock::now());
				host.advance(presence, relics, ducats, wf::Clock::now());
				if (host.holding() || host.presented() != Mode::hidden) return fail(Errc::invalid, "dismissal");
				presence.hud = true;
				++step;
				continue;
			}
			else if (step == 5 && mode == Mode::passive && !host.holding())
			{
				presence.hud = false;
				host.advance(presence, relics, ducats, wf::Clock::now());
				if (host.presented() != Mode::hidden) return fail(Errc::invalid, "HUD hide");
				return {};
			}
			poll.clear();
			if (auto ok = host.wait(poll, deadline); !ok) return ok;
		}
		return fail(Errc::io, "desktop step timeout", step);
	}
} // namespace

int main()
{
	auto ok = check();
	if (!ok)
	{
		std::fprintf(stderr, "%s (%u)\n", ok.error().operation.data(), ok.error().detail);
		return 1;
	}
	std::puts("Warframe host verified");
}
