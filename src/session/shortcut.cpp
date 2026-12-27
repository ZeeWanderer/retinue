module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <dbus/dbus.h>

module retinue.desktop;
import retinue.paths;
import retinue.xdg;
import retinue.launch;

namespace retinue::session
{
	namespace
	{
		using namespace std::chrono_literals;
		using Time = Poll::Clock::time_point;
		using Message = std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)>;
		using Iter = DBusMessageIter;
		constexpr auto portal = "org.freedesktop.portal.Desktop";
		constexpr auto desktop = "/org/freedesktop/portal/desktop";
		constexpr auto shortcuts = "org.freedesktop.portal.GlobalShortcuts";
		constexpr auto request = "org.freedesktop.portal.Request";
		constexpr auto registry = "org.freedesktop.host.portal.Registry";
		constexpr auto portal_session = "org.freedesktop.portal.Session";

		Message call(char const* interface, char const* method)
		{
			return {dbus_message_new_method_call(portal, desktop, interface, method), dbus_message_unref};
		}

		bool append(Iter& it, char const* text, int type = DBUS_TYPE_STRING)
		{
			return dbus_message_iter_append_basic(&it, type, &text);
		}

		bool group(Iter& it, int type, char const* signature, auto write)
		{
			Iter child;
			if (!dbus_message_iter_open_container(&it, type, signature, &child)) return false;
			if (!write(child))
			{
				dbus_message_iter_abandon_container(&it, &child);
				return false;
			}
			return dbus_message_iter_close_container(&it, &child);
		}

		bool entry(Iter& out, char const* name, char const* value)
		{
			return group(out, DBUS_TYPE_DICT_ENTRY, nullptr,
				[&](Iter& pair)
				{
					return append(pair, name) &&
					       group(pair, DBUS_TYPE_VARIANT, "s", [&](Iter& item) { return append(item, value); });
				});
		}

		std::string_view field(Iter& it, int type = DBUS_TYPE_STRING)
		{
			if (dbus_message_iter_get_arg_type(&it) != type) return {};
			char const* text{};
			dbus_message_iter_get_basic(&it, &text);
			return text;
		}

		bool includes(Iter& value, std::string_view expected)
		{
			if (dbus_message_iter_get_arg_type(&value) != DBUS_TYPE_ARRAY) return false;
			Iter rows;
			dbus_message_iter_recurse(&value, &rows);
			while (dbus_message_iter_get_arg_type(&rows) == DBUS_TYPE_STRUCT)
			{
				Iter item;
				dbus_message_iter_recurse(&rows, &item);
				if (field(item) == expected) return true;
				dbus_message_iter_next(&rows);
			}
			return false;
		}

	} // namespace

	// Registry.Register resolves the desktop ID, not the executable basename.
	Status desktop_entry(std::string const& id, bool screenshot)
	{
		if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
							  std::string::npos)
			return fail(Errc::invalid, "desktop identifier");
		auto const& exe = installed_executable();
		if (!exe) return std::unexpected(exe.error());
		auto paths = Paths::discover();
		if (!paths) return std::unexpected(paths.error());
		auto command = xdg::executable(*exe);
		if (!command) return std::unexpected(command.error());
		auto body = "[Desktop Entry]\nType=Application\nName=" + id.substr(id.rfind('.') + 1) + "\nExec=" + *command +
		            "\nTerminal=false\nNoDisplay=true\nCategories=Game;Utility;\n";
		if (screenshot) body += "X-KDE-DBUS-Restricted-Interfaces=org.kde.KWin.ScreenShot2\n";
		return xdg::install(paths->applications / (id + ".desktop"), body);
	}

	struct GlobalShortcut::State
	{
		enum class Step
		{
			registration,
			create,
			bind,
			granted
		};
		Step step{};
		Binding binding;
		DBusConnection* link{};
		int fd{-1};
		std::string owner, session_path, request_path, prefix;
		std::uint32_t serial{};
		Time timeout{};
		bool more{};

		~State()
		{
			// The portal ties the lifetime of its sessions to this private connection.
			if (link)
			{
				dbus_connection_close(link);
				dbus_connection_unref(link);
			}
		}

		Status issue(Step next)
		{
			auto message = next == Step::registration ?
			                   call(registry, "Register") :
			                   call(shortcuts, next == Step::create ? "CreateSession" : "BindShortcuts");
			if (!message) return fail(Errc::allocation, "shortcut request");
			Iter it;
			dbus_message_iter_init_append(message.get(), &it);
			bool ok = true;
			if (next == Step::registration) ok = append(it, binding.app_id.c_str());
			if (next == Step::bind)
			{
				ok = append(it, session_path.c_str(), DBUS_TYPE_OBJECT_PATH) &&
				     group(it, DBUS_TYPE_ARRAY, "(sa{sv})",
						 [&](Iter& rows)
						 {
							 return group(rows, DBUS_TYPE_STRUCT, nullptr,
								 [&](Iter& row)
								 {
									 return append(row, binding.id.c_str()) &&
									        group(row, DBUS_TYPE_ARRAY, "{sv}",
												[&](Iter& options)
												{
													return entry(options, "description", binding.description.c_str()) &&
													       entry(options, "preferred_trigger", binding.trigger.c_str());
												});
								 });
						 }) &&
				     append(it, "");
			}
			auto token = next == Step::create ? "retinue_create" : "retinue_bind";
			ok = ok &&
			     group(it, DBUS_TYPE_ARRAY, "{sv}",
					 [&](Iter& options)
					 {
						 return next == Step::registration ||
						        (entry(options, "handle_token", token) &&
									(next != Step::create || entry(options, "session_handle_token", "retinue_keys")));
					 });
			if (!ok || !dbus_connection_send(link, message.get(), &serial))
				return fail(Errc::allocation, "send global shortcut request");
			request_path = prefix + token;
			step = next;
			timeout = Poll::Clock::now() + 10s;
			return {};
		}

		Status response(DBusMessage* message)
		{
			if (!dbus_message_has_signature(message, "ua{sv}")) return fail(Errc::decode, "shortcut response");
			Iter it, dict;
			dbus_message_iter_init(message, &it);
			std::uint32_t result;
			dbus_message_iter_get_basic(&it, &result);
			if (result) return fail(Errc::io, "shortcut declined", result);
			dbus_message_iter_next(&it);
			dbus_message_iter_recurse(&it, &dict);
			while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY)
			{
				Iter pair, item;
				dbus_message_iter_recurse(&dict, &pair);
				auto name = field(pair);
				dbus_message_iter_next(&pair);
				dbus_message_iter_recurse(&pair, &item);
				if (name == "session_handle" && step == Step::create)
				{
					session_path = field(item);
					if (session_path.empty()) session_path = field(item, DBUS_TYPE_OBJECT_PATH);
					if (!dbus_validate_path(session_path.c_str(), nullptr))
						return fail(Errc::decode, "shortcut session path");
					return issue(Step::bind);
				}
				if (name == "shortcuts" && step == Step::bind && includes(item, binding.id))
				{
					step = Step::granted;
					serial = 0;
					return {};
				}
				dbus_message_iter_next(&dict);
			}
			return fail(Errc::io, "shortcut not granted");
		}

		Status consume(DBusMessage* message, unsigned& count)
		{
			if (serial && dbus_message_get_reply_serial(message) == serial)
			{
				serial = 0;
				if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_RETURN)
					return fail(Errc::io, "portal rejected shortcut setup", unsigned(step));
				if (step == Step::registration)
				{
					auto* sender = dbus_message_get_sender(message);
					if (!sender) return fail(Errc::decode, "portal identity");
					owner = sender;
					return issue(Step::create);
				}
				Iter it;
				if (!dbus_message_has_sender(message, owner.c_str()) || !dbus_message_iter_init(message, &it))
					return fail(Errc::decode, "shortcut request handle");
				request_path = field(it, DBUS_TYPE_OBJECT_PATH);
				if (request_path.empty()) return fail(Errc::decode, "shortcut request path");
				// The user may keep a permission dialog open.
				timeout = Poll::Clock::now() + 10min;
				return {};
			}
			if (owner.empty() || !dbus_message_has_sender(message, owner.c_str())) return {};
			if (dbus_message_is_signal(message, portal_session, "Closed") && !session_path.empty() &&
				dbus_message_has_path(message, session_path.c_str()))
				return fail(Errc::io, "shortcut session closed");
			if (step != Step::granted && dbus_message_is_signal(message, request, "Response") &&
				dbus_message_has_path(message, request_path.c_str()))
				return response(message);
			if (step != Step::granted || !dbus_message_has_path(message, desktop) ||
				!dbus_message_is_signal(message, shortcuts, binding.release ? "Deactivated" : "Activated") ||
				!dbus_message_has_signature(message, "osta{sv}"))
				return {};
			Iter it;
			dbus_message_iter_init(message, &it);
			if (field(it, DBUS_TYPE_OBJECT_PATH) == session_path && dbus_message_iter_next(&it) &&
				field(it) == binding.id)
				++count;
			return {};
		}
	};

	GlobalShortcut::GlobalShortcut(std::unique_ptr<State> state) : state_(std::move(state)) {}
	GlobalShortcut::~GlobalShortcut() = default;
	bool GlobalShortcut::granted() const
	{
		return state_->step == State::Step::granted;
	}

	Result<std::unique_ptr<GlobalShortcut>> GlobalShortcut::bind(Binding binding)
	{
		if (auto ok = desktop_entry(binding.app_id, binding.screenshot); !ok) return std::unexpected(ok.error());
		auto s = std::make_unique<State>();
		s->binding = std::move(binding);
		s->link = dbus_bus_get_private(DBUS_BUS_SESSION, nullptr);
		if (!s->link) return fail(Errc::io, "global shortcuts session bus");
		dbus_connection_set_exit_on_disconnect(s->link, false);
		if (!dbus_connection_get_unix_fd(s->link, &s->fd)) return fail(Errc::io, "shortcut descriptor");
		std::string peer = dbus_bus_get_unique_name(s->link);
		if (!peer.empty() && peer.front() == ':') peer.erase(0, 1);
		std::replace(peer.begin(), peer.end(), '.', '_');
		s->prefix = "/org/freedesktop/portal/desktop/request/" + peer + "/";
		for (auto interface : {request, shortcuts, portal_session})
		{
			auto match = std::string("type='signal',sender='") + portal + "',interface='" + interface + "'";
			dbus_bus_add_match(s->link, match.c_str(), nullptr);
		}
		auto ok = s->issue(State::Step::registration);
		if (!ok) return std::unexpected(ok.error());
		return std::unique_ptr<GlobalShortcut>(new GlobalShortcut(std::move(s)));
	}

	Result<unsigned> GlobalShortcut::drain(Time now)
	{
		auto& s = *state_;
		if (!dbus_connection_read_write(s.link, 0)) return fail(Errc::io, "shortcut connection lost");
		s.more = false;
		unsigned count{};
		for (auto i = 0; i < 64; ++i)
		{
			Message msg(dbus_connection_pop_message(s.link), dbus_message_unref);
			if (!msg) break;
			if (auto ok = s.consume(msg.get(), count); !ok) return std::unexpected(ok.error());
			s.more = i == 63;
		}
		if (!granted() && now >= s.timeout) return fail(Errc::io, "shortcut setup timed out");
		return count;
	}

	void GlobalShortcut::watch(Poll& poll, std::optional<Time>& until) const
	{
		(void)poll.add(state_->fd, dbus_connection_has_messages_to_send(state_->link));
		auto due = state_->more ? Time{} : state_->timeout;
		if ((state_->more || !granted()) && (!until || *until > due)) until = due;
	}
} // namespace retinue::session
