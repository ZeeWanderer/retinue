module;

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <strings.h>
#include <utility>
#include <xcb/xcb.h>
#include <xcb/xcbext.h>

module retinue.desktop;

namespace retinue::session
{
	namespace
	{
		using namespace std::chrono_literals;
		using Time = Poll::Clock::time_point;
		using Reply = std::unique_ptr<xcb_get_property_reply_t, decltype(&std::free)>;

		std::uint32_t word(Reply const& reply, xcb_atom_t type)
		{
			if (!reply || reply->type != type || reply->format != 32 || reply->value_len != 1) return 0;
			return *static_cast<std::uint32_t*>(xcb_get_property_value(reply.get()));
		}

		bool matches(Reply const& reply, std::string_view name)
		{
			if (!reply || reply->type != XCB_ATOM_STRING || reply->format != 8 || reply->bytes_after) return false;
			std::string_view values(static_cast<char*>(xcb_get_property_value(reply.get())), reply->value_len);
			while (!values.empty())
			{
				auto end = values.find('\0');
				if (values.substr(0, end).size() == name.size() &&
					!::strncasecmp(values.data(), name.data(), name.size()))
					return true;
				if (end == values.npos) break;
				values.remove_prefix(end + 1);
			}
			return false;
		}
	} // namespace

	struct GameFocus::State
	{
		xcb_connection_t* link{};
		xcb_window_t root{}, candidate{}, verified{};
		xcb_atom_t active{}, owner{};
		std::string window_class;
		std::uint32_t expected{};
		bool focused{}, more{};
		unsigned foreground{}, pid{}, classes{};
		Reply process{nullptr, std::free}, names{nullptr, std::free};
		std::optional<Time> until;
		~State()
		{
			if (link) xcb_disconnect(link);
		}

		void begin(Time now)
		{
			for (auto cookie : {foreground, pid, classes})
				if (cookie) xcb_discard_reply(link, cookie);
			process.reset();
			names.reset();
			pid = classes = 0;
			foreground = xcb_get_property(link, false, root, active, XCB_ATOM_WINDOW, 0, 1).sequence;
			xcb_flush(link);
			focused = false;
			until = now + 1s;
		}

		bool receive(unsigned& cookie, Reply& result)
		{
			void* reply{};
			xcb_generic_error_t* error{};
			if (!xcb_poll_for_reply(link, cookie, &reply, &error)) return false;
			std::free(error);
			result.reset(static_cast<xcb_get_property_reply_t*>(reply));
			cookie = 0;
			return true;
		}

		void subscribe(xcb_window_t window)
		{
			if (candidate == window) return;
			auto select = [&](xcb_window_t id, std::uint32_t mask)
			{
				if (id && id != root) xcb_change_window_attributes(link, id, XCB_CW_EVENT_MASK, &mask);
			};
			select(candidate, 0);
			candidate = window;
			// Select before requesting identity. Properties may be set after
			// activation, including a class assigned late by the game launcher.
			select(candidate, XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_STRUCTURE_NOTIFY);
		}

		void advance()
		{
			if (foreground)
			{
				Reply reply{nullptr, std::free};
				if (!receive(foreground, reply)) return;
				auto window = word(reply, XCB_ATOM_WINDOW);
				subscribe(window == root ? XCB_WINDOW_NONE : window);
				if (!candidate)
				{
					until.reset();
					xcb_flush(link);
					return;
				}
				pid = xcb_get_property(link, false, window, owner, XCB_ATOM_CARDINAL, 0, 1).sequence;
				classes = xcb_get_property(link, false, window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 0, 1024).sequence;
				xcb_flush(link);
			}
			if (!pid && !classes) return;
			if (pid) receive(pid, process);
			if (classes) receive(classes, names);
			if (!pid && !classes)
			{
				verified = candidate;
				focused = word(process, XCB_ATOM_CARDINAL) == expected || matches(names, window_class);
				until.reset();
			}
		}

		bool changed(bool queued = false)
		{
			bool dirty = false;
			more = false;
			for (unsigned n = 0; n < 128; ++n)
			{
				auto* event = queued ? xcb_poll_for_queued_event(link) : xcb_poll_for_event(link);
				if (!event) return dirty;
				if ((event->response_type & 127) == XCB_PROPERTY_NOTIFY)
				{
					auto* note = reinterpret_cast<xcb_property_notify_event_t*>(event);
					dirty |= note->window == root && note->atom == active;
					dirty |= note->window == candidate && (note->atom == owner || note->atom == XCB_ATOM_WM_CLASS);
				}
				else if ((event->response_type & 127) == XCB_DESTROY_NOTIFY &&
						 reinterpret_cast<xcb_destroy_notify_event_t*>(event)->window == candidate)
				{
					candidate = XCB_WINDOW_NONE;
					dirty = true;
				}
				std::free(event);
			}
			more = true;
			return dirty;
		}
	};

	GameFocus::GameFocus(std::unique_ptr<State> state) : state_(std::move(state)) {}
	GameFocus::~GameFocus() = default;

	Result<std::unique_ptr<GameFocus>> GameFocus::connect(std::string window_class)
	{
		auto state = std::make_unique<State>();
		int screen{};
		auto* link = state->link = xcb_connect(nullptr, &screen);
		if (!link || xcb_connection_has_error(link)) return fail(Errc::io, "connect to XWayland activation");
		auto iter = xcb_setup_roots_iterator(xcb_get_setup(link));
		while (iter.rem && screen-- > 0) xcb_screen_next(&iter);
		if (!iter.rem) return fail(Errc::io, "XWayland default screen");
		state->root = iter.data->root;
		state->window_class = std::move(window_class);
		std::uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
		xcb_change_window_attributes(link, state->root, XCB_CW_EVENT_MASK, &mask);
		auto intern = [link](std::string_view name)
		{
			auto cookie = xcb_intern_atom(link, false, name.size(), name.data());
			auto* reply = xcb_intern_atom_reply(link, cookie, nullptr);
			auto value = reply ? reply->atom : 0;
			std::free(reply);
			return value;
		};
		state->active = intern("_NET_ACTIVE_WINDOW");
		state->owner = intern("_NET_WM_PID");
		if (!state->active || !state->owner) return fail(Errc::io, "XWayland activation properties");
		return std::unique_ptr<GameFocus>(new GameFocus(std::move(state)));
	}

	Result<bool> GameFocus::sample(std::uint32_t pid, Time now)
	{
		auto& s = *state_;
		auto changed = s.changed();
		if (s.expected != pid || changed || (s.until && now >= *s.until))
		{
			s.expected = pid;
			s.begin(now);
		}
		if (!s.more)
		{
			s.advance();
			// A property reply can drain a newer activation notification off the fd.
			if (s.changed(true)) s.begin(now);
		}
		if (xcb_connection_has_error(s.link)) return fail(Errc::io, "lost XWayland activation");
		return pid && !s.more && s.focused;
	}

	std::uint32_t GameFocus::window() const
	{
		return state_->focused && !state_->more ? state_->verified : 0;
	}

	void GameFocus::watch(Poll& poll, std::optional<Time>& until) const
	{
		(void)poll.add(xcb_get_file_descriptor(state_->link));
		if (state_->more) until = Time{};
		else if (state_->until && (!until || *until > *state_->until)) until = state_->until;
	}
} // namespace retinue::session
