module;
#include <cstdint>
#include <ctime>
#include <expected>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <sys/stat.h>
#include <uv.h>

module retinue.daemon.warframe.projections;
import retinue.compute;
import retinue.daemon.reads;
import retinue.daemon.products;
import retinue.daemon.files;
import retinue.daemon.jobs;
import retinue.daemon.http;
import retinue.daemon.warframe.exports;

namespace retinue::service
{
	namespace
	{
		constexpr auto limit = 16u << 20;
		struct Local
		{
			Payload bytes;
			bool fresh{};
		};

		Local read_cache(std::string const& path)
		{
			struct stat st{};
			auto bytes = read_regular(path, limit);
			bool fresh = (!bytes.empty() && !::stat(path.c_str(), &st) && std::time(nullptr) - st.st_mtime < 86400);
			return {std::make_shared<std::string const>(std::move(bytes)), fresh};
		}

	} // namespace

	struct RecipeSource::State
	{
		Jobs& jobs;
		PublicExports& exports;
		std::string path;
		ProductSource<Catalog> products;

		State(uv_loop_t& loop, Jobs& jobs, PublicExports& source, std::string cache)
			: jobs(jobs), exports(source), path(std::move(cache)),
			  products(
				  loop, jobs, 86400000, [this](auto& graph) { return load(graph); },
				  [this](auto& graph) { return recover(graph); })
		{
		}

		compute::Product<Local> cached(compute::Graph& graph)
		{
			return graph.blocking([path = path](std::stop_token) { return read_cache(path); });
		}

		compute::Product<Catalog> recover(compute::Graph& graph)
		{
			return graph.produce([](compute::Team& team, Local const& local)
				{ return parse_catalog(*local.bytes, team); }, cached(graph));
		}

		compute::Product<Catalog> load(compute::Graph& graph)
		{
			auto cache = cached(graph);
			auto prior = graph.produce([](compute::Team& team, Local const& local)
				{ return parse_catalog(*local.bytes, team).value_or(Catalog{}); }, cache);
			auto needed = graph.produce([](compute::Team&, Local const& local, Catalog const& valid)
				{ return !local.fresh || !valid; }, cache, prior);
			return validate(graph, prior, exports.document(graph, ExportFile::recipes, needed));
		}

		compute::Product<Catalog> validate(compute::Graph& graph, compute::Product<Catalog> prior,
			compute::Product<ExportDocument> download, bool strict = false)
		{
			struct Checked
			{
				Catalog catalog;
				bool replace;
			};
			auto checked = graph.produce(
				[](compute::Team& team, Catalog const& local, ExportDocument const& file) -> Result<Checked>
				{
					auto& data = file.response;
					if (data.status == 200)
					{
						auto value = parse_catalog(data.body(), team);
						if (value) return Checked{*value, true};
					}
					if (!local) return fail(Errc::decode, "recipe catalog unavailable");
					return Checked{local, false};
				},
				prior, download);
			auto output = graph.blocking(
				[path = path, strict](
					std::stop_token, Checked const& data, ExportDocument const& file) -> Result<Catalog>
				{
					if (data.replace)
					{
						// Foundry can recover the plain snapshot without an index. A joined
						// item catalog also needs proof of the exact manifest entry.
						if (!file.persist() && strict) return fail(Errc::io, "cannot save recipe export");
						if (!replace_cache(path, file.response.body()) && strict)
							return fail(Errc::io, "cannot save recipes");
					}
					return data.catalog;
				},
				checked, download);
			return output;
		}
	};

	RecipeSource::RecipeSource() = default;
	RecipeSource::~RecipeSource() = default;
	void RecipeSource::start(uv_loop_t& loop, Jobs& jobs, PublicExports& source, std::string path)
	{
		state_ = std::make_unique<State>(loop, jobs, source, std::move(path));
	}
	compute::Product<Catalog> RecipeSource::acquire(compute::Graph& graph)
	{
		return state_->products.acquire(graph);
	}
	compute::Product<Catalog> RecipeSource::revalidate(
		compute::Graph& graph, compute::Product<ExportIndex> index, std::function<void()> recipes)
	{
		return state_->jobs.reactor<Catalog>(
			graph,
			[this, recipes = std::move(recipes)](auto done, ExportIndex const& release)
			{
				state_->products.revalidate(
					std::move(done), [this, name = release[unsigned(ExportFile::recipes)]](auto& g)
					{ return state_->validate(g, g.input(Catalog{}), state_->exports.refresh_recipes(g, name), true); },
					[recipes](Catalog const& next, Catalog const* prior)
					{
						if (!prior || (*prior)->revision != next->revision) recipes();
					});
			},
			index);
	}
	void RecipeSource::expire()
	{
		state_->products.retire();
	}
	void RecipeSource::stop()
	{
		if (!state_) return;
		state_->products.stop();
	}
} // namespace retinue::service
