module;

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <new>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <dbus/dbus.h>

module retinue.window_capture;
import retinue.desktop;

namespace retinue::session
{
	namespace
	{
		using namespace std::chrono_literals;
		using Message = std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)>;
		using Iter = DBusMessageIter;
		using Clock = Poll::Clock;

		std::string_view text(Iter& field)
		{
			if (dbus_message_iter_get_arg_type(&field) != DBUS_TYPE_STRING) return {};
			char const* s{};
			dbus_message_iter_get_basic(&field, &s);
			return s;
		}

		std::optional<Iter> property(DBusMessage* reply, std::string_view name)
		{
			Iter root{}, items{};
			if (dbus_message_has_signature(reply, "a{sv}") && dbus_message_iter_init(reply, &root))
			{
				dbus_message_iter_recurse(&root, &items);
				while (dbus_message_iter_get_arg_type(&items) == DBUS_TYPE_DICT_ENTRY)
				{
					Iter pair{};
					dbus_message_iter_recurse(&items, &pair);
					if (text(pair) == name && dbus_message_iter_next(&pair))
					{
						Iter value{};
						dbus_message_iter_recurse(&pair, &value);
						return value;
					}
					dbus_message_iter_next(&items);
				}
			}
			return {};
		}

		struct Request
		{
			Clock::time_point deadline = Clock::now() + 3s;
			std::stop_token stop;
			DBusConnection* bus = dbus_bus_get_private(DBUS_BUS_SESSION, nullptr);
			~Request()
			{
				if (bus)
				{
					dbus_connection_close(bus);
					dbus_connection_unref(bus);
				}
			}

			Status check() const
			{
				if (stop.stop_requested()) return fail(Errc::cancelled, "window capture cancelled");
				if (Clock::now() >= deadline) return fail(Errc::io, "KWin capture timeout");
				return {};
			}

			Result<Message> call(
				char const* path, char const* interface, char const* method, char const* argument, int fd = -1)
			{
				Message request(
					dbus_message_new_method_call("org.kde.KWin", path, interface, method), dbus_message_unref);
				if (!request) return fail(Errc::allocation, "KWin request");
				Iter fields{};
				dbus_message_iter_init_append(request.get(), &fields);
				if (!dbus_message_iter_append_basic(&fields, DBUS_TYPE_STRING, &argument))
					return fail(Errc::allocation, "KWin argument");
				if (fd >= 0)
				{
					Iter dict{};
					if (!dbus_message_iter_open_container(&fields, DBUS_TYPE_ARRAY, "{sv}", &dict) ||
						!dbus_message_iter_close_container(&fields, &dict) ||
						!dbus_message_iter_append_basic(&fields, DBUS_TYPE_UNIX_FD, &fd))
						return fail(Errc::io, "KWin capture descriptor");
				}
				if (auto ok = check(); !ok) return std::unexpected(ok.error());
				auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
				Message reply(
					dbus_connection_send_with_reply_and_block(bus, request.get(), std::max(1, int(remaining)), nullptr),
					dbus_message_unref);
				if (!reply) return fail(Errc::io, "KWin window request failed");
				return reply;
			}

			Result<std::string> find(std::string const& klass)
			{
				auto reply = call("/WindowsRunner", "org.kde.krunner1", "Match", klass.c_str());
				if (!reply) return std::unexpected(reply.error());
				Iter root{}, rows{};
				if (!dbus_message_has_signature(reply->get(), "a(sssida{sv})") ||
					!dbus_message_iter_init(reply->get(), &root))
					return fail(Errc::decode, "invalid KWin window matches");
				dbus_message_iter_recurse(&root, &rows);
				std::string selected;
				unsigned count{};
				while (dbus_message_iter_get_arg_type(&rows) == DBUS_TYPE_STRUCT)
				{
					if (++count > 64) return fail(Errc::invalid, "too many KWin window matches");
					Iter row{};
					dbus_message_iter_recurse(&rows, &row);
					auto id = text(row);
					dbus_message_iter_next(&rows);
					if (!id.starts_with("0_")) continue;
					id.remove_prefix(2);
					if (id.starts_with('{') && id.ends_with('}')) id = id.substr(1, id.size() - 2);
					if (id.empty() || id.size() > 64) continue;
					auto info = call("/KWin", "org.kde.KWin", "getWindowInfo", std::string(id).c_str());
					if (!info) return std::unexpected(info.error());
					auto actual = property(info->get(), "resourceClass");
					if (!actual || text(*actual) != klass) continue;
					if (!selected.empty() && selected != id) return fail(Errc::invalid, "ambiguous game window");
					selected = id;
				}
				if (selected.empty()) return fail(Errc::invalid, "game window not found");
				return selected;
			}

			Result<paint::Buffer> image(DBusMessage* reply, int fd) const
			{
				auto number = [&](char const* name)
				{
					auto it = property(reply, name);
					std::uint32_t value{};
					if (it && dbus_message_iter_get_arg_type(&*it) == DBUS_TYPE_UINT32)
						dbus_message_iter_get_basic(&*it, &value);
					return value;
				};
				auto type = property(reply, "type");
				auto width = number("width"), height = number("height"), stride = number("stride"),
					 format = number("format");
				if (!type || text(*type) != "raw" || !width || !height || width > 16384 || height > 16384 ||
					stride % 4 || stride < width * 4 || stride > (128u << 20) / height)
					return fail(Errc::invalid, "invalid KWin image size or layout");
				// QImage RGB32, ARGB32 and ARGB32_Premultiplied are native words.
				// RGBX8888, RGBA8888 and RGBA8888_Premultiplied are byte ordered.
				bool rgba = format >= 16 && format <= 18;
				if (!rgba && (format < 4 || format > 6)) return fail(Errc::decode, "unsupported KWin image format");
				auto words = std::size_t(stride / 4) * height;
				std::shared_ptr<std::uint32_t[]> data(new (std::nothrow) std::uint32_t[words]);
				if (!data) return fail(Errc::allocation, "KWin image");
				Poll wait;
				(void)wait.add(fd);
				auto* bytes = reinterpret_cast<char*>(data.get());
				for (std::size_t left = words * 4; left;)
				{
					if (auto ok = check(); !ok) return std::unexpected(ok.error());
					auto n = ::recv(fd, bytes, left, MSG_DONTWAIT);
					if (n < 0 && errno == EINTR) continue;
					if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
					{
						if (auto ok = wait.wait(std::min(deadline, Clock::now() + 50ms)); !ok)
							return std::unexpected(ok.error());
						continue;
					}
					if (n <= 0) return fail(Errc::io, "incomplete KWin image");
					left -= n;
					bytes += n;
				}
				for (unsigned y = 0; format != 6 && y < height; ++y)
				{
					auto* row = data.get() + y * (stride / 4);
					for (unsigned x = 0; x < width; ++x)
					{
						auto px = row[x];
						if (rgba) px = (px & 0xff00ff00u) | ((px & 255) << 16) | ((px >> 16) & 255);
						if (format == 4 || format == 16) px |= 0xff000000u;
						if ((format == 5 || format == 17) && (px >> 24) != 255)
						{
							auto a = px >> 24;
							auto scale = [&](unsigned ch)
							{
								return ((ch & 255) * a + 127) / 255;
							};
							px = (a << 24) | (scale(px >> 16) << 16) | (scale(px >> 8) << 8) | scale(px);
						}
						row[x] = px;
					}
				}
				return paint::Buffer::map({int(width), int(height)}, int(stride / 4), std::move(data), words);
			}
		};
	} // namespace

	Result<paint::Buffer> capture_window(std::string const& app_id, std::string const& klass, std::stop_token stop)
	{
		if (auto ok = desktop_entry(app_id, true); !ok) return std::unexpected(ok.error());
		Request request{.stop = stop};
		if (!request.bus) return fail(Errc::io, "KWin session bus");
		dbus_connection_set_exit_on_disconnect(request.bus, false);
		auto window = request.find(klass);
		if (!window) return std::unexpected(window.error());
		int sockets[2];
		if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets)) return fail(Errc::io, "capture pipe", errno);
		Fd read(sockets[0]), write(sockets[1]);
		auto reply = request.call(
			"/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2", "CaptureWindow", window->c_str(), write.get());
		write = Fd{};
		if (!reply) return std::unexpected(reply.error());
		return request.image(reply->get(), read.get());
	}
} // namespace retinue::session
