module;
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	void write(wire::Request& out, OverframeSession const& op)
	{
		auto& msg = *out.mutable_overframe_session();
		msg.set_action(static_cast<wire::OverframeSession::Action>(op.action));
		msg.set_account(op.account);
	}

	void write(wire::Response& out, OverframeProfile const& data)
	{
		auto& msg = *out.mutable_overframe_profile();
		msg.set_account(data.account);
		msg.set_name(data.name);
	}

	void write(wire::Request& out, BrowseBuilds const& query)
	{
		auto& msg = *out.mutable_browse_builds();
		msg.set_definition(query.definition);
		msg.set_title(query.title);
		msg.set_order(static_cast<wire::BrowseBuilds::Order>(query.order));
		msg.set_offset(query.offset);
		msg.set_limit(query.limit);
		msg.set_scope(static_cast<wire::BrowseBuilds::Scope>(query.scope));
		msg.set_account(query.account);
	}

	void write(wire::Request& out, PreviewBuild const& query)
	{
		out.mutable_preview_build()->set_id(query.id);
		out.mutable_preview_build()->set_account(query.account);
	}

	std::expected<Request, Response> imports_request(wire::Request& in)
	{
		auto reject = std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
		if (in.has_overframe_session())
		{
			auto& q = in.overframe_session();
			if (!wire::OverframeSession::Action_IsValid(q.action()) ||
				(q.action() == wire::OverframeSession::SIGN_OUT) != bool(q.account()))
				return reject;
			return Request{in.id(), OverframeSession{OverframeSession::Action(q.action()), q.account()}};
		}
		if (in.has_preview_build())
		{
			auto id = in.preview_build().id();
			if (!id || id > INT64_MAX) return reject;
			return Request{in.id(), PreviewBuild{id, in.preview_build().account()}};
		}
		auto& q = in.browse_builds();
		unsigned limit = q.has_limit() ? q.limit() : 30;
		if (!wire::BrowseBuilds::Scope_IsValid(q.scope()) ||
			(q.scope() != wire::BrowseBuilds::EVERYONE) != bool(q.account()) ||
			(q.definition().empty() && !q.account()) || !bounded(q.definition(), 1024) || !bounded(q.title(), 200) ||
			!wire::BrowseBuilds::Order_IsValid(q.order()) || q.offset() > 1000000 || !limit || limit > 100)
			return reject;
		return Request{in.id(), BrowseBuilds{q.definition(), q.title(), BrowseBuilds::Order(q.order()), q.offset(),
									limit, BrowseBuilds::Scope(q.scope()), q.account()}};
	}

	void write(wire::Response& out, SourceBuilds const& data)
	{
		auto& msg = *out.mutable_source_builds();
		msg.set_total(data.total);
		for (auto& r : data.rows)
		{
			auto* entry = msg.add_rows();
			entry->set_id(r.id);
			entry->set_definition(r.definition);
			entry->set_title(r.title);
			entry->set_author(r.author);
			entry->set_updated(r.updated);
			entry->set_created(r.created);
			entry->set_score(r.score);
			entry->set_forma(r.forma);
		}
		msg.set_fingerprint(data.fingerprint);
		msg.set_member_id(data.member_id);
		msg.set_member(data.member);
	}

	Result<Response> imports_response(wire::Response& in)
	{
		if (in.has_overframe_profile())
		{
			auto& profile = in.overframe_profile();
			if (bool(profile.account()) == profile.name().empty() || !bounded(profile.name(), 256))
				return fail(Errc::decode, "invalid Overframe identity");
			return Response{in.id(), OverframeProfile{profile.account(), profile.name()}};
		}
		auto& msg = *in.mutable_source_builds();
		auto invalid = []
		{
			return fail(Errc::decode, "invalid source build response");
		};
		if (msg.rows_size() > 100 || unsigned(msg.rows_size()) > msg.total()) return invalid();
		SourceBuilds page;
		page.total = msg.total();
		for (auto& r : msg.rows())
		{
			if (!r.id() || r.definition().empty() || !bounded(r.definition(), 1024) || !bounded(r.title(), 2048) ||
				!bounded(r.author(), 256) || !bounded(r.updated(), 128) || !bounded(r.created(), 128))
				return invalid();
			page.rows.emplace_back(
				r.id(), r.definition(), r.title(), r.author(), r.updated(), r.score(), r.forma(), r.created());
		}
		if (!msg.member().empty() || !msg.fingerprint().empty() || !msg.member_id().empty())
		{
			if (page.rows.size() != 1 || page.total != 1 || msg.member_id().empty() || !bounded(msg.member_id(), 128) ||
				msg.fingerprint().size() != 64 || msg.member().empty() || !bounded(msg.member(), max_frame - 2048))
				return invalid();
			page.member_id = msg.member_id();
			page.fingerprint = msg.fingerprint();
			page.member = std::move(*msg.mutable_member());
		}
		return Response{in.id(), std::move(page)};
	}
} // namespace retinue::service
