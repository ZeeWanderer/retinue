module;
#include <cstdint>
#include <memory>
#include <uv.h>

export module retinue.daemon.warframe.collection;
import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.warframe.projections;
import retinue.daemon.warframe.catalog;

export namespace retinue::service
{
	class Collection
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Collection();
		~Collection();
		void start(
			uv_loop_t&, Jobs&, Reads&, Projections const&, ItemSource&, RecipeSource&, std::uint64_t, PublishPage);
		void catalog_changed();
		void changed();
		void watch(std::uint64_t, Cursor);
		std::shared_ptr<Arsenal const> snapshot(Cursor) const;
		void read(std::uint64_t, ReadDataset);
		void read(std::uint64_t, ReadUpgrades);
		void read(std::uint64_t, ReadUpgradeCards);
		void cancel(std::uint64_t);
		void expire();
		void stop();
	};
} // namespace retinue::service
