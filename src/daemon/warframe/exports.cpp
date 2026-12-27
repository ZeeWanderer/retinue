module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <stop_token>
#include <vector>
#include <string>
#include <string_view>
#include <utility>
#include <uv.h>
#include <lzma.h>

module retinue.daemon.warframe.exports;
import retinue.compute;
import retinue.daemon.http;
import retinue.daemon.jobs;
import retinue.daemon.products;
import retinue.daemon.files;
import retinue.daemon.warframe.catalog;

namespace retinue::service
{
	namespace
	{
		constexpr auto names = std::to_array<std::string_view>({"ExportRecipes_en.json!", "ExportWeapons_en.json!",
			"ExportWarframes_en.json!", "ExportResources_en.json!", "ExportGear_en.json!", "ExportKeys_en.json!",
			"ExportRelicArcane_en.json!", "ExportCustoms_en.json!", "ExportFlavour_en.json!", "ExportRegions_en.json!",
			"ExportSentinels_en.json!", "ExportDrones_en.json!", "ExportManifest.json!", "ExportUpgrades_en.json!",
			"ExportSortieRewards_en.json!", "ExportFusionBundles_en.json!"});
		static_assert(names.size() == unsigned(ExportFile::count));
		constexpr unsigned limit(unsigned i)
		{
			if (i == unsigned(ExportFile::recipes)) return 16u << 20;
			return i == unsigned(ExportFile::upgrades) || i == unsigned(ExportFile::manifest) ? 32u << 20 : 8u << 20;
		}
		using Index = ExportIndex;

		bool complete(Index const& index)
		{
			return std::all_of(index.files.begin(), index.files.begin() + unsigned(ExportFile::manifest),
				[](auto& entry) { return !entry.empty(); });
		}

		bool valid_name(std::string_view name, std::string_view prefix)
		{
			return name.starts_with(prefix) && name.size() > prefix.size() && name.size() <= 128 &&
			       name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-+",
					   prefix.size()) == name.npos;
		}

		Index decode(HttpResponse const& response)
		{
			if (response.status != 200) return {};
			lzma_stream stream = LZMA_STREAM_INIT;
			if (lzma_alone_decoder(&stream, 32u << 20) != LZMA_OK) return {};
			std::string buffer(64 * 1024, '\0');
			stream.next_in = reinterpret_cast<std::uint8_t const*>(response.body().data());
			stream.avail_in = response.body().size();
			stream.next_out = reinterpret_cast<std::uint8_t*>(buffer.data());
			stream.avail_out = buffer.size();
			auto status = lzma_code(&stream, LZMA_FINISH);
			auto size = stream.total_out;
			lzma_end(&stream);
			if (status != LZMA_STREAM_END) return {};
			Index index;
			std::string_view rest(buffer.data(), size);
			while (!rest.empty())
			{
				auto line = rest.substr(0, rest.find_first_of("\r\n"));
				for (std::size_t i = 0; i < names.size(); ++i)
				{
					if (!line.starts_with(names[i])) continue;
					if (!index.files[i].empty() || !valid_name(line, names[i])) return {};
					index.files[i] = line;
				}
				rest.remove_prefix(std::min(rest.size(), line.size() + 1));
			}
			return index;
		}

		Index saved_index(std::string const& path)
		{
			HttpResponse prior;
			prior.status = 200;
			prior.bytes = std::make_shared<std::string const>(read_regular(path, 256u << 10));
			auto index = decode(prior);
			index.offline = true;
			return index;
		}

		bool restore(ExportDocument& doc, unsigned i, bool offline, std::string const& index_path)
		{
			auto data = read_regular(doc.path, limit(i) + 192);
			std::string_view row = data;
			auto line = [&]() -> std::string_view
			{
				auto pos = row.find('\n');
				if (pos == row.npos) return {};
				auto value = row.substr(0, pos);
				row.remove_prefix(pos + 1);
				return value;
			};
			auto first = line();
			bool legacy = !doc.name.empty() && first == doc.name;
			if (legacy)
			{
				// Older records only covered the payload. Don't attribute them to a
				// provider without a matching entry in that provider's saved index.
				if (!offline && saved_index(index_path)[i] != doc.name) return false;
				auto digest = line();
				if (digest != std::to_string(content_revision(row))) return false;
			}
			else
			{
				if (first.size() != 20 || first != std::format("{:020}", content_revision(row)) || line() != doc.origin)
					return false;
				auto name = line();
				if (!valid_name(name, names[i]) || (!offline && name != doc.name)) return false;
				doc.name = name;
			}
			if (row.empty() || row.size() > limit(i)) return false;
			data.erase(0, data.size() - row.size());
			// A live, validated legacy hit can be upgraded by the consumer's persist().
			if (!legacy || offline) doc.path.clear();
			doc.response.status = 200;
			doc.response.bytes = std::make_shared<std::string const>(std::move(data));
			return true;
		}
	} // namespace

	ExportSpec export_spec(ExportFile file)
	{
		auto i = unsigned(file);
		if (i >= names.size()) return {};
		auto name = names[i];
		name.remove_suffix(1); // '!' separates the local filename from the remote revision.
		auto key = file == ExportFile::manifest ? std::string_view("Manifest") : name.substr(0, name.find('_'));
		return {name, key, limit(i)};
	}

	struct PublicExports::State
	{
		Jobs& jobs;
		Http& http;
		std::string base, directory, origin, index_path;
		ProductSource<Index> index;
		Index observed;
		ProductSource<AssetNamesPin> local_names;
		std::map<std::string, std::vector<Http::Callback>> downloads;

		State(uv_loop_t& loop, Jobs& j, Http& h, bool managed, std::string path)
			: jobs(j), http(h), directory(std::move(path)),
			  index(
				  loop, j, 60000, [this](auto& graph) { return load(graph); },
				  [this](auto& graph) { return history(graph); }),
			  local_names(loop, j, 60000, [this](auto& graph) { return cached_names(graph); })
		{
			if (managed) base = "https://content.warframe.com/PublicExport/";
			if (auto* test = std::getenv("RETINUE_WARFRAME_FEED")) base = std::string(test) + "/PublicExport/";
			origin = std::to_string(content_revision(base));
			index_path = directory + "/index-" + origin;
		}

		void fetch(std::string path, unsigned limit, auto done)
		{
			// Items and Codex can request the same versioned file concurrently.
			auto& readers = downloads[path];
			readers.emplace_back(std::move(done));
			if (readers.size() > 1) return;
			auto finish = [this, path](HttpResponse response)
			{
				auto batch = downloads.extract(path);
				for (auto& reader : batch.mapped()) reader(response);
			};
			if (!http.read({Provider::wf_exports, base + path, limit}, finish)) finish({});
		}

		compute::Product<Index> history(compute::Graph& graph)
		{
			return graph.blocking([path = index_path](std::stop_token) { return saved_index(path); });
		}

		compute::Product<Index> load(compute::Graph& graph, Prepare prepare = {})
		{
			auto raw = jobs.reactor<HttpResponse>(graph,
				[this](auto done)
				{
					if (base.empty()) return done(HttpResponse{});
					fetch("index_en.txt.lzma", 256u << 10, std::move(done));
				});
			auto release = graph.blocking(
				[path = index_path, strict = bool(prepare)](std::stop_token, HttpResponse const& bytes) -> Result<Index>
				{
					if (!strict && bytes.status != 200) return saved_index(path);
					auto entries = decode(bytes);
					if (strict && !complete(entries)) return fail(Errc::decode, "incomplete export index");
					return entries;
				},
				raw);
			if (!prepare)
				return jobs.reactor<Index>(
					graph,
					[this](auto done, Index const& next)
					{
						if (complete(next))
						{
							observed = next;
							local_names.invalidate();
						}
						done(next);
					},
					release);
			// Publish an offline index only after the selected files passed validation.
			auto files = prepare(graph, release);
			return graph.blocking(
				[path = index_path](
					std::stop_token stop, Index const& entries, HttpResponse const& bytes, bool) -> Result<Index>
				{
					if (stop.stop_requested() || !replace_cache(path, bytes.body()))
						return fail(Errc::io, "cannot save export index");
					return entries;
				},
				release, raw, files);
		}

		auto cached(compute::Graph& graph, compute::Product<Index> index, unsigned i)
		{
			auto key = export_spec(ExportFile(i)).key;
			return graph.blocking(
				[i, key, path = directory + "/" + std::string(key), origin = origin, index_path = index_path](
					std::stop_token, Index const& manifest) -> Result<ExportDocument>
				{
					if (!manifest.offline && manifest[i].empty()) return ExportDocument{};
					ExportDocument doc{key, manifest[i], path, origin, {}};
					// Only a live index can authorize a download, never a name recovered from disk.
					if (!restore(doc, i, manifest.offline, index_path) && manifest.offline) return ExportDocument{};
					return doc;
				},
				index);
		}

		compute::Product<AssetNamesPin> cached_names(compute::Graph& graph)
		{
			auto release = complete(observed) ? graph.input(observed) : history(graph);
			std::vector<compute::Product<ExportDocument>> parts;
			for (unsigned i = 1; i < unsigned(ExportFile::manifest); ++i) parts.push_back(cached(graph, release, i));
			parts.push_back(cached(graph, release, unsigned(ExportFile::upgrades)));
			return graph.gather<ExportDocument>(parts,
				[](compute::Team& team, compute::Reads<ExportDocument> files) -> AssetNamesPin
				{
					auto names = std::make_shared<AssetNames>();
					for (std::size_t i = 0; i < files.size(); ++i)
						if (files[i].response.bytes) names->include(team, files[i].response.body(), files[i].key);
					names->seal();
					return names;
				});
		}

		void download(ExportDocument doc, unsigned i, auto done)
		{
			if (doc.name.empty() || doc.response.bytes) return done(std::move(doc));
			auto url = "Manifest/" + doc.name;
			fetch(std::move(url), limit(i),
				[doc = std::move(doc), done = std::move(done)](HttpResponse value) mutable
				{
					doc.response = std::move(value);
					done(std::move(doc));
				});
		}

		auto document(compute::Graph& graph, compute::Product<Index> index, unsigned i)
		{
			return jobs.reactor<ExportDocument>(
				graph, [this, i](auto done, ExportDocument doc) { download(std::move(doc), i, std::move(done)); },
				cached(graph, index, i));
		}
	};

	PublicExports::PublicExports() = default;
	PublicExports::~PublicExports() = default;
	void PublicExports::start(uv_loop_t& loop, Jobs& jobs, Http& http, bool managed, std::string path)
	{
		state_ = std::make_unique<State>(loop, jobs, http, managed, std::move(path));
	}

	compute::Product<ExportIndex> PublicExports::check(
		compute::Graph& graph, KnowledgeSource scope, Prepare prepare, std::function<void()> changed)
	{
		return state_->index.revalidate(
			graph, [this, prepare = std::move(prepare)](auto& g) { return state_->load(g, prepare); },
			[this, scope, changed = std::move(changed)](Index const& next, Index const* prior)
			{
				// A partial refresh can populate a new partition under the same manifest.
				state_->observed = next;
				state_->local_names.invalidate();
				if (!prior || *prior != next || scope == KnowledgeSource::recipes ||
					scope == KnowledgeSource::exports || scope == KnowledgeSource::upgrades)
					changed();
			},
			unsigned(scope));
	}

	compute::Product<ExportDocument> PublicExports::refresh_recipes(compute::Graph& graph, std::string const& name)
	{
		return state_->jobs.reactor<ExportDocument>(graph,
			[this, name](auto done)
			{
				auto spec = export_spec(ExportFile::recipes);
				ExportDocument doc{spec.key, name, state_->directory + "/" + std::string(spec.key), state_->origin, {}};
				state_->download(std::move(doc), unsigned(ExportFile::recipes), std::move(done));
			});
	}

	compute::Product<ExportDocument> PublicExports::document(
		compute::Graph& graph, ExportFile file, compute::Product<bool> needed)
	{
		return state_->document(graph, state_->index.acquire_if(graph, needed), unsigned(file));
	}

	compute::Product<HttpResponse> PublicExports::read(
		compute::Graph& graph, ExportFile file, compute::Product<bool> needed)
	{
		return graph.produce(
			[](compute::Team&, ExportDocument const& doc) { return doc.response; }, document(graph, file, needed));
	}

	compute::Product<AssetNamesPin> PublicExports::cached_names(compute::Graph& graph)
	{
		return state_->local_names.optional(graph);
	}

	bool ExportDocument::persist() const
	{
		if (path.empty()) return true;
		// Consumers persist only after validation. Bind this file to its origin and revision
		// without publishing the rest of a release that may never have been requested.
		auto record = std::format("{:020}\n{}\n{}\n{}", 0, origin, name, response.body());
		std::format_to(record.begin(), "{:020}", content_revision(std::string_view(record).substr(21)));
		return replace_cache(path, record);
	}

	std::vector<compute::Product<ExportDocument>> PublicExports::documents(
		compute::Graph& graph, std::span<ExportFile const> selection)
	{
		auto index = state_->index.acquire(graph);
		std::vector<compute::Product<ExportDocument>> parts;
		for (auto file : selection) parts.push_back(state_->document(graph, index, unsigned(file)));
		return parts;
	}

	std::vector<compute::Product<ExportDocument>> PublicExports::documents(
		compute::Graph& graph, compute::Product<ExportIndex> index, KnowledgeSource source)
	{
		std::vector<compute::Product<ExportDocument>> parts;
		auto add = [&](ExportFile file)
		{
			parts.push_back(state_->document(graph, index, unsigned(file)));
		};
		switch (source)
		{
		case KnowledgeSource::exports:
			for (unsigned i = 1; i < names.size(); ++i) add(ExportFile(i));
			break;
		case KnowledgeSource::manifest: add(ExportFile::manifest); break;
		case KnowledgeSource::weapons: add(ExportFile::weapons); break;
		case KnowledgeSource::warframes: add(ExportFile::frames); break;
		case KnowledgeSource::resources: add(ExportFile::resources); break;
		case KnowledgeSource::upgrades: add(ExportFile::upgrades); break;
		default: break;
		}
		return parts;
	}
	void PublicExports::retire()
	{
		state_->local_names.retire();
		state_->index.retire();
	}
	void PublicExports::stop()
	{
		if (!state_) return;
		state_->local_names.stop();
		state_->index.stop();
	}
} // namespace retinue::service
