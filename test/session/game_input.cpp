#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <utility>
#include <xcb/xcb.h>
#include <xcb/xtest.h>

import retinue.game_input;
import retinue.operation;

using namespace retinue;
using namespace std::chrono_literals;

#define CHECK(test)                                                                                                    \
	do                                                                                                                 \
	{                                                                                                                  \
		if (!(test))                                                                                                   \
		{                                                                                                              \
			std::fprintf(stderr, "Failed: %s\n", #test);                                                               \
			return 1;                                                                                                  \
		}                                                                                                              \
	} while (0)
int main()
{
	auto server =
		std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)>(xcb_connect(nullptr, nullptr), xcb_disconnect);
	auto* x = server.get();
	CHECK(!xcb_connection_has_error(x));
	auto root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
	auto game = xcb_generate_id(x);
	unsigned mask = XCB_EVENT_MASK_KEY_PRESS;
	xcb_create_window(x, XCB_COPY_FROM_PARENT, game, root, 0, 0, 80, 80, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
		XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &mask);
	xcb_map_window(x, game);
	xcb_set_input_focus(x, XCB_INPUT_FOCUS_PARENT, game, XCB_CURRENT_TIME);
	auto* atom = xcb_intern_atom_reply(x, xcb_intern_atom(x, false, 18, "_NET_ACTIVE_WINDOW"), nullptr);
	CHECK(atom);
	auto active = atom->atom;
	std::free(atom);
	auto set = [&](xcb_window_t window)
	{
		xcb_change_property(x, XCB_PROP_MODE_REPLACE, root, active, XCB_ATOM_WINDOW, 32, 1, &window);
		auto* sync = xcb_get_input_focus_reply(x, xcb_get_input_focus(x), nullptr);
		std::free(sync);
	};
	set(game);
	auto keys = session::WindowKeys::connect();
	CHECK(keys);
	std::array bindings{session::WindowBinding{9, {'e', false, true}}};
	// A second client owns every lock variant of C. Alt+E must still work.
	auto rival = session::WindowKeys::connect();
	CHECK(rival);
	std::array taken{session::WindowBinding{1, {'c'}}};
	CHECK((*rival)->bind(game, taken));
	std::array mixed{bindings[0], session::WindowBinding{17, {'c'}}, session::WindowBinding{3, {0}}};
	for (int i = 0; i < 2; ++i)
	{
		auto status = (*keys)->bind(game, mixed);
		CHECK(!status && status.error().code == Errc::invalid);
		CHECK(std::ranges::equal((*keys)->conflicts(), std::array{17u, 3u}));
	}
	CHECK((*keys)->offer("stale"));
	auto* clipboard = xcb_intern_atom_reply(x, xcb_intern_atom(x, true, 9, "CLIPBOARD"), nullptr);
	CHECK(clipboard && clipboard->atom);
	auto* owner = xcb_get_selection_owner_reply(x, xcb_get_selection_owner(x, clipboard->atom), nullptr);
	std::free(clipboard);
	CHECK(owner && owner->owner != XCB_NONE);
	auto selection = owner->owner;
	std::free(owner);
	auto key = [&](unsigned type, unsigned code)
	{
		xcb_test_fake_input(x, type, code, 0, root, 0, 0, 0);
	};
	// Xvfb's default evdev keymap: left Alt, E, C.
	key(XCB_KEY_PRESS, 64);
	key(XCB_KEY_PRESS, 26);
	key(XCB_KEY_RELEASE, 26);
	key(XCB_KEY_RELEASE, 64);
	set(game);
	auto events = (*keys)->drain();
	CHECK(events && events->size() == 1 && events->front().id == 9);
	CHECK((*rival)->bind(0, {}));
	CHECK((*keys)->bind(game, bindings));
	CHECK((*keys)->conflicts().empty());
	xcb_test_fake_input(x, XCB_MOTION_NOTIFY, 0, 0, root, 40, 40, 0);
	key(XCB_KEY_PRESS, 64);
	key(XCB_KEY_PRESS, 26);
	set(game);
	events = (*keys)->drain();
	CHECK(events && events->size() == 1);
	auto held = events->front();
	auto sample = (*keys)->sample(held);
	CHECK(sample && sample->down && sample->width == 80 && sample->dx == 0);
	xcb_test_fake_input(x, XCB_MOTION_NOTIFY, 0, 0, root, 50, 12, 0);
	key(XCB_KEY_RELEASE, 26);
	key(XCB_KEY_RELEASE, 64);
	set(game);
	sample = (*keys)->sample(held);
	CHECK(sample && !sample->down && sample->dx == 10 && sample->dy == -28);
	set(root);
	CHECK(!(*keys)->sample(held));
	set(game);
	auto remapped = bindings;
	remapped[0].chord.shift = true;
	CHECK((*keys)->bind(game, remapped));
	CHECK(!(*keys)->sample(held));
	CHECK((*keys)->bind(game, {}));
	CHECK(!(*keys)->sample(held));
	CHECK((*keys)->bind(game, bindings));
	compute::Executor executor(2, 1);
	compute::Graph graph;
	auto result = graph.blocking([game](std::stop_token stop) { return session::copy_from_game(game, stop); });
	session::Operation<std::optional<std::string>> request;
	CHECK(request.start(executor, std::move(graph), result));
	auto timeout = session::Poll::Clock::now() + 3s;
	for (;;)
	{
		while (auto* event = xcb_poll_for_event(x))
		{
			auto* pressed = reinterpret_cast<xcb_key_press_event_t*>(event);
			if (event->response_type == XCB_KEY_PRESS && pressed->detail == 54 &&
				(pressed->state & XCB_MOD_MASK_CONTROL))
				CHECK((*keys)->offer("new item"));
			std::free(event);
		}
		CHECK((*keys)->drain());
		if (auto read = request.take())
		{
			CHECK(*read && **read && ***read == "new item");
			break;
		}
		session::Poll poll;
		(void)poll.add(xcb_get_file_descriptor(x));
		std::optional until = timeout;
		(*keys)->watch(poll, until);
		request.watch(poll);
		CHECK(poll.wait(until));
		CHECK(session::Poll::Clock::now() < timeout);
	}
	set(root);
	CHECK(!session::copy_from_game(game, {}));
	CHECK((*keys)->bind(0, {}));
	// In the isolated Xvfb display, invalidate the owner before the next claim.
	CHECK(!xcb_request_check(x, xcb_destroy_window_checked(x, selection)));
	auto lost = (*keys)->offer("unowned");
	CHECK(!lost && lost.error().code == Errc::io);
	std::puts(
		"Window shortcuts, conflicts, clipboard ownership, fresh selection and inactive-window rejection verified");
}
