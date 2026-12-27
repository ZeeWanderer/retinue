module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>
#include <openssl/evp.h>
#include <uv.h>
#include <yyjson.h>

module retinue.daemon.warframe.catalog;
import retinue.compute;
import retinue.daemon.products;
import retinue.daemon.files;
import retinue.daemon.jobs;
import retinue.daemon.http;

namespace retinue::service
{
	namespace
	{
		using Json = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
		Json json(std::string_view bytes)
		{
			return {yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free};
		}
		std::string_view text(yyjson_val* row, char const* key)
		{
			auto* value = yyjson_obj_get(row, key);
			if (!yyjson_is_str(value) || yyjson_get_len(value) > 1024) return {};
			auto str = std::string_view(yyjson_get_str(value), yyjson_get_len(value));
			return str.contains('\0') ? std::string_view{} : str;
		}
		std::string description(yyjson_val* row)
		{
			auto* raw = yyjson_obj_get(row, "description");
			if (!yyjson_is_arr(raw)) return std::string(text(row, "description"));
			std::string result;
			auto lines = yyjson_arr_iter_with(raw);
			while (auto* line = yyjson_arr_iter_next(&lines))
			{
				if (!yyjson_is_str(line) || result.size() + yyjson_get_len(line) > 4096) return {};
				if (!result.empty()) result += ' ';
				result.append(yyjson_get_str(line), yyjson_get_len(line));
			}
			return result.contains('\0') ? std::string{} : result;
		}

		std::string card_effects(yyjson_val* level)
		{
			std::string result;
			auto add = [&](std::string_view line)
			{
				auto start = line.find_first_not_of(" \r\t");
				if (start == line.npos) return;
				line = line.substr(start, line.find_last_not_of(" \r\t") - start + 1);
				// Some arcanes repeat the last line as a separate stat.
				if (result.ends_with(line) &&
					(result.size() == line.size() || result[result.size() - line.size() - 1] == '\n'))
					return;
				if (!result.empty()) result += '\n';
				result += line;
			};
			auto stats = yyjson_arr_iter_with(yyjson_obj_get(level, "stats"));
			while (auto* stat = yyjson_arr_iter_next(&stats))
			{
				if (!yyjson_is_str(stat) || yyjson_get_len(stat) > 4096) return {};
				std::string_view raw(yyjson_get_str(stat), yyjson_get_len(stat));
				if (raw.contains('\0')) return {};
				std::string line;
				while (!raw.empty())
				{
					if (raw.front() == '\n' || raw.starts_with("\\n") || raw.starts_with("<LINE_SEPARATOR>"))
					{
						add(line);
						line.clear();
						raw.remove_prefix(raw.front() == '<' ? 16 : raw.front() == '\n' ? 1 : 2);
						continue;
					}
					if (raw.front() == '<')
					{
						auto end = raw.find('>');
						if (end != raw.npos)
						{
							auto tag = raw.substr(1, end - 1);
							if (tag == "LOWER_IS_BETTER" || tag.ends_with("_COLOR"))
							{
								raw.remove_prefix(end + 1);
								continue;
							}
							if (tag.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") == tag.npos)
							{
								if (tag.ends_with("_CLEAN")) tag.remove_suffix(6);
								for (char c : tag) line += c == '_' ? ' ' : c;
								raw.remove_prefix(end + 1);
								continue;
							}
						}
					}
					line += raw.front();
					raw.remove_prefix(1);
				}
				add(line);
				if (result.size() > 4096) return {};
			}
			return result;
		}
		using Pin = std::shared_ptr<std::string const>;
		struct Entry
		{
			std::size_t size{};
			std::string integrity;
			bool operator==(Entry const&) const = default;
			bool verified(std::string_view bytes) const
			{
				if (!size || size != bytes.size()) return false;
				std::array<unsigned char, 32> digest{};
				std::array<unsigned char, 45> encoded{};
				if (!EVP_Digest(bytes.data(), bytes.size(), digest.data(), nullptr, EVP_sha256(), nullptr))
					return false;
				auto count = EVP_EncodeBlock(encoded.data(), digest.data(), digest.size());
				return count == 44 && integrity == std::string_view(reinterpret_cast<char*>(encoded.data()), 44);
			}
		};
		struct Manifest
		{
			std::string version;
			std::map<std::string, Entry, std::less<>> files;
			bool operator==(Manifest const&) const = default;
		};
		using Index = std::shared_ptr<Manifest const>;
		bool version_ok(std::string_view version)
		{
			return !version.empty() && version.size() <= 80 && !version.contains("..") &&
			       version.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-+") ==
			           version.npos;
		}

		Index parse_index(std::string_view bytes)
		{
			auto doc = json(bytes);
			auto* row = yyjson_doc_get_root(doc.get());
			auto version = text(row, "version");
			if (text(row, "package") != "@wfcd/items" || !version_ok(version) || text(row, "prefix") != "/data/json/")
				return {};
			auto result = std::make_shared<Manifest>();
			result->version = version;
			auto* entries = yyjson_obj_get(row, "files");
			if (yyjson_arr_size(entries) > 1024) return {};
			auto it = yyjson_arr_iter_with(entries);
			while (auto* item = yyjson_arr_iter_next(&it))
			{
				auto path = text(item, "path"), digest = text(item, "integrity");
				if (!path.starts_with("/data/json/") || !path.ends_with(".json")) continue;
				path.remove_prefix(11);
				if (path.contains('/')) continue;
				auto size = yyjson_get_uint(yyjson_obj_get(item, "size"));
				if (!size || size > (24u << 20) || !digest.starts_with("sha256-") || digest.size() != 51) return {};
				if (!result->files.try_emplace(std::string(path), size, std::string(digest.substr(7))).second)
					return {};
			}
			return result->files.contains("Relics.json") ? Index(result) : Index{};
		}

		struct Local
		{
			Index index;
			bool fresh;
		};
		struct Reference
		{
			std::string version, name, path;
			Entry entry;
			Pin cached;
		};

		using Rows = std::vector<Definition>;
		void index_drops(Definition& item, yyjson_val* drops)
		{
			// WFCD references the Intact path at every grade. Inventory, however,
			// counts each refinement under its own projection.
			std::map<std::string, double> unique;
			bool ambiguous = false;
			auto it = yyjson_arr_iter_with(drops);
			while (auto* row = yyjson_arr_iter_next(&it))
			{
				auto path = text(row, "uniqueName");
				if (!path.starts_with("/Lotus/Types/Game/Projections/")) continue;
				auto chance = yyjson_get_num(yyjson_obj_get(row, "chance"));
				if (!(chance > 0 && chance <= 100)) continue;
				auto label = text(row, "type");
				if (!label.empty())
				{
					if (item.reward.empty()) item.reward = label;
					else if (item.reward != label) ambiguous = true;
				}
				auto location = text(row, "location");
				std::string key(path);
				if (path.ends_with("Bronze"))
				{
					if (location.contains("(Exceptional)")) key.replace(key.size() - 6, 6, "Silver");
					else if (location.contains("(Flawless)")) key.replace(key.size() - 6, 6, "Gold");
					else if (location.contains("(Radiant)")) key.replace(key.size() - 6, 6, "Platinum");
				}
				auto& best = unique[std::move(key)];
				best = std::max(best, chance / 100.);
			}
			if (ambiguous) item.reward.clear();
			item.drops.reserve(unique.size());
			for (auto& [relic, probability] : unique) item.drops.emplace_back(relic, probability);
		}

		Result<Rows> decode(std::string const& bytes, compute::Team& team)
		{
			auto doc = json(bytes);
			auto* items = yyjson_doc_get_root(doc.get());
			if (!yyjson_is_arr(items) || yyjson_arr_size(items) > 65536) return fail(Errc::decode, "item partition");
			Rows rows;
			rows.reserve(yyjson_arr_size(items));
			auto it = yyjson_arr_iter_with(items);
			while (auto* entry = yyjson_arr_iter_next(&it))
			{
				if (team.cancelled()) return fail(Errc::cancelled, "catalog withdrawn");
				auto& item = rows.emplace_back();
				item.id = text(entry, "uniqueName");
				item.name = text(entry, "name");
				if (item.id.empty() || item.name.empty()) return fail(Errc::decode, "missing item identity");
				item.type = text(entry, "type");
				item.category = text(entry, "category");
				item.image = text(entry, "imageName");
				item.slug = text(yyjson_obj_get(entry, "warframeMarket"), "urlName");
				item.aura = text(entry, "aura");
				item.stance = text(entry, "stancePolarity");
				item.exilus = text(entry, "exilusPolarity");
				auto polarities = yyjson_arr_iter_with(yyjson_obj_get(entry, "polarities"));
				while (auto* p = yyjson_arr_iter_next(&polarities))
				{
					if (item.polarities.size() >= 64 || yyjson_get_len(p) > 32)
						return fail(Errc::decode, "invalid equipment polarity");
					item.polarities.emplace_back(yyjson_is_str(p) ? yyjson_get_str(p) : "none");
				}
				auto price = [](yyjson_val* row)
				{
					auto amount = yyjson_get_uint(yyjson_obj_get(row, "primeSellingPrice"));
					if (!amount) amount = yyjson_get_uint(yyjson_obj_get(row, "ducats"));
					return amount <= 10000 ? unsigned(amount) : 0u;
				};
				item.ducats = price(entry);
				item.prime = yyjson_is_true(yyjson_obj_get(entry, "isPrime"));
				item.masterable = yyjson_is_true(yyjson_obj_get(entry, "masterable"));
				item.tradable = yyjson_is_true(yyjson_obj_get(entry, "tradable"));
				index_drops(item, yyjson_obj_get(entry, "drops"));
				if (auto* flag = yyjson_obj_get(entry, "vaulted"); yyjson_is_bool(flag))
					item.vaulted = yyjson_get_bool(flag);
				auto mr = yyjson_get_uint(yyjson_obj_get(entry, "masteryReq"));
				auto ranks = yyjson_get_uint(yyjson_obj_get(entry, "maxLevelCap"));
				if (mr > 100 || ranks > 1000) return fail(Errc::decode, "item level");
				item.mastery = unsigned(mr);
				item.ranks = ranks ? unsigned(ranks) : 30;
				auto parts = yyjson_arr_iter_with(yyjson_obj_get(entry, "components"));
				while (auto* part = yyjson_arr_iter_next(&parts))
				{
					auto path = text(part, "uniqueName");
					auto count = yyjson_get_uint(yyjson_obj_get(part, "itemCount"));
					if (path.empty() || count > UINT32_MAX || item.parts.size() >= 128)
						return fail(Errc::decode, "invalid equipment component");
					auto& component = item.parts.emplace_back(std::string(path), unsigned(count ? count : 1));
					component.name = text(part, "name");
					component.ducats = price(part);
					component.image = text(part, "imageName");
					component.slug = text(yyjson_obj_get(part, "warframeMarket"), "urlName");
				}
			}
			return rows;
		}

		enum class ModSource
		{
			mods,
			arcanes,
			upgrades
		};

		Result<ModPin> decode_mods(compute::Team& team, std::string const& bytes, std::string const& version,
			ModSource kind, std::string_view digest = {})
		{
			auto doc = json(bytes);
			auto* items = yyjson_doc_get_root(doc.get());
			if (kind == ModSource::upgrades) items = yyjson_obj_get(items, "ExportUpgrades");
			if (!yyjson_is_arr(items) || yyjson_arr_size(items) > 65536) return fail(Errc::decode, "mod partition");
			auto result = std::make_shared<ModIndex>();
			result->revision = content_revision(bytes);
			if (!digest.empty()) result->integrity = content_revision(digest);
			result->version = version;
			auto it = yyjson_arr_iter_with(items);
			while (auto* row = yyjson_arr_iter_next(&it))
			{
				if (team.cancelled()) return fail(Errc::cancelled, "mods withdrawn");
				auto id = text(row, "uniqueName");
				if (id.empty()) return fail(Errc::decode, "mod identity");
				auto [entry, inserted] = result->entries.try_emplace(std::string(id));
				if (inserted) result->source_order.push_back(&*entry);
				auto& mod = entry->second;
				mod.name = text(row, "name");
				mod.description = description(row);
				mod.polarity = text(row, "polarity");
				mod.type = text(row, "type");
				mod.rarity = text(row, "rarity");
				mod.compatibility = text(row, "compatName");
				mod.image = text(row, "imageName");
				if (yyjson_is_true(yyjson_obj_get(row, "isRiven"))) mod.variant = "riven";
				else if (yyjson_is_true(yyjson_obj_get(row, "isAmalgam")) || mod.name.starts_with("Amalgam "))
					mod.variant = "amalgam";
				else if (yyjson_is_true(yyjson_obj_get(row, "isGalvanized")) || mod.name.starts_with("Galvanized "))
					mod.variant = "galvanized";
				if (auto* base = yyjson_obj_get(row, "baseDrain");
					yyjson_is_int(base) && yyjson_get_sint(base) >= -512 && yyjson_get_sint(base) <= 512)
					mod.base = int(yyjson_get_sint(base));
				if (auto* limit = yyjson_obj_get(row, "fusionLimit");
					yyjson_is_uint(limit) && yyjson_get_uint(limit) <= 128)
					mod.limit = unsigned(yyjson_get_uint(limit));
				auto* levels = yyjson_obj_get(row, "levelStats");
				if (auto count = yyjson_arr_size(levels); count && count <= 129)
				{
					if (kind == ModSource::arcanes && !mod.limit) mod.limit = unsigned(count - 1);
					mod.effects.reserve(count);
					auto ranks = yyjson_arr_iter_with(levels);
					while (auto* rank = yyjson_arr_iter_next(&ranks)) mod.effects.push_back(card_effects(rank));
				}
			}
			if (result->entries.empty()) return fail(Errc::decode, "empty mod catalog");
			return result;
		}
	} // namespace

	std::string AssetNames::key(std::string_view id)
	{
		std::string result(id);
		for (char& c : result)
			if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		return result;
	}

	void AssetNames::include(compute::Team& team, std::string_view bytes, std::string_view partition)
	{
		if (bytes.empty()) return;
		auto doc = json(bytes);
		auto* rows = yyjson_doc_get_root(doc.get());
		if (!partition.empty()) rows = yyjson_obj_getn(rows, partition.data(), partition.size());
		if (yyjson_arr_size(rows) > 65536) return;
		auto it = yyjson_arr_iter_with(rows);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			if (team.cancelled()) return;
			auto id = text(row, "uniqueName");
			if (id.empty()) continue;
			for (auto field : {"displayName", "name", "locName", "ItemName"})
				if (auto name = text(row, field); !name.empty())
				{
					entries.try_emplace(key(id), name);
					break;
				}
		}
	}

	void AssetNames::seal()
	{
		if (entries.empty()) return;
		std::string identity;
		for (auto& [id, name] : entries)
		{
			identity.append(id).push_back('\0');
			identity.append(name).push_back('\0');
		}
		revision = content_revision(identity);
	}

	Result<ModPin> decode_upgrades(compute::Team& team, std::string const& bytes)
	{
		return decode_mods(team, bytes, {}, ModSource::upgrades);
	}

	struct ItemSource::State
	{
		struct Partition
		{
			std::string version, integrity;
			std::shared_ptr<Rows const> rows;
		};
		uv_loop_t& reactor;
		Jobs& jobs;
		Http& http;
		std::string directory;
		std::string registry = "https://registry.npmjs.org/@wfcd/items/latest";
		std::string cdn = "https://unpkg.com/@wfcd/items@";
		std::optional<CatalogIdentity> identity;
		ProductSource<Index> index;
		ProductSource<ItemPin> gear, rewards;
		ProductSource<AssetNamesPin> local_names;
		std::map<std::string, ProductSource<Partition>> shared;
		ProductSource<ModPin> mods, arcanes;
		bool stopped{};

		State(uv_loop_t& loop, Jobs& j, Http& h, std::string path)
			: reactor(loop), jobs(j), http(h), directory(std::move(path)),
			  index(
				  loop, j, 86400000, [this](auto& graph) { return manifest(graph, false); },
				  [this](auto& graph)
				  {
					  return graph.blocking(
						  [path = directory + "/index.json"](std::stop_token) -> Result<Index>
						  {
							  if (auto prior = parse_index(read_regular(path, 1u << 20))) return prior;
							  return fail(Errc::io, "item manifest unavailable");
						  });
				  }),
			  gear(loop, j, 86400000, [this](auto& graph) { return equipment(graph, false); }),
			  rewards(loop, j, 86400000, [this](auto& graph) { return equipment(graph, true); }),
			  local_names(loop, j, 60000, [this](auto& graph) { return cached_names(graph); }),
			  mods(loop, j, 86400000, [this](auto& graph) { return modifications(graph, false); }),
			  arcanes(loop, j, 86400000, [this](auto& graph) { return modifications(graph, true); })
		{
			if (auto* mirror = std::getenv("RETINUE_WARFRAME_FEED"))
			{
				registry = std::string(mirror) + "/latest";
				cdn = std::string(mirror) + "/items@";
			}
		}

		void fetch(std::string url, std::size_t limit, compute::Completion<HttpResponse> done)
		{
			if (stopped) return;
			if (url.empty()) return done(HttpResponse{});
			http.read({Provider::wf_community, std::move(url), limit},
				[done = std::move(done)](HttpResponse value) mutable { done(std::move(value)); });
		}

		struct Candidate
		{
			VerifiedFile file;
			std::string path;
		};

		compute::Product<Index> manifest(compute::Graph& graph, bool strict, bool populate = false)
		{
			auto path = directory + "/index.json";
			auto cache = graph.blocking(
				[path, strict](std::stop_token)
				{
					if (strict) return Local{};
					auto prior = parse_index(read_regular(path, 1u << 20));
					struct stat status{};
					bool fresh =
						prior && !::stat(path.c_str(), &status) && std::time(nullptr) - status.st_mtime < 86400;
					return Local{std::move(prior), fresh};
				});
			auto latest = jobs.reactor<HttpResponse>(
				graph, [this](auto done, Local const& local)
				{ fetch(local.fresh ? "" : registry, 1u << 20, std::move(done)); }, cache);
			auto version = graph.produce(
				[](compute::Team&, HttpResponse const& response)
				{
					if (response.status != 200) return std::string{};
					auto doc = json(response.body());
					auto* record = yyjson_doc_get_root(doc.get());
					auto name = text(record, "name"), version = text(record, "version");
					return name == "@wfcd/items" && version_ok(version) ? std::string(version) : std::string{};
				},
				latest);
			auto raw = jobs.reactor<HttpResponse>(
				graph, [this](auto done, std::string const& v)
				{ fetch(v.empty() ? "" : cdn + v + "/data/json/?meta", 1u << 20, std::move(done)); }, version);
			auto next = graph.produce(
				[](compute::Team&, Local const& local, std::string const& v,
					HttpResponse const& response) -> Result<Index>
				{
					if (response.status == 200)
					{
						auto parsed = parse_index(response.body());
						if (parsed && parsed->version == v) return parsed;
					}
					if (local.index) return local.index;
					return fail(Errc::io, "item manifest unavailable");
				},
				cache, version, raw);

			auto ready = populate ? verify_files(graph, next) : graph.input(std::vector<Candidate>{});
			return graph.blocking(
				[path, strict](std::stop_token stop, Index const& release, Local const& local,
					HttpResponse const& manifest, std::vector<Candidate> const& pending) -> Result<Index>
				{
					if (release == local.index) return release;
					for (auto& entry : pending)
						if (stop.stop_requested() || !replace_cache(entry.path, *entry.file.bytes))
							return fail(Errc::io, "cannot save item partition");
					if (!stop.stop_requested() && !replace_cache(path, manifest.body()) && strict)
						return fail(Errc::io, "cannot save item manifest");
					return release;
				},
				next, cache, raw, ready);
		}

		compute::Product<Candidate> candidate(
			compute::Graph& graph, compute::Product<Index> catalog, std::string name, bool deferred)
		{
			// Names come only from the compiled partition list, never the caller.
			auto local = graph.blocking(
				[root = directory, name = std::move(name)](std::stop_token, Index const& index) -> Result<Reference>
				{
					auto it = index->files.find(name);
					if (it == index->files.end()) return fail(Errc::decode, "item partition absent");
					Reference ref{index->version, name, root + "/" + name, it->second, {}};
					auto bytes = read_regular(ref.path, ref.entry.size);
					if (ref.entry.verified(bytes)) ref.cached = std::make_shared<std::string const>(std::move(bytes));
					return ref;
				},
				catalog);
			auto data = jobs.reactor<HttpResponse>(
				graph,
				[this](auto done, Reference const& ref)
				{
					fetch(ref.cached ? "" : cdn + ref.version + "/data/json/" + ref.name, ref.entry.size,
						std::move(done));
				},
				local);
			return graph.blocking(
				[deferred](std::stop_token, Reference const& ref, HttpResponse const& raw) -> Result<Candidate>
				{
					if (ref.cached) return Candidate{{ref.version, ref.cached, ref.entry.integrity}, {}};
					if (raw.status != 200 || !ref.entry.verified(raw.body()))
						return fail(Errc::decode, "unverified item partition");
					if (!deferred) replace_cache(ref.path, raw.body());
					return Candidate{
						{ref.version, raw.bytes, ref.entry.integrity}, deferred ? ref.path : std::string{}};
				},
				local, data);
		}

		compute::Product<VerifiedFile> file(compute::Graph& graph, compute::Product<Index> catalog, std::string name)
		{
			return graph.produce([](compute::Team&, Candidate const& part) { return part.file; },
				candidate(graph, catalog, std::move(name), false));
		}

		compute::Product<std::vector<Candidate>> verify_files(compute::Graph& graph, compute::Product<Index> release)
		{
			std::vector<compute::Product<Candidate>> partitions;
			auto add = [&](std::string_view name)
			{
				auto part = candidate(graph, release, std::string(name) + ".json", true);
				partitions.push_back(graph.produce(
					[](compute::Team&, Candidate const& next) -> Result<Candidate>
					{
						auto doc = json(*next.file.bytes);
						if (!yyjson_is_arr(yyjson_doc_get_root(doc.get())))
							return fail(Errc::decode, "invalid item partition");
						return next;
					},
					part));
			};
			for (auto name : gear_files) add(name);
			for (auto name : {"Relics", "Enemy", "Mods", "Arcanes"}) add(name);
			return graph.gather<Candidate>(partitions,
				[](compute::Team&, compute::Reads<Candidate> files)
				{
					std::vector<Candidate> pending;
					for (std::size_t i = 0; i < files.size(); ++i)
						if (!files[i].path.empty()) pending.push_back(files[i]);
					return pending;
				});
		}

		compute::Product<ModPin> modifications(compute::Graph& graph, bool arcane)
		{
			auto bytes = file(graph, index.acquire(graph), arcane ? "Arcanes.json" : "Mods.json");
			return graph.produce(
				[arcane](compute::Team& team, VerifiedFile const& file) -> Result<ModPin>
				{
					return decode_mods(
						team, *file.bytes, file.version, arcane ? ModSource::arcanes : ModSource::mods, file.integrity);
				},
				bytes);
		}

		auto partition(compute::Graph& graph, compute::Product<Index> catalog, std::string const& name)
		{
			auto bytes = file(graph, catalog, name);
			return graph.produce(
				[](compute::Team& team, VerifiedFile const& file) -> Result<Partition>
				{
					auto rows = decode(*file.bytes, team);
					if (!rows) return std::unexpected(rows.error());
					return Partition{file.version, file.integrity, std::make_shared<Rows const>(std::move(*rows))};
				},
				bytes);
		}

		auto material(compute::Graph& graph, compute::Product<Index> catalog, std::string name)
		{
			// World rewards and the arsenal can request the same files concurrently.
			// Bind the producer to its caller's manifest, never a second index lookup.
			return jobs.reactor<Partition>(
				graph,
				[this, name = std::move(name)](auto done, Index const& release)
				{
					if (stopped) return;
					auto it = release->files.find(name);
					if (it == release->files.end()) return done(fail(Errc::decode, "reward partition absent"));
					auto key = release->version + "/" + name + "/" + it->second.integrity;
					auto [source, _] = shared.try_emplace(std::move(key), reactor, jobs, 86400000,
						[this, release, name](compute::Graph& g) { return partition(g, g.input(release), name); });
					source->second.join(std::move(done));
				},
				catalog);
		}

		static constexpr std::string_view gear_files[]{"Misc", "Components", "Resources", "Warframes", "Primary",
			"Secondary", "Melee", "Archwing", "Arch-Gun", "Arch-Melee", "Pets", "Sentinels", "SentinelWeapons"};

		static CatalogIdentity fingerprints(Manifest const& manifest)
		{
			CatalogIdentity result;
			if (auto it = manifest.files.find("Mods.json"); it != manifest.files.end())
				result.mods = content_revision(it->second.integrity);
			// Same ordered, fixed-length digests as the equipment projection.
			std::string digests;
			for (auto name : gear_files)
			{
				auto it = manifest.files.find(std::string(name) + ".json");
				if (it == manifest.files.end()) return result;
				digests += it->second.integrity;
			}
			result.equipment = content_revision(digests);
			return result;
		}

		// A personal read must never initiate a catalog download or wait for a missing partition.
		compute::Product<AssetNamesPin> cached_names(compute::Graph& graph)
		{
			auto files = graph.blocking(
				[root = directory](std::stop_token stop)
				{
					std::vector<std::string> files;
					auto release = parse_index(read_regular(root + "/index.json", 1u << 20));
					if (!release) return files;
					auto load = [&](std::string name)
					{
						auto it = release->files.find(name);
						if (it == release->files.end() || stop.stop_requested()) return;
						auto bytes = read_regular(root + "/" + name, it->second.size);
						if (it->second.verified(bytes)) files.push_back(std::move(bytes));
					};
					for (auto name : gear_files) load(std::string(name) + ".json");
					load("Mods.json");
					load("Arcanes.json");
					load("Relics.json");
					return files;
				});
			return graph.produce(
				[](compute::Team& team, std::vector<std::string> const& files) -> AssetNamesPin
				{
					auto names = std::make_shared<AssetNames>();
					for (auto& bytes : files) names->include(team, bytes);
					names->seal();
					return names;
				},
				files);
		}

		compute::Product<ItemPin> equipment(compute::Graph& graph, bool rewards_only)
		{
			auto catalog = index.acquire(graph);
			std::vector<compute::Product<Partition>> partitions;
			for (auto name : gear_files)
			{
				bool supply = name == "Misc" || name == "Resources";
				if (rewards_only && !supply) continue;
				auto file = std::string(name) + ".json";
				partitions.push_back(supply ? material(graph, catalog, file) : partition(graph, catalog, file));
			}
			return graph.gather<Partition>(partitions,
				[](compute::Team&, compute::Reads<Partition> input) -> Result<ItemPin>
				{
					auto output = std::make_shared<ItemIndex>();
					output->version = input[0].version;
					std::string identities;
					for (unsigned i = 0; i < input.size(); ++i)
					{
						if (input[i].version != output->version) return fail(Errc::decode, "mixed catalog versions");
						identities += input[i].integrity;
						output->partitions.push_back(input[i].rows);
						for (auto& row : *input[i].rows) output->definitions.insert_or_assign(row.id, &row);
					}
					output->revision = content_revision(identities);
					if (output->definitions.empty()) return fail(Errc::decode, "empty equipment catalog");
					return output;
				});
		}
	};

	ItemSource::ItemSource() = default;
	ItemSource::~ItemSource() = default;
	void ItemSource::start(
		uv_loop_t& loop, Jobs& jobs, Http& http, std::string directory, std::function<void()> changed)
	{
		state_ = std::make_unique<State>(loop, jobs, http, std::move(directory));
		state_->index.on_publish(
			[this, changed = std::move(changed)](Index const& release, Index const* previous)
			{
				auto next = State::fingerprints(*release);
				auto prior = std::exchange(state_->identity, next);
				if (prior && (!previous || **previous != *release))
				{
					state_->gear.invalidate();
					state_->rewards.invalidate();
					state_->mods.invalidate();
					state_->arcanes.invalidate();
				}
				if (changed && prior != next) changed();
			});
	}
	std::optional<CatalogIdentity> ItemSource::identity() const
	{
		return state_->identity;
	}
	std::optional<CatalogIdentity> ItemSource::cached_identity(std::string const& directory)
	{
		if (auto ix = parse_index(read_regular(directory + "/index.json", 1u << 20))) return State::fingerprints(*ix);
		return {};
	}
	compute::Product<std::string> ItemSource::revalidate(
		compute::Graph& graph, bool populate, std::function<void()> changed)
	{
		auto checked = state_->index.revalidate(
			graph, [this, populate](auto& g) { return state_->manifest(g, true, populate); },
			[this, changed = std::move(changed)](Index const& next, Index const* prior)
			{
				state_->local_names.invalidate();
				if (!prior || **prior != *next) changed();
			},
			unsigned(populate));
		return graph.produce([](compute::Team&, Index const& result) { return result->version; }, checked);
	}
	compute::Product<VerifiedFile> ItemSource::relics(compute::Graph& graph)
	{
		return state_->file(graph, state_->index.acquire(graph), "Relics.json");
	}
	compute::Product<VerifiedFile> ItemSource::enemies(compute::Graph& graph)
	{
		return state_->file(graph, state_->index.acquire(graph), "Enemy.json");
	}
	compute::Product<ItemPin> ItemSource::equipment(compute::Graph& graph)
	{
		return state_->gear.acquire(graph);
	}
	compute::Product<ItemPin> ItemSource::names(compute::Graph& graph)
	{
		return state_->gear.optional(graph);
	}
	compute::Product<AssetNamesPin> ItemSource::cached_names(compute::Graph& graph)
	{
		return state_->local_names.optional(graph);
	}
	compute::Product<ItemPin> ItemSource::reward_names(compute::Graph& graph)
	{
		return state_->rewards.optional(graph);
	}
	compute::Product<ModPin> ItemSource::mod_names(compute::Graph& graph)
	{
		return state_->mods.optional(graph);
	}
	compute::Product<ModPin> ItemSource::mods(compute::Graph& graph)
	{
		return state_->mods.acquire(graph);
	}
	compute::Product<ModPin> ItemSource::arcanes(compute::Graph& graph)
	{
		return state_->arcanes.acquire(graph);
	}
	compute::Product<ModPin> ItemSource::mods_if(compute::Graph& graph, compute::Product<bool> needed)
	{
		return state_->mods.acquire_if(graph, needed);
	}
	void ItemSource::tick()
	{
		state_->local_names.retire();
		state_->mods.retire();
		state_->arcanes.retire();
		state_->gear.retire();
		state_->rewards.retire();
		std::erase_if(state_->shared, [](auto& entry) { return entry.second.retire(); });
		state_->index.retire();
	}
	void ItemSource::stop()
	{
		if (!state_) return;
		state_->stopped = true;
		state_->local_names.stop();
		state_->gear.stop();
		state_->rewards.stop();
		for (auto& [_, source] : state_->shared) source.stop();
		state_->mods.stop();
		state_->arcanes.stop();
		state_->index.stop();
	}
} // namespace retinue::service
