module;
#include <algorithm>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>

module retinue.daemon.warframe.stats.service;
import retinue.operations;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.storage.writes;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.projections;
import retinue.daemon.http;
import retinue.daemon.products;
import retinue.daemon.storage.store;

namespace retinue::service
{
	namespace
	{
		using Keys = std::vector<BuildReceipt>;
		Answer snapshot(Store& db, Keys const& keys)
		{
			Builds rows;
			for (auto& key : keys)
			{
				auto data = db.groups({key.id, {}});
				if (!data) return data;
				auto& src = std::get<Builds>(*data).groups;
				if (src.size() != 1 || src.front().revision != key.revision) return std::unexpected(Fault::conflict);
				rows.groups.push_back(std::move(src.front()));
			}
			return rows;
		}
	} // namespace

	struct Statistics::State
	{
		Jobs& jobs;
		Reads& reads;
		Writes& writes;
		Projections const& player;
		PublicExports& source;
		ProductSource<stats::Pin> frames, weapons;

		State(uv_loop_t& loop, Jobs& j, Reads& r, Writes& w, Projections const& g, PublicExports& p)
			: jobs(j), reads(r), writes(w), player(g), source(p),
			  frames(loop, j, 3600000, [this](auto& graph) { return load(graph, true); }),
			  weapons(loop, j, 3600000, [this](auto& graph) { return load(graph, false); })
		{
		}

		compute::Product<stats::Pin> load(compute::Graph& graph, bool frame)
		{
			auto file = frame ? ExportFile::frames : ExportFile::weapons;
			auto raw = source.read(graph, file, graph.input(true));
			return graph.produce([frame](compute::Team& team, HttpResponse const& data)
				{ return stats::decode(team, data, frame); }, raw);
		}

		compute::Product<Answer> evaluate(compute::Graph& graph, ReadStats op, stats::Inventory const& stock, Keys keys)
		{
			auto saved = keys.empty() ? graph.input(Answer{Builds{}}) :
			                            jobs.reactor<Answer>(graph,
											[this, keys](auto done)
											{
												writes.accept([keys](Store& db) { return snapshot(db, keys); },
													[done = std::move(done)](Answer a) mutable { done(std::move(a)); });
											});
			// Names require the export index. Pinned references and owned IDs/paths do not.
			bool lookup_frames = false, lookup_weapons = false;
			for (auto& choice : op.selections)
			{
				auto* item = std::get_if<ReadStats::Item>(&choice.source);
				if (!item) continue;
				if (!item->unmodded && (!stock || !stock->instances || item->selector.starts_with('/') ||
										   stock->instances->rows.contains(item->selector)))
					continue;
				auto role = choice.role;
				if (auto* p = stats::profile(item->selector))
					role = p->family == stats::Family::frame ? stats::Role::frame : stats::Role::primary;
				lookup_frames |= role == stats::Role::frame || role == stats::Role::automatic;
				lookup_weapons |= role != stats::Role::frame;
			}
			auto suits = lookup_frames ? frames.acquire(graph) : graph.input(stats::Pin{});
			auto guns = lookup_weapons ? weapons.acquire(graph) : graph.input(stats::Pin{});
			auto input =
				graph.produce([op = std::move(op), stock](compute::Team&, Answer const& groups, stats::Pin const& suits,
								  stats::Pin const& guns) { return stats::resolve(op, stock, groups, suits, guns); },
					saved, suits, guns);
			// Reuse the same generation for name resolution and calculation.
			auto needed = [&](bool frame)
			{
				return graph.produce(
					[frame](compute::Team&, stats::Inputs const& data)
					{
						return data && (data->target == stats::Role::frame) == frame &&
						       stats::profile(data->result.target) != nullptr;
					},
					input);
			};
			if (!lookup_frames) suits = frames.acquire_if(graph, needed(true));
			if (!lookup_weapons) guns = weapons.acquire_if(graph, needed(false));
			auto results = graph.produce(
				[](compute::Team&, stats::Inputs const& data, stats::Pin const& suits, stats::Pin const& guns)
				{ return stats::calculate(data, data && data->target == stats::Role::frame ? suits : guns); }, input,
				suits, guns);
			if (keys.empty()) return results;
			return jobs.reactor<Answer>(
				graph,
				[this, keys = std::move(keys)](auto done, Answer& answer)
				{
					if (!answer) return done(std::move(answer));
					writes.accept(
						[keys](Store& db)
						{
							for (auto& key : keys)
								if (auto check = db.current(key); !check) return check;
							return Answer{Receipt{}};
						},
						[done = std::move(done), answer = std::move(answer)](Answer check) mutable
						{ done(check ? std::move(answer) : std::move(check)); });
				},
				results);
		}
	};

	Statistics::Statistics() = default;
	Statistics::~Statistics() = default;
	void Statistics::start(uv_loop_t& loop, Jobs& j, Reads& r, Writes& w, Projections const& g, PublicExports& p)
	{
		state_ = std::make_unique<State>(loop, j, r, w, g, p);
	}
	void Statistics::invalidate()
	{
		state_->frames.invalidate();
		state_->weapons.invalidate();
	}
	void Statistics::tick()
	{
		state_->frames.retire();
		state_->weapons.retire();
	}
	void Statistics::stop()
	{
		if (state_)
		{
			state_->frames.stop();
			state_->weapons.stop();
		}
	}

	void Statistics::read(std::uint64_t id, ReadStats op)
	{
		auto& s = *state_;
		Keys keys;
		bool observed = op.uses_inventory();
		for (auto& item : op.selections)
		{
			if (auto* saved = std::get_if<ReadStats::Member>(&item.source)) keys.push_back(saved->group);
		}
		auto stock = observed ? s.player.inventory() : nullptr;
		compute::Graph graph;
		auto result = s.evaluate(graph, std::move(op), stock, std::move(keys));
		s.reads.submit(id, std::move(graph), result,
			[&s, stock, observed]
			{
				if (!observed) return true;
				auto now = s.player.inventory();
				return now == stock ||
				       (stock && now && stock->instances == now->instances && stock->native == now->native);
			});
	}
} // namespace retinue::service
