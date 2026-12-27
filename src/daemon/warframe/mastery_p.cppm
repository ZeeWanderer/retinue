module;
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <uv.h>
#include <yyjson.h>

export module retinue.daemon.warframe.mastery_p;
import retinue.compute;
import retinue.operations;
import retinue.player.archive;
import retinue.daemon.files;
import retinue.daemon.http;
import retinue.daemon.jobs;
import retinue.daemon.products;
import retinue.daemon.warframe.projections;
import retinue.daemon.warframe.world_data_p;

namespace retinue::service::mastery
{
	using namespace world_data;
	constexpr std::size_t limit = 4u << 20;
	constexpr std::uint64_t day = 86400000;

	struct Regions
	{
		std::map<std::string, unsigned, std::less<>> nodes;
		std::set<std::string, std::less<>> junctions;
		std::uint64_t version{};
	};
	using Pin = std::shared_ptr<Regions const>;

	Pin regions(std::string_view bytes)
	{
		Json doc(yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
		auto* root = yyjson_doc_get_root(doc.get());
		if (!yyjson_is_obj(root) || yyjson_obj_size(root) > 32768) return {};
		auto out = std::make_shared<Regions>();
		auto it = yyjson_obj_iter_with(root);
		while (auto* key = yyjson_obj_iter_next(&it))
		{
			auto tag = text(key);
			auto* row = yyjson_obj_iter_get_val(key);
			if (tag.empty() || !yyjson_is_obj(row)) return {};
			if (tag.ends_with("Junction"))
			{
				if (tag.contains("To") && !out->junctions.emplace(tag).second) return {};
				continue;
			}
			auto* value = yyjson_obj_get(row, "masteryExp");
			if (!value) continue;
			if (!yyjson_is_uint(value) || yyjson_get_uint(value) > 1000000) return {};
			if (unsigned xp = yyjson_get_uint(value); xp && !out->nodes.emplace(tag, xp).second) return {};
		}
		if (out->nodes.empty() || out->junctions.empty()) return {};
		out->version = content_revision(bytes);
		return out;
	}

	struct Cached
	{
		Pin pin;
		bool fresh;
	};

	compute::Product<Pin> acquire(compute::Graph& graph, Jobs& jobs, Http& http, std::string path, bool strict = false)
	{
		auto cached = graph.blocking(
			[path, strict](std::stop_token)
			{
				if (strict) return Cached{};
				struct stat info{};
				auto pin = regions(read_regular(path, limit, &info));
				auto age = std::time(nullptr) - info.st_mtime;
				return Cached{pin, pin && age >= 0 && age < 86400};
			});
		auto request = jobs.reactor<HttpResponse>(
			graph,
			[&http](auto done, Cached const& old)
			{
				if (old.fresh) return done(HttpResponse{});
				std::string url =
					"https://raw.githubusercontent.com/calamity-inc/warframe-public-export-plus/senpai/ExportRegions.json";
				if (auto* mirror = std::getenv("RETINUE_WARFRAME_FEED"))
					url = std::string(mirror) + "/ExportRegions.json";
				http.read({Provider::wf_community, std::move(url), limit},
					[done = std::move(done)](HttpResponse reply) mutable { done(std::move(reply)); });
			},
			cached);
		auto decoded = graph.produce([](compute::Team&, HttpResponse const& reply)
			{ return reply.status == 200 ? regions(reply.body()) : Pin{}; }, request);
		return graph.blocking(
			[path, strict](
				std::stop_token stop, Cached const& old, Pin const& pin, HttpResponse const& reply) -> Result<Pin>
			{
				if (pin)
				{
					if (!stop.stop_requested() && !replace_cache(path, reply.body()) && strict)
						return fail(Errc::io, "cannot save Star Chart");
					return pin;
				}
				if (old.pin) return old.pin;
				return fail(Errc::decode, "no Star Chart metadata");
			},
			cached, decoded, request);
	}

	// A Steel Path clear implies its normal clear. Combine duplicate evidence
	// before counting: run count is not the number of unlocked nodes.
	std::optional<std::uint64_t> missions(MasterySummary& out, yyjson_val* rows, Pin const& definition)
	{
		if (!yyjson_is_arr(rows)) return {};
		std::map<std::string_view, bool> cleared;
		auto it = yyjson_arr_iter_with(rows);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			auto tag = field(row, "Tag");
			auto* count = yyjson_obj_get(row, "Completes");
			auto* tier = yyjson_obj_get(row, "Tier");
			if (tag.empty() || (count && !yyjson_is_uint(count)) || (tier && !yyjson_is_uint(tier))) return {};
			auto n = yyjson_get_uint(count);
			if (!n) continue;
			bool junction = tag.ends_with("Junction");
			if (junction && !tag.contains("To")) continue;
			if (definition && !(junction ? definition->junctions.contains(tag) : definition->nodes.contains(tag)))
				continue;
			cleared[tag] |= yyjson_get_uint(tier) > 0 || (junction && n == 2);
		}
		auto& chart = out.chart.emplace();
		std::uint64_t xp{};
		for (auto [tag, steel] : cleared)
		{
			if (tag.ends_with("Junction"))
			{
				++chart.junctions;
				chart.steel_junctions += steel;
				xp += 1000 * (1 + steel);
			}
			else
			{
				++chart.normal;
				chart.steel += steel;
				if (definition) xp += definition->nodes.find(tag)->second * (1 + steel);
			}
		}
		if (!definition) return {};
		chart.nodes_total = definition->nodes.size();
		chart.junctions_total = definition->junctions.size();
		chart.version = definition->version;
		return xp;
	}

	template <std::size_t N>
	std::optional<unsigned> skills(yyjson_val* record, char const* const (&names)[N])
	{
		if (!yyjson_is_obj(record)) return {};
		unsigned sum{};
		for (auto key : names)
		{
			auto* entry = yyjson_obj_get(record, key);
			if (!entry) continue;
			if (!yyjson_is_uint(entry) || yyjson_get_uint(entry) > 10) return {};
			sum += yyjson_get_uint(entry);
		}
		return sum;
	}

	std::uint64_t equipment_xp(Arsenal const& page, Stock const& stock)
	{
		std::uint64_t result{};
		std::set<std::string_view> known;
		for (auto& item : page.items)
		{
			known.insert(item.id);
			result += item.rank * item.mastery_per_rank;
		}
		// Retired or unlisted equipment still contributes to the account rank.
		for (auto& [id, item] : *stock.equipment)
		{
			if (!item.xp || known.contains(id)) continue;
			auto heavy = id.contains("/Powersuits/") || id.contains("/Sentinel/") ||
			             id == "/Lotus/Types/Game/CrewShip/RailJack/DefaultHarness";
			auto points = heavy ? 200u : 100u;
			result += points * std::min(30u, unsigned(std::sqrt(double(item.xp) / (points * 5))));
		}
		return result;
	}

	std::uint64_t threshold(std::uint64_t rank)
	{
		return rank <= 30 ? 2500 * rank * rank : 2250000 + 147500 * (rank - 30);
	}

	Answer summarize(Arsenal const& page, Stock const& stock, Pin const& definition)
	{
		MasterySummary out{page.cursor};
		if (!stock.http) return out;
		auto doc = parse(player::archive::unpack(*stock.http));
		auto* raw = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "raw");
		if (!yyjson_is_obj(raw)) return std::unexpected(Fault::invalid);
		auto star = missions(out, yyjson_obj_get(raw, "Missions"), definition);
		auto* levels = yyjson_obj_get(raw, "PlayerSkills");
		static constexpr char const* ship[]{
			"LPS_TACTICAL", "LPS_PILOTING", "LPS_GUNNERY", "LPS_ENGINEERING", "LPS_COMMAND"};
		static constexpr char const* drifter[]{
			"LPS_DRIFT_COMBAT", "LPS_DRIFT_OPPORTUNITY", "LPS_DRIFT_RIDING", "LPS_DRIFT_ENDURANCE"};
		out.railjack = skills(levels, ship);
		out.duviri = skills(levels, drifter);
		if (star && out.railjack && out.duviri && stock.equipment && page.profile && page.profile->level &&
			yyjson_is_arr(yyjson_obj_get(raw, "XPInfo")))
		{
			auto total = equipment_xp(page, stock) + *star + (*out.railjack + *out.duviri) * 1500;
			auto rank = *page.profile->level;
			auto start = threshold(rank);
			if (total >= start) out.rank.emplace(total - start, threshold(rank + 1) - start);
		}
		return out;
	}

	export class Progress
	{
		Jobs& jobs_;
		Http& http_;
		std::string path_;
		ProductSource<Pin> regions_;

	public:
		Progress(uv_loop_t& loop, Jobs& jobs, Http& http, std::string path)
			: jobs_(jobs), http_(http), path_(std::move(path)),
			  regions_(loop, jobs, day, [this](compute::Graph& graph) { return acquire(graph, jobs_, http_, path_); })
		{
		}

		auto refresh(compute::Graph& graph)
		{
			auto pin = regions_.revalidate(
				graph, [this](auto& g) { return acquire(g, jobs_, http_, path_, true); },
				[](Pin const&, Pin const*) {});
			return graph.produce([](compute::Team&, Pin const&) { return true; }, pin);
		}

		auto query(compute::Graph& graph, std::shared_ptr<Arsenal const> page, std::shared_ptr<Stock const> stock)
		{
			auto source = stock->http ? regions_.optional(graph) : graph.input(Pin{});
			return graph.produce([page = std::move(page), stock = std::move(stock)](compute::Team&, Pin const& pin)
				{ return summarize(*page, *stock, pin); }, source);
		}
		void expire()
		{
			regions_.retire();
		}
		void stop()
		{
			regions_.stop();
		}
	};
} // namespace retinue::service::mastery
