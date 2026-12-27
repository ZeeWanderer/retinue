module;
#include <expected>
#include <string_view>
#include <utility>
#include <variant>
#include <google/protobuf/json/json.h>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		// Parse only the declared input message, never a caller-selected envelope.
		// The wire reader is the single validator for both local and remote inputs.
		template <class T>
		Result<T> parse(std::string_view bytes, wire::Request& request, auto* input, auto decode)
		{
			if (bytes.empty() || bytes.size() > max_frame ||
				!google::protobuf::json::JsonStringToMessage(bytes, input).ok())
				return fail(Errc::invalid, "invalid JSON or unsupported build fields");
			auto checked = decode(request);
			if (!checked) return fail(Errc::invalid, "invalid build definition");
			return std::get<T>(std::move(checked->operation));
		}
	} // namespace

	Result<PlanBuild> loadout_document(std::string_view bytes)
	{
		wire::Request request;
		return parse<PlanBuild>(bytes, request, request.mutable_plan_build()->mutable_loadout(), plan_request);
	}

	Result<ReadStats> stats_document(std::string_view bytes)
	{
		wire::Request request;
		return parse<ReadStats>(bytes, request, request.mutable_read_stats(), stats_request);
	}
} // namespace retinue::service
