module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <memory>
#include <optional>
#include <poll.h>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <xcb/xcb.h>
#include <xcb/xfixes.h>
#include <xcb/xtest.h>

module retinue.game_input;

namespace retinue::session
{
	namespace
	{
		using namespace std::chrono_literals;
		using Clock = Poll::Clock;
		using Connection = std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)>;
		auto own(auto* p)
		{
			return std::unique_ptr<std::remove_pointer_t<decltype(p)>, decltype(&std::free)>(p, std::free);
		}

		struct Keyboard
		{
			std::array<std::uint8_t, 256> codes{};
			std::vector<std::pair<xcb_keysym_t, xcb_keycode_t>> extended;
			xcb_keycode_t code(xcb_keysym_t symbol) const
			{
				if (symbol < codes.size()) return codes[symbol];
				for (auto const& [key, value] : extended)
					if (symbol == key) return value;
				return 0;
			}
			bool read(xcb_connection_t* c)
			{
				*this = {};
				auto setup = xcb_get_setup(c);
				auto first = setup->min_keycode;
				auto count = setup->max_keycode - first + 1;
				auto request = xcb_get_keyboard_mapping(c, first, count);
				auto reply = own(xcb_get_keyboard_mapping_reply(c, request, nullptr));
				if (!reply || !reply->keysyms_per_keycode) return false;
				auto* syms = xcb_get_keyboard_mapping_keysyms(reply.get());
				auto length = xcb_get_keyboard_mapping_keysyms_length(reply.get());
				for (int i = 0; i < length; ++i)
				{
					auto symbol = syms[i];
					if (!symbol) continue;
					auto value = first + i / reply->keysyms_per_keycode;
					if (symbol >= codes.size()) extended.emplace_back(symbol, value);
					else if (!codes[symbol]) codes[symbol] = value;
				}
				return true;
			}
		};
		unsigned mask(Chord const& c)
		{
			return (c.control ? XCB_MOD_MASK_CONTROL : 0) | (c.alt ? XCB_MOD_MASK_1 : 0) |
			       (c.shift ? XCB_MOD_MASK_SHIFT : 0);
		}
		constexpr unsigned locks = XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2;
		xcb_atom_t atom(xcb_connection_t* c, std::string_view name)
		{
			auto reply = own(xcb_intern_atom_reply(c, xcb_intern_atom(c, false, name.size(), name.data()), nullptr));
			return reply ? reply->atom : 0;
		}
		bool focused(xcb_connection_t* c, xcb_window_t root, xcb_atom_t active, xcb_window_t expected)
		{
			auto request = xcb_get_property(c, false, root, active, XCB_ATOM_WINDOW, 0, 1);
			auto reply = own(xcb_get_property_reply(c, request, nullptr));
			return reply && reply->type == XCB_ATOM_WINDOW && reply->format == 32 && reply->value_len == 1 &&
			       *static_cast<xcb_window_t*>(xcb_get_property_value(reply.get())) == expected;
		}
	} // namespace

	struct WindowKeys::State
	{
		Connection link{xcb_connect(nullptr, nullptr), xcb_disconnect};
		Keyboard map;
		xcb_window_t window{};
		std::vector<WindowBinding> bindings;
		std::vector<unsigned> conflicts;
		bool more{}, invalid_map{};
		xcb_window_t owner{};
		xcb_atom_t active{}, clipboard{}, utf8{}, targets{};
		std::string offered;

		bool owns_clipboard() const
		{
			auto* c = link.get();
			auto reply = own(xcb_get_selection_owner_reply(c, xcb_get_selection_owner(c, clipboard), nullptr));
			return reply && reply->owner == owner;
		}

		void serve(xcb_selection_request_event_t const& request)
		{
			auto* c = link.get();
			auto property = request.property ? request.property : request.target;
			xcb_selection_notify_event_t reply{};
			reply.response_type = XCB_SELECTION_NOTIFY;
			reply.time = request.time;
			reply.requestor = request.requestor;
			reply.selection = request.selection;
			reply.target = request.target;
			if (owner && request.owner == owner && request.selection == clipboard && !offered.empty())
			{
				if (request.target == targets)
				{
					xcb_atom_t atoms[]{targets, utf8};
					xcb_change_property(
						c, XCB_PROP_MODE_REPLACE, request.requestor, property, XCB_ATOM_ATOM, 32, 2, atoms);
					reply.property = property;
				}
				else if (request.target == utf8)
				{
					xcb_change_property(
						c, XCB_PROP_MODE_REPLACE, request.requestor, property, utf8, 8, offered.size(), offered.data());
					reply.property = property;
				}
			}
			std::array<char, 32> payload{};
			std::memcpy(payload.data(), &reply, sizeof(reply));
			xcb_send_event(c, false, request.requestor, 0, payload.data());
		}
	};

	WindowKeys::WindowKeys(std::unique_ptr<State> s) : state_(std::move(s)) {}
	WindowKeys::~WindowKeys() = default;

	Result<std::unique_ptr<WindowKeys>> WindowKeys::connect()
	{
		auto state = std::make_unique<State>();
		if (!state->link || xcb_connection_has_error(state->link.get()) || !state->map.read(state->link.get()))
			return fail(Errc::io, "open game window shortcuts");
		state->active = atom(state->link.get(), "_NET_ACTIVE_WINDOW");
		if (!state->active) return fail(Errc::io, "read game activation atom");
		return std::unique_ptr<WindowKeys>(new WindowKeys(std::move(state)));
	}

	Status WindowKeys::offer(std::string text)
	{
		auto& s = *state_;
		auto* c = s.link.get();
		if (text.empty() || text.size() > 256 * 1024 || text.contains('\0'))
			return fail(Errc::invalid, "clipboard size");
		if (!s.owner)
		{
			s.clipboard = atom(c, "CLIPBOARD");
			s.utf8 = atom(c, "UTF8_STRING");
			s.targets = atom(c, "TARGETS");
			auto window = xcb_generate_id(c);
			auto root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
			if (!s.clipboard || !s.utf8 || !s.targets ||
				own(xcb_request_check(c, xcb_create_window_checked(c, 0, window, root, 0, 0, 1, 1, 0,
											 XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr))))
				return fail(Errc::io, "open game clipboard");
			s.owner = window;
		}
		xcb_set_selection_owner(c, s.owner, s.clipboard, XCB_CURRENT_TIME);
		s.more = true; // The owner round trip can queue events inside XCB.
		if (!s.owns_clipboard())
		{
			s.offered.clear();
			return fail(Errc::io, "claim game clipboard");
		}
		s.offered = std::move(text);
		return {};
	}

	Status WindowKeys::bind(std::uint32_t window, std::span<WindowBinding const> keys)
	{
		auto& s = *state_;
		auto* c = s.link.get();
		if (!window) keys = {};
		if (s.invalid_map || window != s.window || !std::ranges::equal(keys, s.bindings))
		{
			if (s.invalid_map && !s.map.read(c)) return fail(Errc::io, "reload game keymap");
			s.invalid_map = false;
			if (s.window) xcb_ungrab_key(c, XCB_GRAB_ANY, s.window, XCB_MOD_MASK_ANY);
			s.bindings.assign(keys.begin(), keys.end());
			s.window = window;
			s.conflicts.clear();
			std::vector<std::pair<unsigned, std::optional<xcb_void_cookie_t>>> requests;
			for (auto& key : keys)
			{
				auto code = s.map.code(key.chord.symbol);
				if (!code)
				{
					requests.emplace_back(key.id, std::nullopt);
					continue;
				}
				for (unsigned bit : {0u, unsigned(XCB_MOD_MASK_LOCK), unsigned(XCB_MOD_MASK_2), locks})
					requests.emplace_back(key.id, xcb_grab_key_checked(c, false, window, mask(key.chord) | bit, code,
													  XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC));
			}
			xcb_flush(c);
			for (auto const& [id, request] : requests)
				if ((!request || own(xcb_request_check(c, *request))) && !std::ranges::contains(s.conflicts, id))
					s.conflicts.push_back(id);
			s.more = true;
		}
		if (xcb_connection_has_error(c)) return fail(Errc::io, "lost game shortcuts");
		if (!s.conflicts.empty()) return fail(Errc::invalid, "some shortcuts are unavailable");
		return {};
	}

	std::span<unsigned const> WindowKeys::conflicts() const
	{
		return state_->conflicts;
	}

	Result<std::vector<Trigger>> WindowKeys::drain()
	{
		auto& s = *state_;
		auto* c = s.link.get();
		std::vector<Trigger> events;
		s.more = false;
		for (unsigned n = 0; n < 128; ++n)
		{
			auto event = own(xcb_poll_for_event(c));
			if (!event) break;
			s.more = n == 127;
			if (event->response_type == XCB_MAPPING_NOTIFY)
			{
				// Events in this batch were grabbed using the previous keycodes.
				// Refresh on the next bind, after delivering those presses.
				s.invalid_map = true;
				s.more = true;
			}
			if (event->response_type == XCB_SELECTION_REQUEST)
				s.serve(*reinterpret_cast<xcb_selection_request_event_t*>(event.get()));
			if (event->response_type == XCB_SELECTION_CLEAR && s.owner && !s.owns_clipboard()) s.offered.clear();
			if (event->response_type != XCB_KEY_PRESS) continue;
			auto* press = reinterpret_cast<xcb_key_press_event_t*>(event.get());
			// Release the active keyboard grab immediately. The passive key grab stays installed.
			xcb_ungrab_keyboard(c, press->time);
			if (press->event != s.window || !s.window) continue;
			for (auto const& key : s.bindings)
			{
				if (s.map.code(key.chord.symbol) == press->detail && mask(key.chord) == (press->state & ~locks))
				{
					events.emplace_back(key.id, s.window, press->event_x, press->event_y, press->detail, key.chord);
					break;
				}
			}
		}
		xcb_flush(c);
		if (xcb_connection_has_error(c)) return fail(Errc::io, "lost game window input");
		return events;
	}

	std::optional<HoldSample> WindowKeys::sample(Trigger const& start)
	{
		auto& s = *state_;
		if (!s.window || s.window != start.window || !start.code) return {};
		auto key = std::ranges::find(s.bindings, start.id, &WindowBinding::id);
		if (key == s.bindings.end() || key->chord != start.chord || s.map.code(key->chord.symbol) != start.code)
			return {};
		// A passive grab is released on press. Sample the initiating physical key
		// and final pointer together, without keeping keyboard focus from the game.
		auto* c = s.link.get();
		auto area = xcb_get_geometry(c, s.window);
		auto mouse = xcb_query_pointer(c, s.window);
		auto keyboard = xcb_query_keymap(c);
		auto size = own(xcb_get_geometry_reply(c, area, nullptr));
		auto p = own(xcb_query_pointer_reply(c, mouse, nullptr));
		auto state = own(xcb_query_keymap_reply(c, keyboard, nullptr));
		if (!size || !p || !state || !p->same_screen || p->win_x < 0 || p->win_y < 0 || p->win_x >= size->width ||
			p->win_y >= size->height)
			return {};
		bool down = state->keys[start.code / 8] & (1u << (start.code % 8));
		// The activation observer may not have drained a concurrent Alt+Tab yet.
		if (!down && !focused(c, size->root, s.active, s.window)) return {};
		return HoldSample{size->width, size->height, p->win_x - start.x, p->win_y - start.y, down};
	}

	void WindowKeys::watch(Poll& poll, std::optional<Clock::time_point>& until) const
	{
		(void)poll.add(xcb_get_file_descriptor(state_->link.get()));
		if (state_->more) until = Clock::time_point{};
	}

	Result<std::optional<std::string>> copy_from_game(std::uint32_t game, std::stop_token stop)
	{
		if (!game || stop.stop_requested()) return fail(Errc::cancelled, "item copy cancelled");
		int screen{};
		Connection link(xcb_connect(nullptr, &screen), xcb_disconnect);
		auto* c = link.get();
		if (!c || xcb_connection_has_error(c)) return fail(Errc::io, "item copy connection");
		auto iter = xcb_setup_roots_iterator(xcb_get_setup(c));
		while (iter.rem && screen-- > 0) xcb_screen_next(&iter);
		if (!iter.rem) return fail(Errc::io, "item copy display");
		auto root = iter.data->root;
		auto active = atom(c, "_NET_ACTIVE_WINDOW");
		if (!active || !focused(c, root, active, game)) return fail(Errc::cancelled, "game is not focused");
		auto version = own(xcb_xfixes_query_version_reply(c, xcb_xfixes_query_version(c, 5, 0), nullptr));
		auto xtest = xcb_get_extension_data(c, &xcb_test_id);
		Keyboard map;
		if (!version || !xtest || !xtest->present || !map.read(c)) return fail(Errc::io, "item copy unavailable");
		auto control = map.code(0xffe3), letter = map.code('c');
		if (!control || !letter) return fail(Errc::invalid, "no copy key mapping");
		auto clipboard = atom(c, "CLIPBOARD"), utf8 = atom(c, "UTF8_STRING"), property = atom(c, "RETINUE_COPY");
		auto receiver = xcb_generate_id(c);
		if (!clipboard || !utf8 || !property ||
			own(xcb_request_check(c, xcb_create_window_checked(c, 0, receiver, root, 0, 0, 1, 1, 0,
										 XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr))))
			return fail(Errc::io, "item selection window");
		auto until = Clock::now() + 2s;
		for (;;)
		{
			if (stop.stop_requested()) return fail(Errc::cancelled, "item copy cancelled");
			auto state = own(xcb_query_keymap_reply(c, xcb_query_keymap(c), nullptr));
			if (!state) return fail(Errc::io, "read shortcut state");
			bool held = false;
			for (auto sym : {0xffe1, 0xffe2, 0xffe3, 0xffe4, 0xffe7, 0xffe8, 0xffe9, 0xffea, 0xffeb, 0xffec})
			{
				auto key = map.code(sym);
				if (key && (state->keys[key / 8] & (1u << (key % 8)))) held = true;
			}
			if (!held) break;
			if (Clock::now() >= until) return fail(Errc::cancelled, "release the shortcut keys");
			std::this_thread::sleep_for(10ms);
		}
		auto select = xcb_xfixes_select_selection_input_checked(
			c, receiver, clipboard, XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER);
		if (own(xcb_request_check(c, select))) return fail(Errc::io, "watch item copy");
		if (!focused(c, root, active, game) || stop.stop_requested())
			return fail(Errc::cancelled, "game focus changed");
		auto send = [&](unsigned type, unsigned key)
		{
			xcb_test_fake_input(c, type, key, 0, root, 0, 0, 0);
		};
		send(XCB_KEY_PRESS, control);
		send(XCB_KEY_PRESS, letter);
		send(XCB_KEY_RELEASE, letter);
		send(XCB_KEY_RELEASE, control);
		xcb_flush(c);
		auto notify = xcb_get_extension_data(c, &xcb_xfixes_id)->first_event + XCB_XFIXES_SELECTION_NOTIFY;
		until = Clock::now() + 2s;
		bool requested = false;
		while (Clock::now() < until)
		{
			if (stop.stop_requested()) return fail(Errc::cancelled, "item copy cancelled");
			auto event = own(xcb_poll_for_event(c));
			if (!event)
			{
				if (xcb_connection_has_error(c)) return fail(Errc::io, "lost item selection");
				pollfd wait{xcb_get_file_descriptor(c), POLLIN, 0};
				::poll(&wait, 1, 20);
				continue;
			}
			if (event->response_type == notify && !requested)
			{
				auto& note = *reinterpret_cast<xcb_xfixes_selection_notify_event_t*>(event.get());
				if (note.selection != clipboard || !note.owner) continue;
				xcb_convert_selection(c, receiver, clipboard, utf8, property, note.timestamp);
				xcb_flush(c);
				requested = true;
				// Selection owners reply via SendEvent, which sets the high bit.
			}
			else if ((event->response_type & 0x7f) == XCB_SELECTION_NOTIFY && requested)
			{
				auto& answer = *reinterpret_cast<xcb_selection_notify_event_t*>(event.get());
				if (answer.requestor != receiver || answer.selection != clipboard || answer.target != utf8) continue;
				if (answer.property == XCB_NONE) return {};
				if (answer.property != property || !focused(c, root, active, game) || stop.stop_requested())
					return fail(Errc::cancelled, "item selection expired");
				auto data = own(
					xcb_get_property_reply(c, xcb_get_property(c, true, receiver, property, utf8, 0, 8192), nullptr));
				if (!data || data->type != utf8 || data->format != 8 || data->bytes_after)
					return fail(Errc::invalid, "invalid or oversized item selection");
				if (!data->value_len) return {};
				return std::string(static_cast<char*>(xcb_get_property_value(data.get())), data->value_len);
			}
		}
		return {};
	}
} // namespace retinue::session
