module;
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <utility>

export module retinue.cli.snapshots;
import retinue.files;
import retinue.tools.search;

namespace retinue::cli
{
	using namespace service;
	using namespace std::chrono_literals;
	namespace fs = std::filesystem;

	export Result<tools::SnapshotFiles> snapshots(std::string const& world, std::string const& trader, unsigned ttl)
	{
		if (ttl && (ttl < 60 || (world.empty() && trader.empty())))
			return fail(Errc::invalid, "--file-ttl requires a snapshot file and at least 60 seconds");
		tools::SnapshotFiles result;
		auto resolve = [ttl](std::string const& value, std::optional<WorldFile>& out)
		{
			if (value.empty()) return true;
			std::error_code ec;
			auto file = fs::absolute(value, ec);
			if (ec || !file.has_filename() || file.filename() == "." || file.filename() == "..") return false;
			auto path = fs::weakly_canonical(file.parent_path(), ec) / file.filename();
			if (ec || path.native().size() > 4095) return false;
			struct stat st{};
			if (::lstat(path.c_str(), &st) ? errno != ENOENT : !S_ISREG(st.st_mode)) return false;
			out = WorldFile{path.string(), ttl};
			return true;
		};
		if (!resolve(world, result.world) || !resolve(trader, result.trader))
			return fail(Errc::invalid, "expected a regular snapshot file");
		std::error_code ec;
		if (result.world && result.trader &&
			(result.world->path == result.trader->path || fs::equivalent(result.world->path, result.trader->path, ec)))
			return fail(Errc::invalid, "world and trader files must be different");
		return result;
	}

	export Result<KnowledgeReceipt> refresh_source(
		std::string const& socket, KnowledgeSource source, tools::SnapshotFiles const& files)
	{
		auto* destination = source == KnowledgeSource::world && files.world   ? &*files.world :
		                    source == KnowledgeSource::trader && files.trader ? &*files.trader :
		                                                                        nullptr;
		auto receipt = tools::read<KnowledgeReceipt>(
			socket, RefreshKnowledge{source, destination != nullptr}, tools::Clock::now() + 35s);
		if (receipt && destination)
		{
			std::error_code ec;
			fs::create_directories(fs::path(destination->path).parent_path(), ec);
			struct stat st{};
			if (ec || (::lstat(destination->path.c_str(), &st) ? errno != ENOENT : !S_ISREG(st.st_mode)) ||
				!retinue::files::publish(destination->path, receipt->snapshot))
				return fail(Errc::io, "cannot save snapshot");
			receipt->snapshot.clear();
		}
		return receipt;
	}

	// A watch may have several predicates on one provider. Retry per feed, not
	// per predicate or poll. Only the daemon decides if old bytes are usable.
	export class SnapshotRefresh
	{
		tools::Deadline next_world_{}, next_trader_{};

	public:
		void due(std::string const& socket, tools::SnapshotFiles const& files)
		{
			auto check = [&](KnowledgeSource source, auto const& file, tools::Deadline& next)
			{
				if (!file || !file->ttl_seconds || tools::Clock::now() < next) return;
				std::error_code ec;
				auto modified = fs::last_write_time(file->path, ec);
				auto now = fs::file_time_type::clock::now();
				if (!ec && modified <= now && now - modified < std::chrono::seconds(file->ttl_seconds)) return;
				auto receipt = refresh_source(socket, source, files);
				if (!receipt)
				{
					next = tools::Clock::now() + 60s;
					auto message = receipt.error().operation;
					std::fprintf(
						stderr, "%s: %.*s\n", tools::source(source).name.data(), int(message.size()), message.data());
				}
			};
			check(KnowledgeSource::world, files.world, next_world_);
			check(KnowledgeSource::trader, files.trader, next_trader_);
		}
	};
} // namespace retinue::cli
