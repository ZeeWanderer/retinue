module;
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

export module retinue.daemon.warframe.planner.service;
import retinue.compute;
import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.storage.writes;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.gear;
import retinue.daemon.storage.store;
import retinue.daemon.warframe.projections;

export namespace retinue::service
{
	class Planner
	{
		using Ticket = std::uint64_t;
		Jobs& jobs_;
		Writes& writes_;
		Publish publish_;
		ItemSource& items_;
		Gear const& gear_;
		std::string directory_;
		std::function<void()> changed_;
		std::weak_ptr<Stock::Instances const> observed_;
		std::optional<CatalogIdentity> catalog_;
		std::optional<PlanEvidence> pending_;
		std::stop_source valid_{std::nostopstate};
		Ticket active_{};
		std::optional<compute::Submission> job_;

		void submit(Ticket, compute::Graph, compute::Product<Answer>, std::shared_ptr<PlanEvidence> = {});
		void commit(Ticket, FormaPlan, PlanEvidence);
		void restore(Ticket, ReadPlan);
		void discard(ReadPlan);
		void finish(Ticket, Answer);

	public:
		Planner(Jobs&, Writes&, Publish, ItemSource&, Gear const&, std::string directory, std::function<void()>);
		void inputs_changed();
		void read(Ticket, PlanBuild);
		void cancel(Ticket);
		void stop();
	};
} // namespace retinue::service

namespace retinue::service::forma
{
	struct Snapshot
	{
		struct Missing
		{
			std::size_t member, mod;
			std::string id;
			std::optional<unsigned> rank;
			bool drain;
		};
		FormaLoadout input;
		std::vector<Missing> missing;
		std::string error, target;
	};
	std::string instance_id(Builds::Group const&);
	Snapshot decode(Builds::Group const&, std::string const& target);
	Answer solve(compute::Team&, FormaLoadout const&);
	Answer authored(compute::Team&, FormaLoadout&, ModPin const&);
	FormaPlan saved(compute::Team&, Snapshot const&, ModPin const&);
} // namespace retinue::service::forma
