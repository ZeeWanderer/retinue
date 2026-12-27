module;
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <variant>

module retinue.daemon.warframe.planner.service;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.gear;
import retinue.daemon.warframe.projections;

namespace retinue::service
{
	namespace
	{
		enum class Match
		{
			current,
			unknown,
			obsolete
		};

		// A missing pin is not an empty inventory. Only contrary evidence
		// retires a plan. Reading or committing one requires positive proof.
		Match match(PlanEvidence const& proof, std::shared_ptr<Stock::Instances const> const& stock,
			std::optional<CatalogIdentity> catalog)
		{
			if (stock && !proof.instance.empty())
			{
				auto it = stock->rows.find(proof.instance);
				if (it == stock->rows.end())
				{
					if (proof.copy) return Match::obsolete;
				}
				else if (proof.copy != gear_identity(it->second)) return Match::obsolete;
			}
			auto partition = [](std::uint64_t required, std::uint64_t observed)
			{
				if (!required || required == observed) return Match::current;
				return observed ? Match::obsolete : Match::unknown;
			};
			auto gear = partition(proof.equipment, catalog ? catalog->equipment : 0);
			auto mods = partition(proof.mods, catalog ? catalog->mods : 0);
			if (gear == Match::obsolete || mods == Match::obsolete) return Match::obsolete;
			if ((proof.copy && !stock) || gear == Match::unknown || mods == Match::unknown) return Match::unknown;
			return Match::current;
		}
	} // namespace

	void Planner::inputs_changed()
	{
		auto stock = gear_.instances();
		auto catalog = items_.identity();
		if (pending_ && match(*pending_, stock, catalog) != Match::current) valid_.request_stop();
		if ((!stock || observed_.lock() == stock) && catalog_ == catalog) return;
		observed_ = stock;
		catalog_ = catalog;

		auto changed = std::make_shared<bool>();
		writes_.accept(
			[stock = std::move(stock), catalog, changed](Store& db)
			{
				return db.retire_plans([&](PlanEvidence const& saved)
					{ return match(saved, stock, catalog) == Match::obsolete; }, *changed);
			},
			[this, changed](Answer result)
			{
				if (!result)
				{
					observed_.reset();
					catalog_.reset();
				}
				if (*changed) changed_();
			});
	}

	void Planner::discard(ReadPlan key)
	{
		auto changed = std::make_shared<bool>();
		writes_.accept([key = std::move(key), changed](Store& db) { return db.discard_plan(key, *changed); },
			[this, changed](Answer)
			{
				if (*changed) changed_();
			});
	}

	void Planner::restore(Ticket id, ReadPlan key)
	{
		struct Lookup
		{
			PlanEvidence proof;
			std::optional<CatalogIdentity> catalog;
			bool retired{};
		};
		auto lookup = std::make_shared<Lookup>();
		lookup->catalog = items_.identity();
		// No acquisition graph: a miss must not start a download or run the solver.
		writes_.accept(
			[lookup, key, directory = directory_](Store& db)
			{
				auto result = db.read_plan(key, lookup->proof);
				// Retire damaged data in this ordered operation. A later queued
				// delete could catch the first save after a miss for a future stamp.
				if (!result && result.error() == Fault::invalid)
				{
					auto removed = db.discard_plan(key, lookup->retired);
					if (!removed) return removed;
					return Answer(std::unexpected(Fault::expired));
				}
				if (result && !lookup->catalog && (lookup->proof.equipment || lookup->proof.mods))
					lookup->catalog = ItemSource::cached_identity(directory);
				return result;
			},
			[this, id, key, lookup](Answer result)
			{
				if (lookup->retired) changed_();
				if (result)
				{
					auto catalog = items_.identity();
					auto validity = match(lookup->proof, gear_.instances(), catalog ? catalog : lookup->catalog);
					if (validity == Match::obsolete) discard(key);
					if (validity != Match::current) result = std::unexpected(Fault::expired);
				}
				publish_(id, std::move(result));
			});
	}

	void Planner::commit(Ticket id, FormaPlan plan, PlanEvidence evidence)
	{
		if (valid_.stop_requested() || match(evidence, gear_.instances(), items_.identity()) != Match::current)
			return finish(id, std::unexpected(Fault::conflict));

		pending_ = evidence;
		auto changed = std::make_shared<bool>();
		writes_.accept(
			[plan = std::move(plan), evidence, valid = valid_.get_token(), changed](Store& db) mutable -> Answer
			{
				// An incomplete attempt is diagnostic, not a replacement for a usable result.
				if (plan.status == FormaPlan::Status::incomplete)
				{
					auto check = db.current(*plan.saved);
					if (!check) return check;
					return std::move(plan);
				}
				return db.save_plan(std::move(plan), std::move(evidence), valid, *changed);
			},
			[this, id, evidence, changed](Answer result)
			{
				if (*changed) changed_();
				if (id != active_) return;
				if (result && (valid_.stop_requested() ||
								  match(evidence, gear_.instances(), items_.identity()) != Match::current))
					return finish(id, std::unexpected(Fault::conflict));
				finish(id, std::move(result));
			});
	}
} // namespace retinue::service
