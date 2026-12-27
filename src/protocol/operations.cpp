module;
#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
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
		std::string encode(auto const& envelope, std::size_t limit = max_frame)
		{
			auto size = envelope.ByteSizeLong();
			if (!size || size > limit) return {};
			auto prefix = htonl(std::uint32_t(size));
			std::string out(sizeof(prefix) + size, '\0');
			std::memcpy(out.data(), &prefix, sizeof(prefix));
			if (!envelope.SerializeToArray(out.data() + sizeof(prefix), int(size))) return {};
			return out;
		}
		static_assert(int(Fault::incompatible) == wire::INCOMPATIBLE && int(Fault::invalid) == wire::INVALID &&
					  int(Fault::busy) == wire::BUSY && int(Fault::conflict) == wire::CONFLICT &&
					  int(Fault::reused_id) == wire::REUSED_ID && int(Fault::expired) == wire::EXPIRED &&
					  int(Fault::storage) == wire::STORAGE && int(Fault::timeout) == wire::TIMEOUT &&
					  int(Fault::provider) == wire::PROVIDER);
	} // namespace

	static_assert(int(KnowledgeSource::exports) == wire::KNOWLEDGE_EXPORTS &&
				  int(KnowledgeSource::community) == wire::KNOWLEDGE_COMMUNITY &&
				  int(KnowledgeSource::world) == wire::KNOWLEDGE_WORLD &&
				  int(KnowledgeSource::nodes) == wire::KNOWLEDGE_NODES &&
				  int(KnowledgeSource::languages) == wire::KNOWLEDGE_LANGUAGES &&
				  int(KnowledgeSource::star_chart) == wire::KNOWLEDGE_STAR_CHART &&
				  int(KnowledgeSource::trader) == wire::KNOWLEDGE_TRADER &&
				  int(KnowledgeSource::manifest) == wire::KNOWLEDGE_MANIFEST &&
				  int(KnowledgeSource::recipes) == wire::KNOWLEDGE_RECIPES &&
				  int(KnowledgeSource::weapons) == wire::KNOWLEDGE_WEAPONS &&
				  int(KnowledgeSource::warframes) == wire::KNOWLEDGE_WARFRAMES &&
				  int(KnowledgeSource::resources) == wire::KNOWLEDGE_RESOURCES &&
				  int(KnowledgeSource::upgrades) == wire::KNOWLEDGE_UPGRADES &&
				  int(KnowledgeSource::wfcd) == wire::KNOWLEDGE_WFCD);

	bool known(wire::KnowledgeSource source)
	{
		return source != wire::KNOWLEDGE_UNSPECIFIED && wire::KnowledgeSource_IsValid(source);
	}
	void write(wire::Request& out, RefreshKnowledge const& op)
	{
		auto* target = op.export_snapshot ? out.mutable_export_snapshot() : out.mutable_refresh_knowledge();
		target->set_source(wire::KnowledgeSource(op.source));
	}
	void write(wire::Response& out, KnowledgeReceipt const& result)
	{
		auto* msg = out.mutable_knowledge_receipt();
		msg->set_source(wire::KnowledgeSource(result.source));
		if (!result.snapshot.empty()) msg->set_snapshot(result.snapshot);
	}

	void write_cursor(wire::Cursor* dst, Cursor value)
	{
		dst->set_epoch(value.epoch);
		dst->set_revision(value.revision);
	}

	Cursor cursor(wire::Cursor const& src)
	{
		return {src.epoch(), src.revision()};
	}

	bool bounded(std::string const& input, std::size_t limit)
	{
		return input.size() <= limit && !input.contains('\0');
	}

	std::uint32_t payload_size(char const* prefix)
	{
		std::uint32_t size;
		std::memcpy(&size, prefix, sizeof(size));
		return ntohl(size);
	}

	std::string frame(Request const& query)
	{
		wire::Request out;
		out.set_version(protocol_version);
		out.set_id(query.id);
		std::visit([&](auto const& value) { write(out, value); }, query.operation);
		return encode(out,
			out.has_observe_rotation() || out.trade().has_import_code() || out.trade().has_export_tree() ? max_request :
																										   max_frame);
	}

	std::expected<Request, Response> request(std::string_view bytes)
	{
		wire::Request in;
		auto reject = [&](Fault error)
		{
			return std::unexpected(Response{in.id(), std::unexpected(error)});
		};
		if (bytes.size() > max_request || !in.ParseFromArray(bytes.data(), int(bytes.size())) || !in.id())
			return reject(Fault::invalid);
		if (bytes.size() > max_frame && !in.has_observe_rotation() && !in.trade().has_import_code() &&
			!in.trade().has_export_tree())
			return reject(Fault::invalid);
		if (in.version() != protocol_version) return reject(Fault::incompatible);
		switch (in.operation_case())
		{
		case wire::Request::kObserveRotation:
		case wire::Request::kReadRotation: return rotation_request(in);
		case wire::Request::kExportSnapshot:
		{
			auto source = in.export_snapshot().source();
			if (source != wire::KNOWLEDGE_WORLD && source != wire::KNOWLEDGE_TRADER) return reject(Fault::invalid);
			return Request{in.id(), RefreshKnowledge{KnowledgeSource(source), true}};
		}
		case wire::Request::kRefreshKnowledge:
			if (!known(in.refresh_knowledge().source())) return reject(Fault::invalid);
			return Request{in.id(), RefreshKnowledge{KnowledgeSource(in.refresh_knowledge().source())}};
		case wire::Request::kObserveExile:
		case wire::Request::kRestartExile:
		case wire::Request::kSetLiveSearches:
		case wire::Request::kWatchLiveSearches:
		case wire::Request::kWatchExile: return exile_request(in);
		case wire::Request::kTrade: return trade_request(in);
		case wire::Request::kMarket: return account_request(in);
		case wire::Request::kReportHealth:
		case wire::Request::kReadCollectors:
		case wire::Request::kReadService:
		case wire::Request::kSetLifetime:
		case wire::Request::kReadSession:
		case wire::Request::kReadIncidents:
		case wire::Request::kCommand:
		case wire::Request::kWatchCommand:
		case wire::Request::kCommandResult:
		case wire::Request::kAttachDesktop:
		case wire::Request::kAttachGame: return sessions_request(in);
		case wire::Request::kReadNotifications:
		case wire::Request::kWatchNotifications:
		case wire::Request::kSetNotifications:
		case wire::Request::kWatchCalendar:
		case wire::Request::kWatchFissures: return policy_request(in);
		case wire::Request::kReadGear:
		case wire::Request::kReadMastery:
		case wire::Request::kReadUpgrades:
		case wire::Request::kReadUpgradeCards:
		case wire::Request::kWatchArsenal:
		case wire::Request::kWatchPlayer:
		case wire::Request::kWatchFoundry:
		case wire::Request::kObserveStock: return inventory_request(in);
		case wire::Request::kReadParts:
		case wire::Request::kReadAppraisals:
		case wire::Request::kReadKiosk:
		case wire::Request::kReadQuote:
		case wire::Request::kReadMarketItems:
		case wire::Request::kReadRelics: return trading_request(in);
		case wire::Request::kReadBuilds:
		case wire::Request::kEditBuild: return builds_request(in);
		case wire::Request::kOverframeSession:
		case wire::Request::kBrowseBuilds:
		case wire::Request::kPreviewBuild: return imports_request(in);
		case wire::Request::kPlanBuild: return plan_request(in);
		case wire::Request::kReadStats: return stats_request(in);
		case wire::Request::kSnapshotDataset:
		case wire::Request::kLocalDataset:
		case wire::Request::kReadDataset: return datasets_request(in);
		case wire::Request::kArtworkCache:
		case wire::Request::kReportArtwork:
		case wire::Request::kReadImage: return artwork_request(in);
		case wire::Request::OPERATION_NOT_SET: break;
		}
		return reject(Fault::invalid);
	}

	// Protobuf fields concatenate. Write the request ID ahead of an immutable
	// result field so subscribers can share its storage through uv_write.
	std::string response_header(std::uint64_t id, std::size_t tail)
	{
		wire::Response out;
		out.set_id(id);
		auto header = encode(out);
		if (header.empty() || tail > max_player_reply - header.size() + 4) return {};
		auto size = htonl(std::uint32_t(header.size() - 4 + tail));
		std::memcpy(header.data(), &size, sizeof(size));
		return header;
	}

	void write(wire::Response& out, EffectReceipt const& change)
	{
		auto* receipt = out.mutable_effect();
		receipt->set_identity(change.identity);
		receipt->set_state(wire::EffectReceipt::State(change.state));
	}

	namespace
	{
		std::uint32_t reply_limit(wire::Response const& out)
		{
			if (out.has_dataset_page()) return max_player_reply;
			if (out.has_knowledge_receipt() && !out.knowledge_receipt().snapshot().empty()) return max_snapshot_reply;
			return max_reply;
		}

		void result_field(wire::Response& out, Answer const& answer)
		{
			if (!answer) out.set_error(wire::Failure(answer.error()));
			else std::visit([&](auto const& value) { write(out, value); }, *answer);
		}
	} // namespace

	std::string response_body(Answer const& answer)
	{
		wire::Response out;
		result_field(out, answer);
		std::string result;
		auto limit = reply_limit(out);
		if (out.ByteSizeLong() > limit - 16 || !out.SerializeToString(&result)) return {};
		return result;
	}

	std::string frame(Response const& reply)
	{
		wire::Response out;
		out.set_id(reply.id);
		result_field(out, reply.result);
		return encode(out, reply_limit(out));
	}

	Result<Response> response(std::string_view bytes)
	{
		wire::Response in;
		if (bytes.size() > max_player_reply || !in.ParseFromArray(bytes.data(), int(bytes.size())) || !in.id() ||
			bytes.size() > reply_limit(in))
			return fail(Errc::decode, "malformed response envelope");
		switch (in.result_case())
		{
		case wire::Response::kRotation: return rotation_response(in);
		case wire::Response::kKnowledgeReceipt:
		{
			auto& msg = *in.mutable_knowledge_receipt();
			if (!known(msg.source()) || msg.snapshot().size() > max_world_document) break;
			if (!msg.snapshot().empty() && msg.source() != wire::KNOWLEDGE_WORLD &&
				msg.source() != wire::KNOWLEDGE_TRADER)
				break;
			return Response{
				in.id(), KnowledgeReceipt{KnowledgeSource(msg.source()), std::move(*msg.mutable_snapshot())}};
		}
		case wire::Response::kLiveSearches:
		case wire::Response::kExile: return exile_response(in);
		case wire::Response::kTrade: return trade_response(in);
		case wire::Response::kPresence:
		case wire::Response::kMarket: return account_response(in);
		case wire::Response::kEffect:
			if (wire::EffectReceipt::State_IsValid(in.effect().state()) && !in.effect().identity().empty() &&
				bounded(in.effect().identity(), 64))
				return Response{in.id(), EffectReceipt{in.effect().identity(), EffectState(in.effect().state())}};
			break;
		case wire::Response::kGameLease:
		case wire::Response::kReceipt:
		case wire::Response::kCollectorReport:
		case wire::Response::kServiceStatus:
		case wire::Response::kSession:
		case wire::Response::kIncidents:
		case wire::Response::kDispatch:
		case wire::Response::kCommandResult:
		case wire::Response::kDesktopLease: return sessions_response(in);
		case wire::Response::kNotifications:
		case wire::Response::kCalendar:
		case wire::Response::kFissures: return policy_response(in);
		case wire::Response::kMasterySummary:
		case wire::Response::kUpgradeInventory:
		case wire::Response::kUpgradeCards:
		case wire::Response::kArsenal: return arsenal_response(in);
		case wire::Response::kGear: return gear_response(in);
		case wire::Response::kStockReceipt:
		case wire::Response::kFoundry: return inventory_response(in);
		case wire::Response::kParts:
		case wire::Response::kAppraisals:
		case wire::Response::kSale:
		case wire::Response::kMarketItems:
		case wire::Response::kKioskInventory:
		case wire::Response::kRelicSelection: return trading_response(in);
		case wire::Response::kBuilds:
		case wire::Response::kBuildReceipt: return builds_response(in);
		case wire::Response::kOverframeProfile:
		case wire::Response::kSourceBuilds: return imports_response(in);
		case wire::Response::kFormaPlan: return plan_response(in);
		case wire::Response::kBuildStats: return stats_response(in);
		case wire::Response::kDatasetPage: return datasets_response(in);
		case wire::Response::kArtworkUsage:
		case wire::Response::kImage: return artwork_response(in);
		case wire::Response::kError:
			if (in.error() != wire::UNSPECIFIED && wire::Failure_IsValid(in.error()))
				return Response{in.id(), std::unexpected(Fault(in.error()))};
			break;
		case wire::Response::RESULT_NOT_SET: break;
		}
		return fail(Errc::decode, "malformed service response");
	}

	std::string_view describe(Fault error)
	{
		switch (error)
		{
		case Fault::incompatible: return "incompatible protocol version";
		case Fault::invalid: return "invalid request";
		case Fault::busy: return "service busy";
		case Fault::conflict: return "revision changed";
		case Fault::reused_id: return "mutation ID reused for another edit";
		case Fault::expired: return "request expired or outside its recovery window";
		case Fault::storage: return "storage failure";
		case Fault::timeout: return "subscription timed out";
		case Fault::provider: return "provider unavailable";
		}
		return "unknown service error";
	}
} // namespace retinue::service
