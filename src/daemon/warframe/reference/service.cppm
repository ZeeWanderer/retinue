module;
#include <cstdint>
#include <memory>
#include <string>
#include <uv.h>

export module retinue.daemon.warframe.reference;
import retinue.operations;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.exports;

export namespace retinue::service
{
	compute::Product<bool> cache_exports(
		compute::Graph&, PublicExports&, compute::Product<ExportIndex>, KnowledgeSource);

	class ReferenceData
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		ReferenceData();
		~ReferenceData();
		void start(uv_loop_t&, Jobs&, Reads&, ItemSource&, PublicExports&, std::uint64_t epoch);
		void read(std::uint64_t, ReadDataset);
		void invalidate(KnowledgeSource);
		void retire();
		void stop();
	};
} // namespace retinue::service
