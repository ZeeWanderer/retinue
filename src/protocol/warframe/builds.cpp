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
	void write(wire::Request& out, ReadBuilds const& read)
	{
		auto* msg = out.mutable_read_builds();
		msg->set_id(read.id);
		msg->set_after(read.after);
		if (read.applied.epoch) write_cursor(msg->mutable_applied(), read.applied);
	}

	void write(wire::Request& out, EditBuild const& edit)
	{
		auto* msg = out.mutable_edit_build();
		msg->set_mutation_id(edit.identity);
		msg->set_id(edit.id);
		msg->set_revision(edit.revision);
		msg->set_kind(wire::EditBuild::Kind(edit.kind));
		msg->set_name(edit.name);
		msg->set_definition(edit.definition);
		msg->set_member(edit.member);
		msg->set_document(edit.document);
		msg->set_initial_baseline(edit.initial_baseline);
	}

	std::expected<Request, Response> builds_request(wire::Request& in)
	{
		auto reject = [&](Fault error)
		{
			return std::unexpected(Response{in.id(), std::unexpected(error)});
		};
		if (in.has_read_builds())
		{
			auto& msg = in.read_builds();
			auto applied = cursor(msg.applied());
			if (!bounded(msg.id(), 256) || !bounded(msg.after(), 300) || (!msg.id().empty() && !msg.after().empty()) ||
				(msg.has_applied() &&
					(!msg.id().empty() || !msg.after().empty() || !applied.epoch || !applied.revision)))
				return reject(Fault::invalid);
			return Request{in.id(), ReadBuilds{msg.id(), msg.after(), applied}};
		}
		if (in.has_edit_build())
		{
			auto& msg = in.edit_build();
			if (!wire::EditBuild::Kind_IsValid(msg.kind()) || msg.kind() == wire::EditBuild::UNKNOWN ||
				msg.mutation_id().empty() || !bounded(msg.mutation_id(), 96) || msg.id().empty() ||
				!bounded(msg.id(), 256) || !bounded(msg.name(), 256) || !bounded(msg.definition(), 1024) ||
				!bounded(msg.member(), 512) || !bounded(msg.document(), max_frame) || msg.revision() >= INT64_MAX)
				return reject(Fault::invalid);
			auto kind = BuildEdit(msg.kind());
			bool create = kind == BuildEdit::create;
			bool seed = create && !msg.member().empty();
			if (create != (msg.revision() == 0) || create != !msg.definition().empty() ||
				(!create && !msg.initial_baseline().empty()) || !bounded(msg.initial_baseline(), max_frame) ||
				(create || kind == BuildEdit::rename) != !msg.name().empty() ||
				(seed || kind == BuildEdit::put_member || kind == BuildEdit::remove_member) != !msg.member().empty() ||
				(seed || kind == BuildEdit::put_member || kind == BuildEdit::options || kind == BuildEdit::baseline) !=
					!msg.document().empty())
				return reject(Fault::invalid);
			return Request{in.id(), EditBuild{msg.mutation_id(), msg.id(), msg.revision(), kind, msg.name(),
										msg.definition(), msg.member(), msg.document(), msg.initial_baseline()}};
		}
		return reject(Fault::invalid);
	}

	void write(wire::Response& out, Builds const& groups)
	{
		auto* list = out.mutable_builds();
		list->set_next(groups.next);
		write_cursor(list->mutable_cursor(), groups.cursor);
		for (auto& entry : groups.groups)
		{
			auto* row = list->add_groups();
			row->set_id(entry.id);
			row->set_revision(entry.revision);
			row->set_name(entry.name);
			row->set_definition(entry.definition);
			row->set_members(entry.members);
			row->set_document(entry.document);
			row->set_plan_stamp(entry.plan_stamp);
		}
	}

	void write(wire::Response& out, BuildReceipt const& result)
	{
		out.mutable_build_receipt()->set_id(result.id);
		out.mutable_build_receipt()->set_revision(result.revision);
	}

	Result<Response> builds_response(wire::Response& in)
	{
		auto valid_key = [](auto const& row)
		{
			return !row.id().empty() && bounded(row.id(), 256) && row.revision() && row.revision() <= INT64_MAX;
		};
		if (in.has_build_receipt())
		{
			auto& row = in.build_receipt();
			if (!valid_key(row)) return fail(Errc::decode, "invalid build receipt");
			return Response{in.id(), BuildReceipt{row.id(), row.revision()}};
		}
		if (in.has_builds())
		{
			Builds list{{}, in.builds().next(), cursor(in.builds().cursor())};
			if (!list.cursor.epoch || !list.cursor.revision || !bounded(list.next, 300) ||
				(!list.next.empty() && !in.builds().groups_size()))
				return fail(Errc::decode, "invalid build edition");
			if (in.builds().groups_size() > 128) return fail(Errc::decode, "too many groups");
			for (auto& row : in.builds().groups())
			{
				if (!valid_key(row) || row.plan_stamp() > INT64_MAX || row.name().empty() || row.definition().empty())
					return fail(Errc::decode, "invalid saved build");
				list.groups.emplace_back(row.id(), row.revision(), row.name(), row.definition(), row.members(),
					row.document(), row.plan_stamp());
			}
			return Response{in.id(), std::move(list)};
		}
		return fail(Errc::decode, "invalid builds response");
	}
} // namespace retinue::service
