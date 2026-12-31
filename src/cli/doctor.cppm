module;
#include <array>
#include <chrono>
#include <cstdio>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <dbus/dbus.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

export module retinue.cli.doctor;
import retinue.cli.terminal;
import retinue.tools.output;
import retinue.daemon.storage.history;
import retinue.inspect.compatibility;

namespace retinue::cli
{
	namespace
	{
		using namespace service;
		using namespace std::chrono_literals;

		struct Findings
		{
			struct Row
			{
				std::string_view state, source;
				std::string label, detail;
			};
			std::vector<Row> rows;
			bool failed{};
			std::string hash, analyzer;
			bool cached{};

			void add(std::string_view state, std::string_view source, std::string label, std::string_view detail)
			{
				failed |= state == "fail";
				rows.emplace_back(state, source, std::move(label), std::string(detail));
			}

			void installation(Game game)
			{
				if (game == Game::arc) return;
				auto result = inspect::installed(game == Game::warframe);
				if (!result) return add("unknown", "files", "Game installation", result.error().operation);
				hash = result->hash;
				analyzer = result->analyzer;
				cached = result->cached;
				for (auto& check : result->checks.rows())
				{
					using enum image::State;
					auto state = check.state == verified             ? "ok" :
					             check.state == image::State::failed ? "fail" :
					             check.state == blocked              ? "blocked" :
					                                                   "unknown";
					add(state, "files", check.label, check.detail);
				}
			}

			void observations(std::string const& path, Game game)
			{
				auto deadline = tools::Clock::now() + 3s;
				auto session = tools::read<Session>(path, ReadSession{game}, deadline);
				if (!session) return add("fail", "session", "Companion", session.error().operation);
				if (!session->process.pid) return add("untested", "session", "Companion", "not connected");
				add("ok", "session", "Companion", std::format("game PID {}", session->process.pid));
				auto request = tools::read<CommandResult>(path, Command{game, Action::refresh_status, {}}, deadline);
				bool live = request && request->applied;
				if (live)
				{
					auto current = tools::read<Session>(path, ReadSession{game}, deadline);
					if (!current || current->process.pid != session->process.pid ||
						current->process.started != session->process.started)
						return add("unknown", "session", "Current checks", "game session changed or expired");
					session = std::move(current);
				}
				if (!live)
					add("unknown", "session", "Live reply", request ? request->detail : request.error().operation);
				if (!session->health) return add("untested", "session", "Checks", "no report this session");
				auto& state = *session->health;
				add("ok", "session", "Last report",
					std::format(
						"{}; overlay {}, HUD {}", state.build, state.overlay ? "on" : "off", state.hud ? "on" : "off"));
				for (auto& check : state.checks)
					add(!check.passed ? "untested" :
						*check.passed ? "ok" :
										"fail",
						"reported", check.name, check.detail);
			}

			void local_history(Game game)
			{
				auto saved = saved_issues(game);
				if (!saved) return add("fail", "stored", "Unresolved incidents", saved.error().operation);
				if (!*saved) return add("unknown", "stored", "Unresolved incidents", "no recorded history available");
				history(std::move(**saved), true);
			}

			void history(Result<Incidents> incidents, bool stored)
			{
				auto source = stored ? "stored" : "history";
				if (!incidents) return add("fail", source, "Unresolved incidents", incidents.error().operation);
				if (incidents->issues.empty()) return add("ok", source, "Unresolved incidents", "none");
				for (auto& issue : incidents->issues) add("fail", source, issue.name, incident_detail(issue));
			}

			int print(Game game, bool json) const
			{
				if (json)
				{
					retinue::json::Document doc;
					retinue::json::Object root(doc, doc.root);
					root.text("game", tools::name(game));
					if (!hash.empty())
					{
						auto files = root.object("installation");
						files.text("sha256", hash);
						if (!analyzer.empty()) files.text("analyzer_build_id", analyzer);
						files.flag("cached", cached);
					}
					auto* list = root.array("checks");
					for (auto& check : rows)
					{
						auto row = root.add(list);
						row.text("source", check.source);
						row.text("state", check.state);
						row.text("name", check.label);
						row.text("detail", check.detail);
					}
					auto encoded = doc.encode();
					if (!encoded || std::puts(encoded->c_str()) < 0) return 1;
				}
				else
				{
					for (auto& row : rows)
					{
						auto line = std::format("{:<9} {:<9} {}{}{}", row.state, row.source, row.label,
							row.detail.empty() ? "" : ": ", row.detail);
						std::puts(line.c_str());
					}
				}
				return failed ? 1 : 0;
			}
		};
	} // namespace

	// Do not turn a status probe into a systemd socket activation. Explicit
	// sockets are independent of the current user's managed service.
	export struct LocalState
	{
		std::string_view state;
		char const* detail;
		bool failed{};
	};

	namespace
	{
		constexpr LocalState unknown{"unknown", "Cannot inspect systemd user units", true};

		constexpr auto daemon = "/org/freedesktop/systemd1/unit/retinue_2ddaemon_2eservice";
		constexpr auto listener = "/org/freedesktop/systemd1/unit/retinue_2ddaemon_2esocket";
		using Message = std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)>;

		void disconnect(DBusConnection* bus)
		{
			dbus_connection_close(bus);
			dbus_connection_unref(bus);
		}

		Message property(DBusConnection* bus, char const* unit, char const* interface, char const* key)
		{
			Message call(
				dbus_message_new_method_call("org.freedesktop.systemd1", unit, DBUS_INTERFACE_PROPERTIES, "Get"),
				dbus_message_unref);
			if (!call || !dbus_message_append_args(
							 call.get(), DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID))
				return {nullptr, dbus_message_unref};
			dbus_message_set_auto_start(call.get(), false);
			return {dbus_connection_send_with_reply_and_block(bus, call.get(), 1500, nullptr), dbus_message_unref};
		}

		std::string_view field(DBusMessageIter& it)
		{
			if (dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) return {};
			char const* value{};
			dbus_message_iter_get_basic(&it, &value);
			return value;
		}

		std::string active_state(DBusConnection* bus, char const* unit)
		{
			auto reply = property(bus, unit, "org.freedesktop.systemd1.Unit", "ActiveState");
			DBusMessageIter outer, value;
			if (!reply || !dbus_message_has_signature(reply.get(), "v") || !dbus_message_iter_init(reply.get(), &outer))
				return {};
			dbus_message_iter_recurse(&outer, &value);
			return std::string(field(value));
		}

		bool single_entry(Message const& reply, DBusMessageIter& fields)
		{
			DBusMessageIter outer, array, row;
			if (!reply || !dbus_message_has_signature(reply.get(), "v") || !dbus_message_iter_init(reply.get(), &outer))
				return false;
			dbus_message_iter_recurse(&outer, &array);
			if (dbus_message_iter_get_arg_type(&array) != DBUS_TYPE_ARRAY) return false;
			dbus_message_iter_recurse(&array, &row);
			if (dbus_message_iter_get_arg_type(&row) != DBUS_TYPE_STRUCT) return false;
			dbus_message_iter_recurse(&row, &fields);
			return !dbus_message_iter_next(&row);
		}

		LocalState idle_service(DBusConnection* bus, std::string const& endpoint)
		{
			// ExecStart can point at a different installation from this CLI.
			auto reply = property(bus, daemon, "org.freedesktop.systemd1.Service", "ExecStart");
			DBusMessageIter fields;
			if (!single_entry(reply, fields)) return unknown;
			auto path = field(fields);
			if (!path.starts_with('/')) return unknown;
			struct stat info{};
			if (::stat(path.data(), &info) || !S_ISREG(info.st_mode) || ::access(path.data(), X_OK))
				return {"unavailable", "Registered daemon is missing or not executable", true};
			// ActiveState describes the manager's socket, not this process's
			// runtime directory. Inspect both without waking the worker.
			auto listen = property(bus, listener, "org.freedesktop.systemd1.Socket", "Listen");
			if (!single_entry(listen, fields)) return unknown;
			if (field(fields) != "Stream" || !dbus_message_iter_next(&fields)) return unknown;
			auto socket = field(fields);
			if (!socket.starts_with('/') || ::lstat(socket.data(), &info) || !S_ISSOCK(info.st_mode) ||
				info.st_uid != ::geteuid() || ::access(socket.data(), W_OK))
				return {"unavailable", "Registered daemon socket is missing or inaccessible", true};
			struct stat client{};
			if (::stat(endpoint.c_str(), &client) || client.st_dev != info.st_dev || client.st_ino != info.st_ino)
				return {"unavailable", "Registered socket does not match this client's endpoint", true};
			return {"idle", "Daemon idle; socket ready"};
		}
	} // namespace

	export std::optional<LocalState> availability(bool managed, std::string const& path)
	{
		if (!managed) return {};
		std::unique_ptr<DBusConnection, decltype(&disconnect)> connection(
			dbus_bus_get_private(DBUS_BUS_SESSION, nullptr), disconnect);
		if (!connection) return unknown;
		dbus_connection_set_exit_on_disconnect(connection.get(), false);
		auto service = active_state(connection.get(), daemon);
		if (service == "active" || service == "reloading") return {};
		if (service == "failed") return LocalState{"failed", "Daemon failed", true};
		if (service == "activating") return LocalState{"activating", "Daemon starting"};
		if (service == "deactivating") return LocalState{"deactivating", "Daemon stopping"};
		if (service != "inactive") return unknown;
		auto socket = active_state(connection.get(), listener);
		if (socket == "active") return idle_service(connection.get(), path);
		if (socket == "failed") return LocalState{"failed", "Daemon socket failed", true};
		if (socket == "activating") return LocalState{"activating", "Daemon socket starting"};
		if (socket == "deactivating") return LocalState{"deactivating", "Daemon socket stopping"};
		// A manually started daemon can use the default path without either unit.
		if (socket == "inactive") return {};
		return unknown;
	}

	export Result<Incidents> incidents(std::string const& path, ReadIncidents request, bool managed)
	{
		if (!availability(managed, path))
		{
			auto result = tools::read<Incidents>(path, request, tools::Clock::now() + 3s);
			if (result || !managed || result.error().code != Errc::io) return result;
		}
		auto saved = saved_issues(request.game, request.history);
		if (!saved) return std::unexpected(saved.error());
		if (!*saved) return fail(Errc::io, "no recorded incident history available");
		return std::move(**saved);
	}

	export int doctor(std::string const& path, Game game, bool managed, bool json)
	{
		Findings rows;
		rows.installation(game);
		if (auto state = availability(managed, path))
		{
			rows.add(state->failed ? "fail" : state->state, "service", "Daemon", state->detail);
			rows.add("untested", "session", "Companion", "no live probe");
			rows.local_history(game);
			return rows.print(game, json);
		}
		auto status = tools::read<ServiceStatus>(path, ReadService{}, tools::Clock::now() + 3s);
		if (!status)
		{
			rows.add("fail", "service", "Daemon", status.error().operation);
			rows.add("unknown", "session", "Companion", "daemon unavailable");
			if (managed) rows.local_history(game);
			else rows.add("unknown", "history", "Unresolved incidents", "daemon unavailable");
			return rows.print(game, json);
		}
		rows.add("ok", "service", "Daemon", status->build);
		rows.observations(path, game);
		rows.history(tools::read<Incidents>(path, ReadIncidents{game}, tools::Clock::now() + 3s), false);
		return rows.print(game, json);
	}
} // namespace retinue::cli
