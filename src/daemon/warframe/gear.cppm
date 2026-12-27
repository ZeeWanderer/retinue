module;
#include <cstdint>
#include <memory>
#include <string>

export module retinue.daemon.warframe.gear;
import retinue.operations;
import retinue.document;
import retinue.daemon.reads;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.projections;

export namespace retinue::service
{
	void resolve_slots(GearDetail&, Definition const*);
	std::uint64_t gear_identity(GearInstance const&);
	Result<std::string> gear_baseline(GearInstance const&, ItemPin const&);
	void write_topology(json::Object, GearDetail const&, bool observed);
	class Gear
	{
		Reads& reads_;
		Projections const& player_;
		ItemSource& items_;
		Publish const& send_;

	public:
		std::shared_ptr<Stock::Instances const> instances() const;
		Gear(Reads& reads, Projections const& player, ItemSource& items, Publish const& send)
			: reads_(reads), player_(player), items_(items), send_(send)
		{
		}
		void read(std::uint64_t, ReadDataset);
		void read(std::uint64_t, ReadGear);
	};
} // namespace retinue::service
