module;
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <span>
#include <stop_token>
#include <vector>
#include <memory>
#include <string>
#include <utility>
#include <uv.h>

module retinue.daemon.warframe.reference;
import :rows_p;
import retinue.compute;
import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.http;
import retinue.daemon.reads;
import retinue.daemon.query;
import retinue.daemon.products;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.catalog;

namespace retinue::service
{
	namespace
	{
		compute::Product<ModPin> upgrades(compute::Graph& graph, PublicExports& exports)
		{
			auto file = exports.document(graph, ExportFile::upgrades, graph.input(true));
			auto checked = graph.produce(
				[](compute::Team& team, ExportDocument const& doc) -> Result<ModPin>
				{
					if (doc.response.status != 200) return fail(Errc::io, "upgrades unavailable");
					return decode_upgrades(team, doc.response.body());
				},
				file);
			return graph.blocking(
				[](std::stop_token stop, ExportDocument const& doc, ModPin const& mods)
				{
					if (!stop.stop_requested()) doc.persist();
					return mods;
				},
				file, checked);
		}
	} // namespace

	Answer reference::page(
		compute::Team& team, ReadDataset const& op, std::uint64_t epoch, ModIndex const& index, ModIndex const* details)
	{
		using query::Cell;
		auto revision = index.revision;
		if (details) revision = content_revision(std::to_string(revision) + "/" + std::to_string(details->revision));
		query::Scan scan(op, {epoch, revision});
		scan.alias("polarity", "AP_ATTACK", "v");
		scan.alias("polarity", "AP_DEFENSE", "d");
		scan.alias("polarity", "AP_TACTIC", "-");
		scan.alias("polarity", "AP_POWER", "=");
		scan.alias("polarity", "AP_WARD", "y");
		scan.alias("polarity", "AP_UMBRA", "u");
		scan.alias("polarity", "AP_PRECEPT", "p");
		return query::read(team, op, scan, index.source_order,
			[details](auto entry)
			{
				auto& row = *entry;
				auto& mod = row.second;
				// Only enrich the same canonical ID. Zero drain and rank are present values.
				auto* extra = &mod;
				if (details)
					if (auto it = details->entries.find(row.first); it != details->entries.end()) extra = &it->second;
				auto field = [&](auto key) -> auto const&
				{
					return (mod.*key).empty() ? extra->*key : mod.*key;
				};
				using Mod = ModIndex::Mod;
				auto base = mod.base ? mod.base : extra->base;
				auto limit = mod.limit ? mod.limit : extra->limit;
				auto& effects = field(&Mod::effects);
				return std::array<Cell, 12>{row.first, field(&Mod::name), field(&Mod::type), field(&Mod::polarity),
					field(&Mod::rarity), field(&Mod::compatibility), base ? Cell(std::int64_t(*base)) : Cell(),
					limit ? Cell(std::uint64_t(*limit)) : Cell(), field(&Mod::image), field(&Mod::description),
					query::Texts{effects}, effects.empty() ? Cell() : Cell(effects.back())};
			});
	}

	struct ReferenceData::State
	{
		Reads& reads;
		ItemSource& items;
		PublicExports& exports;
		std::uint64_t epoch;
		ProductSource<reference::Codex> codex, item_rows;
		ProductSource<ModPin> official_mods;
		ProductSource<reference::EnemyPin> enemies;

		State(
			uv_loop_t& loop, Jobs& jobs, Reads& r, ItemSource& items, PublicExports& exports, std::uint64_t generation)
			: reads(r), items(items), exports(exports), epoch(generation),
			  codex(loop, jobs, 3600000, [&exports](auto& graph) { return reference::catalog(graph, exports, false); }),
			  item_rows(
				  loop, jobs, 3600000, [&exports](auto& graph) { return reference::catalog(graph, exports, true); }),
			  official_mods(loop, jobs, 3600000, [&exports](auto& graph) { return upgrades(graph, exports); }),
			  enemies(loop, jobs, 86400000,
				  [&items](compute::Graph& graph) { return graph.produce(reference::decode, items.enemies(graph)); })
		{
		}

		template <class Pin>
		void read(std::uint64_t id, ReadDataset op, compute::Graph graph, compute::Product<Pin> input)
		{
			auto result = graph.produce([op = std::move(op), epoch = epoch](compute::Team& team, Pin const& rows)
				{ return reference::page(team, op, epoch, *rows); }, input);
			reads.submit(id, std::move(graph), result);
		}
	};

	ReferenceData::ReferenceData() = default;
	ReferenceData::~ReferenceData() = default;
	void ReferenceData::start(
		uv_loop_t& loop, Jobs& jobs, Reads& reads, ItemSource& items, PublicExports& exports, std::uint64_t epoch)
	{
		state_ = std::make_unique<State>(loop, jobs, reads, items, exports, epoch);
	}
	void ReferenceData::read(std::uint64_t id, ReadDataset op)
	{
		compute::Graph graph;
		auto submit = [&](auto source)
		{
			state_->read(id, std::move(op), std::move(graph), source);
		};
		if (op.dataset == "enemies" || op.dataset == "drops")
			return submit(op.local ? reference::local_enemies(graph, *op.local) : state_->enemies.acquire(graph));
		if (op.dataset == "mods")
		{
			if (op.local) return submit(reference::local_mods(graph, *op.local));
			auto result = graph.produce(
				[op = std::move(op), epoch = state_->epoch](
					compute::Team& team, ModPin const& official, ModPin const& community) -> Answer
				{
					if (official) return reference::page(team, op, epoch, *official, community.get());
					if (community) return reference::page(team, op, epoch, *community);
					return std::unexpected(Fault::provider);
				},
				state_->official_mods.optional(graph), state_->items.mod_names(graph));
			return state_->reads.submit(id, std::move(graph), result);
		}
		if (op.local && !op.local->directory.empty()) return submit(reference::local_catalog(graph, op));
		if (op.local && !op.local->files.empty())
			return submit(reference::catalog(graph, state_->exports, true, &*op.local));
		submit(op.dataset == "items" ? state_->item_rows.acquire(graph) : state_->codex.acquire(graph));
	}
	void ReferenceData::invalidate(KnowledgeSource source)
	{
		if (source == KnowledgeSource::exports)
		{
			state_->codex.invalidate();
			state_->item_rows.invalidate();
			state_->official_mods.invalidate();
		}
		if (source == KnowledgeSource::community) state_->enemies.invalidate();
	}
	void ReferenceData::retire()
	{
		state_->codex.retire();
		state_->item_rows.retire();
		state_->official_mods.retire();
		state_->enemies.retire();
	}
	void ReferenceData::stop()
	{
		if (!state_) return;
		state_->codex.stop();
		state_->item_rows.stop();
		state_->official_mods.stop();
		state_->enemies.stop();
	}
} // namespace retinue::service
