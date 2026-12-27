module;
#include <algorithm>
#include <array>
#include <expected>
#include <fcntl.h>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.daemon.warframe.reference;
import :rows_p;
import retinue.compute;
import retinue.loop;
import retinue.operations;
import retinue.daemon.files;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.exports;

namespace retinue::service::reference
{
	namespace
	{
		using Directory = compute::Product<session::Fd>;

		Directory open_directory(compute::Graph& graph, LocalCatalog const& local)
		{
			return graph.blocking(
				[path = local.directory](std::stop_token) -> Result<session::Fd>
				{
					session::Fd fd(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
					if (fd.get() < 0) return fail(Errc::io, "local catalog directory unavailable");
					return fd;
				});
		}

		compute::Product<std::string> contents(
			compute::Graph& graph, Directory dir, std::string_view name, unsigned limit)
		{
			return graph.blocking(
				[file = std::string(name), limit](std::stop_token stop, session::Fd const& root) -> Result<std::string>
				{
					if (stop.stop_requested()) return fail(Errc::cancelled, "local catalog withdrawn");
					auto bytes = read_regular_at(root.get(), file, limit);
					if (bytes.empty()) return fail(Errc::io, "local catalog file unavailable");
					return bytes;
				},
				dir);
		}

	} // namespace

	compute::Product<Codex> local_catalog(compute::Graph& graph, ReadDataset const& op)
	{
		auto& local = *op.local;
		bool items = op.dataset == "items";
		auto selected = selection(local, items);
		if (selected.empty())
			return graph.produce(
				[](compute::Team&) -> Result<Codex> { return fail(Errc::invalid, "unknown export filename"); });

		auto dir = open_directory(graph, local);
		std::vector<compute::Product<Partition>> parts;
		for (auto file : selected)
		{
			auto spec = export_spec(file);
			auto raw = contents(graph, dir, spec.filename, spec.max_bytes);
			parts.push_back(graph.produce([spec, items](compute::Team& team, std::string const& bytes)
				{ return decode_part(team, spec.key, spec.filename, bytes, items, false); }, raw));
		}
		return graph.gather<Partition>(
			parts, [items](compute::Team& team, compute::Reads<Partition> rows) { return merge(team, rows, items); });
	}

	compute::Product<EnemyPin> local_enemies(compute::Graph& graph, LocalCatalog const& local)
	{
		auto raw = contents(graph, open_directory(graph, local), "WFCDEnemy.json", 16u << 20);
		return graph.produce([](compute::Team& team, std::string const& bytes)
			{ return decode_enemies(team, bytes, std::nullopt); }, raw);
	}

	compute::Product<ModPin> local_mods(compute::Graph& graph, LocalCatalog const& local)
	{
		auto spec = export_spec(ExportFile::upgrades);
		auto raw = contents(graph, open_directory(graph, local), spec.filename, spec.max_bytes);
		return graph.produce(decode_upgrades, raw);
	}
} // namespace retinue::service::reference
