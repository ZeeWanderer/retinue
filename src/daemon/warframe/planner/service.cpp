module;
#include <algorithm>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.daemon.warframe.planner.service;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.storage.writes;
import retinue.daemon.warframe.catalog;
import retinue.daemon.storage.store;
import retinue.daemon.warframe.gear;
import retinue.daemon.warframe.projections;

namespace retinue::service
{
	Planner::Planner(Jobs& jobs, Writes& writes, Publish send, ItemSource& items, Gear const& gear,
		std::string directory, std::function<void()> changed)
		: jobs_(jobs), writes_(writes), publish_(std::move(send)), items_(items), gear_(gear),
		  directory_(std::move(directory)), changed_(std::move(changed))
	{
	}

	void Planner::finish(Ticket id, Answer value)
	{
		if (id != active_) return;
		active_ = 0;
		pending_.reset();
		publish_(id, std::move(value));
	}

	void Planner::submit(
		Ticket id, compute::Graph graph, compute::Product<Answer> out, std::shared_ptr<PlanEvidence> evidence)
	{
		auto job = jobs_.submit(std::move(graph), out,
			[this, id, evidence = std::move(evidence)](Result<Answer> result)
			{
				job_.reset();
				if (id != active_) return;
				if (!result) return finish(id, std::unexpected(Fault::provider));
				if (!evidence || !*result) return finish(id, std::move(*result));
				commit(id, std::get<FormaPlan>(std::move(**result)), std::move(*evidence));
			});
		if (!job) return finish(id, std::unexpected(Fault::busy));
		job_ = std::move(*job);
	}

	void Planner::read(Ticket id, PlanBuild request)
	{
		if (auto* key = std::get_if<ReadPlan>(&request.input)) return restore(id, std::move(*key));
		if (active_ || job_) return publish_(id, std::unexpected(Fault::busy));
		active_ = id;
		if (auto* input = std::get_if<FormaLoadout>(&request.input))
		{
			compute::Graph graph;
			bool named = std::ranges::any_of(input->members,
				[](auto& member) { return std::ranges::any_of(member.mods, [](auto& m) { return !m.name.empty(); }); });
			auto plan = graph.produce([loadout = std::move(*input)](compute::Team& team, ModPin const& mods) mutable
				{ return forma::authored(team, loadout, mods); },
				named ? items_.mod_names(graph) : graph.input(ModPin{}));
			return submit(id, std::move(graph), plan);
		}

		auto key = std::get<BuildReceipt>(std::move(request.input));
		auto evidence = std::make_shared<PlanEvidence>();
		writes_.accept(
			[key, evidence](Store& db) -> Answer
			{
				auto result = db.groups({key.id, {}});
				if (!result) return result;
				auto& rows = std::get<Builds>(*result).groups;
				if (rows.size() != 1 || rows.front().revision != key.revision) return std::unexpected(Fault::conflict);
				evidence->instance = forma::instance_id(rows.front());
				return result;
			},
			[this, id, key, evidence](Answer result)
			{
				if (id != active_) return;
				if (!result) return finish(id, std::move(result));
				auto& group = std::get<Builds>(*result).groups.front();
				std::shared_ptr<GearInstance const> owned;
				if (auto inventory = gear_.instances(); inventory && !evidence->instance.empty())
				{
					auto it = inventory->rows.find(evidence->instance);
					if (it != inventory->rows.end())
					{
						if (it->second.item != group.definition) return finish(id, std::unexpected(Fault::conflict));
						owned = {inventory, &it->second};
						evidence->copy = gear_identity(*owned);
					}
				}
				valid_ = std::stop_source{};
				pending_ = *evidence;
				compute::Graph graph;
				auto equipment = owned ? items_.equipment(graph) : graph.input(ItemPin{});
				auto source = graph.produce(
					[group = std::move(group), owned = std::move(owned)](
						compute::Team&, ItemPin const& catalog) -> Result<forma::Snapshot>
					{
						if (!owned) return forma::decode(group, {});
						auto target = gear_baseline(*owned, catalog);
						if (!target) return std::unexpected(target.error());
						auto snapshot = forma::decode(group, *target);
						snapshot.target = std::move(*target);
						return snapshot;
					},
					equipment);
				auto incomplete = graph.produce([](compute::Team&, forma::Snapshot const& s)
					{ return s.error.empty() && !s.missing.empty(); }, source);
				auto plan = graph.produce(
					[key, evidence](compute::Team& team, forma::Snapshot const& input, ModPin const& mods,
						ItemPin const& catalog) -> Answer
					{
						if (catalog && mods && catalog->version != mods->version)
							return std::unexpected(Fault::conflict);
						if (catalog) evidence->equipment = catalog->revision;
						if (mods) evidence->mods = mods->integrity;
						auto result = forma::saved(team, input, mods);
						result.saved = key;
						result.basis = catalog ? FormaPlan::Basis::owned : FormaPlan::Basis::snapshot;
						result.target = input.target;
						return result;
					},
					source, items_.mods_if(graph, incomplete), equipment);
				submit(id, std::move(graph), plan, evidence);
			});
	}

	void Planner::cancel(Ticket id)
	{
		if (id != active_) return;
		active_ = 0;
		pending_.reset();
		valid_.request_stop();
		if (job_) job_->stop.request_stop();
	}
	void Planner::stop()
	{
		cancel(active_);
	}
} // namespace retinue::service
