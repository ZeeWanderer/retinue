#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <wayland-client.h>
#include "fake-input.h"

import retinue.wayland;
import retinue.compute;

using namespace std::chrono_literals;
using namespace retinue;

namespace
{

	// A second Wayland connection drives only the private virtual compositor.
	struct Driver
	{
		wl_display* display{};
		org_kde_kwin_fake_input* input{};
		~Driver()
		{
			if (input) org_kde_kwin_fake_input_destroy(input);
			if (display) wl_display_disconnect(display);
		}
		bool start()
		{
			auto* name = std::getenv("WAYLAND_DISPLAY");
			auto* home = std::getenv("HOME");
			auto* runtime = std::getenv("XDG_RUNTIME_DIR");
			if (!name || std::strcmp(name, "retinue-interaction-test") || !home || !runtime ||
				std::strcmp(home, runtime) || std::getenv("WAYLAND_SOCKET"))
				return false;
			display = wl_display_connect(name);
			if (!display) return false;
			auto* registry = wl_display_get_registry(display);
			static constexpr wl_registry_listener globals{
				[](void* data, wl_registry* registry, unsigned id, char const* name, unsigned version)
				{
					if (version >= 5 && !std::strcmp(name, org_kde_kwin_fake_input_interface.name))
						static_cast<Driver*>(data)->input = static_cast<org_kde_kwin_fake_input*>(
							wl_registry_bind(registry, id, &org_kde_kwin_fake_input_interface, 5));
				},
				[](void*, wl_registry*, unsigned) {}};
			wl_registry_add_listener(registry, &globals, this);
			auto result = wl_display_roundtrip(display);
			wl_registry_destroy(registry);
			if (result < 0 || !input) return false;
			org_kde_kwin_fake_input_authenticate(input, "Retinue", "Isolated virtual keyboard and pointer test");
			return wl_display_roundtrip(display) >= 0;
		}
		void move(int x, int y)
		{
			org_kde_kwin_fake_input_pointer_motion_absolute(input, wl_fixed_from_int(x), wl_fixed_from_int(y));
		}
		void button(bool down)
		{
			org_kde_kwin_fake_input_button(input, BTN_LEFT, down);
		}
		void click()
		{
			button(true);
			button(false);
		}
		void key(unsigned code, bool control = false)
		{
			if (control) org_kde_kwin_fake_input_keyboard_key(input, KEY_LEFTCTRL, 1);
			org_kde_kwin_fake_input_keyboard_key(input, code, 1);
			org_kde_kwin_fake_input_keyboard_key(input, code, 0);
			if (control) org_kde_kwin_fake_input_keyboard_key(input, KEY_LEFTCTRL, 0);
		}
	};

	struct Application final : session::Controller
	{
		bool focused{}, moved{}, typed{}, border_click_done{};
		ui::Point position{};
		unsigned presses{};
		void receive(session::Event const& event, ui::Interaction const&, bool) override
		{
			if (auto focus = std::get_if<session::KeyboardFocus>(&event)) focused = focus->active;
			if (auto key = std::get_if<session::Key>(&event); key && key->pressed)
			{
				if (key->text == "z") typed = true;
				if (key->text == "b") border_click_done = true;
			}
			if (auto pointer = std::get_if<session::Pointer>(&event))
			{
				position = pointer->position;
				if (position.x > 600) moved = true;
				if (pointer->phase == session::Pointer::Phase::press) ++presses;
			}
		}
	};

	struct Panel final : session::Controller
	{
		ui::TextInput first, second;
		ui::Observable<double> position{0.};
		unsigned clicks{};
		unsigned switches{};
		bool focused{};
		bool window_shortcut(session::Key const& key) override
		{
			if (key.symbol != 0xffc6) return false;
			++switches;
			return true;
		}
		void receive(session::Event const& event, ui::Interaction const&, bool) override
		{
			if (auto focus = std::get_if<session::KeyboardFocus>(&event)) focused = focus->active;
		}
	};

	struct panel : ui::View
	{
		ui::TextInput first;
		ui::TextInput second;
		ui::Observable<double> y;
		ui::Collection<unsigned> items;
		unsigned* clicks;
		panel(ui::TextInput first, ui::TextInput second, ui::Observable<double> y, ui::Collection<unsigned> items,
			unsigned* clicks)
			: first(first), second(second), y(y), items(items), clicks(clicks)
		{
		}
		bool operator==(panel const&) const = default;
		auto body() const
		{
			struct cell : ui::View
			{
				unsigned id;
				cell(unsigned id) : id(id) {}
				bool operator==(cell const&) const = default;
				auto body() const
				{
					return ui::Rectangle{}
					    .fill({0xff334455u + id * 0x10101u})
					    .frame({.width = 164, .height = 24})
					    .wrap(ui::Handler{{4, id}});
				}
			};
			using namespace ui;
			return VStack({.spacing = 8})
			{
				TextField(first).frame({.width = 180, .height = 36}).background({0xff234567});
				TextField(second).frame({.width = 180, .height = 36}).background({0xff234567});
				LazyVGrid(
					GridLayout{{180, 96}, {140, 24}, {}, {}}, y, items, [](unsigned n) { return n; },
					[](auto entry) { return cell(entry); });
				Button([count = clicks] { ++*count; })
				{
					Rectangle{}.fill({0xff334455}).frame({.width = 180, .height = 32});
				};
			}
			.padding(20);
		}
	};

	Status exercise()
	{
		Driver driver;
		if (!driver.start()) return fail(Errc::io, "private KWin test driver unavailable");
		auto display = wayland::Display::connect();
		if (!display) return std::unexpected(display.error());
		compute::Executor pool(3);
		auto face = paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf");
		if (!face) return std::unexpected(face.error());
		auto fonts = std::make_shared<std::vector<std::vector<paint::Face>>>(
			std::vector<std::vector<paint::Face>>{{std::move(*face)}});
		using Role = wayland::WindowOptions::Role;
		Application app;
		Panel model;
		auto desktop = wayland::Window::open(*display, pool,
			{.application = "test.game",
				.title = "Target",
				.initial = {960, 540},
				.controller = &app,
				.resize_border = [] { return wayland::ResizeBorder{5, 10}; }});
		if (!desktop) return std::unexpected(desktop.error());
		auto& game = **desktop;
		game.maximize(true);
		struct canvas : ui::View
		{
			bool operator==(canvas const&) const = default;
			auto body() const
			{
				return ui::Rectangle{}.fill({0xff102030}).wrap(ui::Handler{{1, 1}});
			}
		};
		if (auto status = game.mount(canvas().mount()); !status) return status;
		auto layer = wayland::Window::open(*display, pool, {Role::overlay, "test.overlay", "", {960, 540}, &model});
		if (!layer) return std::unexpected(layer.error());
		auto& overlay = **layer;
		auto values = std::make_shared<std::vector<unsigned>>();
		for (unsigned i = 0; i < 16; ++i) values->push_back(i);
		auto view =
			panel(model.first, model.second, model.position, ui::Collection<unsigned>(values), &model.clicks).mount();
		if (auto status = overlay.mount(std::move(view), fonts); !status) return status;
		session::Poll poll;
		auto until = session::Poll::Clock::now() + 12s;
		unsigned step = 0;
		int top{};
		for (;;)
		{
			auto now = session::Poll::Clock::now();
			if (now >= until || overlay.closed() || game.closed())
			{
				std::fprintf(stderr, "step %u: focus %d/%d, fields '%s'/'%s', offset %.2f, moved %d\n", step,
					app.focused, model.focused, model.first.text().c_str(), model.second.text().c_str(),
					model.position(), app.moved);
				return fail(Errc::io, "input timeout", step);
			}
			if (auto result = overlay.deliverInput(now); !result) return result;
			if (step >= 1 && step <= 5 && !overlay.overlayActive(app.focused, now))
				return fail(Errc::invalid, "lost panel during keyboard handoff");
			auto dispatched = model.clicks;
			for (auto* host : {&game, &overlay})
				if (auto result = host->advance(now); !result) return result;
			if (model.clicks != dispatched || dispatched > 1)
				return fail(Errc::invalid, "activation delivered during paint or twice");
			auto* in = overlay.input();
			if (!step && app.focused && in && in->accepted())
			{
				auto field = in->accepted()->tab({}, false);
				if (!field) return fail(Errc::invalid, "missing editor");
				driver.move(int(field->visible.x + 10), int(field->visible.y + 10));
				driver.click();
				++step;
			}
			else if (step == 1 && model.focused && in->focus())
			{
				if (!overlay.overlayActive(false, now))
					return fail(Errc::invalid, "native editor lost its XWayland panel");
				std::puts("editing");
				driver.key(KEY_1);
				driver.key(KEY_2);
				driver.key(KEY_3);
				driver.key(KEY_A, true);
				driver.key(KEY_C, true);
				driver.key(KEY_TAB);
				++step;
			}
			else if (step == 2 && model.first.text() == "123" && in->focus() && model.second.focused() &&
					 in->focus()->caret())
			{
				driver.key(KEY_V, true);
				++step;
			}
			else if (step == 3 && model.first.text() == "123" && model.second.text() == "123")
			{
				std::puts("pasted");
				driver.key(KEY_A, true);
				driver.key(KEY_X, true);
				++step;
			}
			else if (step == 4 && model.second.text().empty())
			{
				std::puts("cut");
				driver.move(40, 140);
				org_kde_kwin_fake_input_axis(driver.input, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_int(40));
				++step;
			}
			else if (step == 5 && model.position() > 0 && in->accepted()->scroll_at({40, 140}) &&
					 in->accepted()->scroll_at({40, 140})->offset > 0)
			{
				std::puts("scrolled");
				app.moved = false;
				driver.move(700, 350);
				++step;
			}
			else if (step == 6 && app.moved && app.focused && !model.focused && !in->focus())
			{
				if (!game.input()->hover().control) return fail(Errc::invalid, "missing desktop hover on reentry");
				if (!overlay.overlayActive(true, now) || overlay.overlayActive(false, now))
					return fail(Errc::invalid, "editor kept panel after external focus change");
				std::puts("returned");
				driver.key(KEY_Z);
				++step;
			}
			else if (step == 7 && app.typed && model.first.text() == "123" && model.second.text().empty())
			{
				driver.move(40, 34);
				driver.click();
				++step;
			}
			else if (step == 8 && model.focused && in->focus())
			{
				if (game.input()->hover().control) return fail(Errc::invalid, "desktop hover survived pointer leave");
				driver.key(KEY_A, true);
				driver.key(KEY_4);
				driver.key(KEY_5);
				driver.key(KEY_A, true);
				driver.key(KEY_X, true);
				driver.key(KEY_V, true);
				++step;
			}
			else if (step == 9 && model.first.text() == "45" && model.first.selected().empty())
			{
				std::puts("reentered");
				driver.move(44, 226);
				driver.button(true);
				++step;
			}
			else if (step == 10 && app.focused && !model.focused)
			{
				// Return the editor lease before release, as with a real mouse.
				if (!in->pressed() || dispatched) return fail(Errc::invalid, "keyboard return lost the button press");
				driver.button(false);
				++step;
			}
			else if (step == 11 && dispatched == 1)
			{
				driver.move(40, 34);
				driver.click();
				++step;
			}
			else if (step == 12 && model.focused && in->focus())
			{
				driver.key(KEY_F9);
				++step;
			}
			else if (step == 13 && app.focused && !model.focused)
			{
				if (model.switches != 1 || in->focus() || model.first.text() != "45")
					return fail(Errc::invalid, "window shortcut did not return the editor lease");
				overlay.hide();
				++step;
			}
			else if (step == 14 && app.focused && !in)
			{
				if (!game.maximized()) return fail(Errc::invalid, "desktop not maximized");
				driver.move(480, 2);
				driver.button(true);
				++step;
			}
			else if (step == 15 && game.input()->pressed())
			{
				driver.button(false);
				++step;
			}
			else if (step == 16 && !game.input()->captured().control)
			{
				game.maximize(false);
				++step;
			}
			else if (step == 17 && !game.maximized() && !game.pendingPresentation())
			{
				driver.move(480, 270);
				driver.button(true);
				++step;
			}
			else if (step == 18 && game.input()->pressed())
			{
				// Derive the floating window's origin from the surface-local press.
				top = 270 - int(app.position.y);
				driver.move(480, top + 2);
				++step;
			}
			else if (step == 19 && app.position.y == 2)
			{
				if (!game.input()->pressed()) return fail(Errc::invalid, "border stole control drag");
				driver.button(false);
				++step;
			}
			else if (step == 20 && !game.input()->captured().control)
			{
				if (game.input()->hover().control) return fail(Errc::invalid, "control hover beneath border");
				app.presses = 0;
				driver.move(480, top + 1);
				driver.click();
				// Wait for input ordered after the click: the border consumes the press.
				driver.key(KEY_B);
				++step;
			}
			else if (step == 21 && app.border_click_done)
			{
				if (app.presses || game.input()->hover().control)
					return fail(Errc::invalid, "resize reached underlying control");
				driver.move(480, 270);
				++step;
			}
			else if (step == 22 && game.input()->hover().control)
			{
				std::puts("verified");
				return {};
			}
			if (wl_display_flush(driver.display) < 0) return fail(Errc::io, "test driver flush");
			poll.clear();
			game.watch(poll);
			overlay.watch(poll);
			if (auto status = display->dispatch(poll, until); !status) return status;
		}
	}

} // namespace

int main()
{
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	auto status = exercise();
	if (status) return 0;
	std::fprintf(stderr, "%s (%u)\n", status.error().operation.data(), status.error().detail);
	return 1;
}
