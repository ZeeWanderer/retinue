module;
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <set>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		void write_filters(auto* data, std::vector<FissureFilter> const& filters)
		{
			for (auto& filter : filters)
			{
				auto* row = data->add_filters();
				row->set_location(filter.location);
				row->set_mode(filter.mode);
				row->set_steel_path(filter.steel_path);
				row->set_type(filter.type);
			}
		}
		bool read_filters(auto const& data, std::vector<FissureFilter>& filters)
		{
			auto valid = [](std::string const& value)
			{
				return value.size() <= 1024 && !value.contains('\0');
			};
			if (data.filters_size() > 512) return false;
			for (auto& row : data.filters())
			{
				if (!valid(row.location()) || !valid(row.mode()) || !valid(row.steel_path()) || !valid(row.type()))
					return false;
				filters.push_back({row.location(), row.mode(), row.steel_path(), row.type()});
			}
			return true;
		}
		static_assert(int(Mode::off) == wire::OFF && int(Mode::session) == wire::SESSION &&
					  int(Mode::persistent) == wire::PERSISTENT);
	} // namespace

	void write(wire::Request& out, ReadNotifications const&)
	{
		out.mutable_read_notifications();
	}

	void write(wire::Request& out, WatchNotifications const& watch)
	{
		write_cursor(out.mutable_watch_notifications()->mutable_applied(), watch.applied);
	}

	void write(wire::Request& out, SetNotifications const& edit)
	{
		auto* msg = out.mutable_set_notifications();
		msg->set_mutation_id(edit.identity);
		if (edit.expected) msg->set_expected_revision(*edit.expected);
		msg->set_mode(wire::NotificationMode(edit.mode));
		write_filters(msg, edit.filters);
	}

	void write(wire::Request& out, WatchFissures const& watch)
	{
		write_cursor(out.mutable_watch_fissures()->mutable_applied(), watch.applied);
	}
	void write(wire::Request& out, WatchCalendar const& watch)
	{
		write_cursor(out.mutable_watch_calendar()->mutable_applied(), watch.applied);
	}

	std::expected<Request, Response> policy_request(wire::Request& in)
	{
		auto reject = [&](Fault error)
		{
			return std::unexpected(Response{in.id(), std::unexpected(error)});
		};
		if (in.has_read_notifications()) return Request{in.id(), ReadNotifications{}};
		if (in.has_watch_notifications())
			return Request{in.id(), WatchNotifications{cursor(in.watch_notifications().applied())}};
		if (in.has_watch_fissures()) return Request{in.id(), WatchFissures{cursor(in.watch_fissures().applied())}};
		if (in.has_watch_calendar()) return Request{in.id(), WatchCalendar{cursor(in.watch_calendar().applied())}};
		if (in.has_set_notifications())
		{
			auto& edit = in.set_notifications();
			if (!edit.has_mode() || !wire::NotificationMode_IsValid(edit.mode()) || edit.mutation_id().empty() ||
				edit.mutation_id().size() > 96)
				return reject(Fault::invalid);
			std::optional<std::uint64_t> expected;
			if (edit.has_expected_revision()) expected = edit.expected_revision();
			SetNotifications change{edit.mutation_id(), expected, Mode(edit.mode())};
			if (!read_filters(edit, change.filters)) return reject(Fault::invalid);
			return Request{in.id(), std::move(change)};
		}
		return reject(Fault::invalid);
	}

	void write(wire::Response& out, Notifications const& state)
	{
		auto* data = out.mutable_notifications();
		write_cursor(data->mutable_cursor(), state.cursor);
		data->set_mode(wire::NotificationMode(state.mode));
		write_filters(data, state.filters);
	}

	void write(wire::Response& out, Fissures const& list)
	{
		auto* data = out.mutable_fissures();
		write_cursor(data->mutable_cursor(), list.cursor);
		for (auto& item : list.items)
		{
			auto* row = data->add_items();
			row->set_id(item.id);
			row->set_tier(item.tier);
			row->set_mission(item.mission);
			row->set_node(item.node);
			row->set_code(item.code);
			row->set_expiry_ms(item.expiry_ms);
			row->set_hard(item.hard);
		}
	}

	void write(wire::Response& out, Calendar const& list)
	{
		auto* data = out.mutable_calendar();
		write_cursor(data->mutable_cursor(), list.cursor);
		for (auto& item : list.items)
		{
			auto* row = data->add_items();
			row->set_id(item.id);
			row->set_kind(item.kind);
			row->set_name(item.name);
			row->set_phase(item.phase);
			row->set_node(item.node);
			row->set_starts_ms(item.starts_ms);
			row->set_expiry_ms(item.expiry_ms);
		}
	}

	Result<Response> policy_response(wire::Response& in)
	{
		if (in.has_calendar())
		{
			auto& list = in.calendar();
			Calendar value{cursor(list.cursor()), {}};
			if (!value.cursor.epoch || !value.cursor.revision || list.items_size() > 1024)
				return fail(Errc::decode, "invalid world calendar");
			std::set<std::string_view> ids;
			for (auto& item : list.items())
			{
				if (item.id().empty() || !ids.insert(item.id()).second || item.kind().empty() || item.phase().empty() ||
					item.starts_ms() >= item.expiry_ms())
					return fail(Errc::decode, "invalid world interval");
				value.items.emplace_back(
					item.id(), item.kind(), item.name(), item.phase(), item.node(), item.starts_ms(), item.expiry_ms());
			}
			return Response{in.id(), std::move(value)};
		}
		if (in.has_fissures() && in.fissures().cursor().epoch())
		{
			auto& list = in.fissures();
			Fissures value{cursor(list.cursor()), {}};
			std::set<std::string_view> ids;
			for (auto& row : list.items())
			{
				if (row.id().empty() || !ids.insert(row.id()).second || row.node().empty() || row.code().empty() ||
					!row.expiry_ms())
					return fail(Errc::decode, "invalid fissure");
				value.items.push_back(
					{row.id(), row.tier(), row.mission(), row.node(), row.code(), row.expiry_ms(), row.hard()});
			}
			return Response{in.id(), std::move(value)};
		}
		auto& data = in.notifications();
		if (data.has_cursor() && data.cursor().epoch() && wire::NotificationMode_IsValid(data.mode()) &&
			!data.filters().empty())
		{
			Notifications state{cursor(data.cursor()), Mode(data.mode()), {}};
			if (!read_filters(data, state.filters)) return fail(Errc::decode, "invalid notification filters");
			return Response{in.id(), std::move(state)};
		}
		return fail(Errc::decode, "invalid policy response");
	}
} // namespace retinue::service
