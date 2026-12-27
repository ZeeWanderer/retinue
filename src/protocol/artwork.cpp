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
	void write(wire::Request& out, ArtworkCache const& request)
	{
		auto* msg = out.mutable_artwork_cache();
		if (request.game)
		{
			msg->set_game(wire::Game(*request.game));
			msg->set_action(request.action == ArtworkCache::Action::clear ? wire::ArtworkCache::CLEAR_GAME :
																			wire::ArtworkCache::MEASURE_GAME);
		}
		else msg->set_action(wire::ArtworkCache::Action(request.action));
		msg->set_epoch(request.epoch);
	}

	void write(wire::Response& out, ArtworkUsage const& usage)
	{
		auto* msg = out.mutable_artwork_usage();
		msg->set_epoch(usage.epoch);
		msg->set_files(usage.files);
		msg->set_bytes(usage.bytes);
		if (usage.cleared_bytes) msg->set_cleared_bytes(*usage.cleared_bytes);
		if (usage.game) msg->set_game(wire::Game(*usage.game));
		msg->set_directory(usage.directory);
		msg->set_images(usage.images);
	}

	void write(wire::Request& out, ReadImage const& image)
	{
		auto* msg = out.mutable_read_image();
		msg->set_source(wire::ReadImage::Source(image.source));
		msg->set_name(image.name);
		msg->set_refresh(image.refresh);
	}

	void write(wire::Request& out, ReportArtwork const& report)
	{
		auto* msg = out.mutable_report_artwork();
		for (auto& row : report.results)
		{
			auto* result = msg->add_results();
			result->set_source(wire::ReadImage::Source(row.source));
			result->set_name(row.name);
			result->set_decoded(row.decoded);
		}
	}

	std::expected<Request, Response> artwork_request(wire::Request& in)
	{
		auto reject = [&](Fault error)
		{
			return std::unexpected(Response{in.id(), std::unexpected(error)});
		};
		if (in.has_report_artwork())
		{
			auto& batch = in.report_artwork().results();
			if (batch.empty() || unsigned(batch.size()) > ReportArtwork::limit) return reject(Fault::invalid);
			ReportArtwork out;
			std::set<std::pair<ImageSource, std::string_view>> seen;
			for (auto& row : batch)
			{
				auto source = ImageSource(row.source());
				if (!row.has_decoded() || row.source() < wire::ReadImage::WF_MARKET ||
					row.source() > wire::ReadImage::WF_LEVEL || row.name().empty() || !bounded(row.name(), 2048) ||
					!seen.emplace(source, row.name()).second)
					return reject(Fault::invalid);
				out.results.emplace_back(source, row.name(), row.decoded());
			}
			return Request{in.id(), std::move(out)};
		}
		if (in.has_artwork_cache())
		{
			auto& msg = in.artwork_cache();
			using Wire = wire::ArtworkCache;
			bool scoped = msg.action() == Wire::CLEAR_GAME || msg.action() == Wire::MEASURE_GAME;
			bool clear = msg.action() == Wire::CLEAR || msg.action() == Wire::CLEAR_GAME;
			if ((!scoped && !clear && msg.action() != Wire::MEASURE) || (clear && !msg.epoch()) ||
				(scoped ? msg.game() != wire::WARFRAME && msg.game() != wire::POE2 :
						  msg.game() != wire::GAME_UNSPECIFIED))
				return reject(Fault::invalid);
			ArtworkCache request{clear ? ArtworkCache::Action::clear : ArtworkCache::Action::measure, msg.epoch()};
			if (scoped) request.game = Game(msg.game());
			return Request{in.id(), request};
		}
		if (in.has_read_image())
		{
			auto& msg = in.read_image();
			if (!wire::ReadImage::Source_IsValid(msg.source()) || msg.source() == wire::ReadImage::UNKNOWN ||
				msg.name().empty() || !bounded(msg.name(), 2048))
				return reject(Fault::invalid);
			return Request{in.id(), ReadImage{ImageSource(msg.source()), msg.name(), msg.refresh()}};
		}
		return reject(Fault::invalid);
	}

	void write(wire::Response& out, ImageObject const& image)
	{
		auto* msg = out.mutable_image();
		msg->set_digest(image.digest);
		msg->set_path(image.path);
		msg->set_size(image.size);
		msg->set_stale(image.stale);
	}

	Result<Response> artwork_response(wire::Response& in)
	{
		if (in.has_artwork_usage())
		{
			auto& msg = in.artwork_usage();
			if (!msg.epoch() ||
				(msg.game() != wire::GAME_UNSPECIFIED && msg.game() != wire::WARFRAME && msg.game() != wire::POE2) ||
				!bounded(msg.directory(), 4095))
				return fail(Errc::decode, "invalid artwork cache receipt");
			ArtworkUsage usage{msg.epoch(), msg.files(), msg.bytes(), {}};
			if (msg.has_cleared_bytes()) usage.cleared_bytes = msg.cleared_bytes();
			if (msg.game() != wire::GAME_UNSPECIFIED) usage.game = Game(msg.game());
			usage.directory = msg.directory();
			usage.images = msg.images();
			return Response{in.id(), usage};
		}
		if (in.has_image())
		{
			auto& image = in.image();
			if (!image.path().starts_with('/') || !bounded(image.path(), 4095) || image.digest().size() != 64 ||
				!image.size() || image.size() > (8u << 20))
				return fail(Errc::decode, "invalid image descriptor");
			return Response{in.id(), ImageObject{image.path(), image.digest(), image.size(), image.stale()}};
		}
		return fail(Errc::decode, "invalid artwork response");
	}
} // namespace retinue::service
