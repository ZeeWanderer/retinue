module;
#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <uv.h>

export module retinue.daemon.warframe.exports;
import retinue.compute;
import retinue.protocol.warframe.knowledge;
import retinue.daemon.http;
import retinue.daemon.jobs;
import retinue.daemon.warframe.catalog;

export namespace retinue::service
{
	enum class ExportFile
	{
		recipes,
		weapons,
		frames,
		resources,
		gear,
		keys,
		relics,
		customs,
		flavour,
		regions,
		sentinels,
		drones,
		manifest,
		upgrades,
		sorties,
		fusion,
		count
	};
	struct ExportIndex
	{
		std::array<std::string, unsigned(ExportFile::count)> files;
		bool offline{};
		std::string const& operator[](unsigned i) const
		{
			return files[i];
		}
		bool operator==(ExportIndex const&) const = default;
	};
	struct ExportSpec
	{
		std::string_view filename, key;
		unsigned max_bytes;
	};
	ExportSpec export_spec(ExportFile);
	struct ExportDocument
	{
		std::string_view key;
		std::string name, path, origin;
		HttpResponse response;
		bool persist() const;
	};
	class PublicExports
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		PublicExports();
		~PublicExports();
		void start(uv_loop_t&, Jobs&, Http&, bool managed, std::string directory);
		using Prepare = std::function<compute::Product<bool>(compute::Graph&, compute::Product<ExportIndex>)>;
		compute::Product<ExportIndex> check(compute::Graph&, KnowledgeSource, Prepare, std::function<void()>);
		compute::Product<ExportDocument> refresh_recipes(compute::Graph&, std::string const& name);
		compute::Product<ExportDocument> document(compute::Graph&, ExportFile, compute::Product<bool> needed);
		compute::Product<HttpResponse> read(compute::Graph&, ExportFile, compute::Product<bool> needed);
		compute::Product<AssetNamesPin> cached_names(compute::Graph&);
		std::vector<compute::Product<ExportDocument>> documents(compute::Graph&, std::span<ExportFile const>);
		std::vector<compute::Product<ExportDocument>> documents(
			compute::Graph&, compute::Product<ExportIndex>, KnowledgeSource);
		void retire();
		void stop();
	};
} // namespace retinue::service
