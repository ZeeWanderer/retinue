module;
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <picosha2.h>
#include <webp/decode.h>

module retinue.daemon.assets;
import retinue.operations;
import retinue.daemon.files;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.http;
import retinue.loop;

namespace retinue::service
{
	namespace
	{
		constexpr auto limit = 8u << 20;
		std::string address(ReadImage const& op)
		{
			auto const& name = op.name;
			if (name.empty() || name.contains("..") || name.contains("//") ||
				name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_./-~") !=
					name.npos)
				return {};
			std::string base;
			switch (op.source)
			{
			case ImageSource::wf_market:
				if (!name.starts_with("items/images/") && !name.starts_with("sub_icons/")) return {};
				base = "https://warframe.market/static/assets/";
				break;
			case ImageSource::wf_catalog:
				if (name.contains('/') || name.size() > 255) return {};
				// The warframestat endpoint redirects here. Keep HTTP redirect
				// handling disabled; only the validated catalog filename varies.
				base = "https://raw.githubusercontent.com/wfcd/warframe-items/master/data/img/";
				break;
			case ImageSource::wf_level:
				if (!name.ends_with(".webp") || name.size() < 6 || name.size() > 7 ||
					name.find_first_not_of("0123456789") != name.size() - 5)
					return {};
				base = "https://cdn.alecaframe.com/warframeData/custom/imgRemote/levelIcons/";
				break;
			case ImageSource::poe_cdn:
				if (!name.starts_with("image/") && !name.starts_with("gen/image/")) return {};
				base = "https://web.poecdn.com/";
				break;
			default: return {};
			}
			if (auto* mirror = std::getenv("RETINUE_ASSET_FEED"))
				base = std::string(mirror) + "/" + std::to_string(int(op.source)) + "/";
			return base + name;
		}

		bool image(std::string_view bytes)
		{
			if (bytes.size() < 24) return false;
			auto* data = reinterpret_cast<std::uint8_t const*>(bytes.data());
			auto valid = [](std::uint64_t w, std::uint64_t h)
			{
				return w && h && w * h <= 4u * 1024 * 1024;
			};
			if (bytes.starts_with("\x89PNG\r\n\x1a\n") && bytes.substr(12, 4) == "IHDR")
			{
				auto word = [&](unsigned i)
				{
					return std::uint32_t(data[i]) << 24 | std::uint32_t(data[i + 1]) << 16 |
					       std::uint32_t(data[i + 2]) << 8 | data[i + 3];
				};
				return valid(word(16), word(20));
			}
			if (bytes.starts_with("\xff\xd8\xff"))
			{
				for (std::size_t pos = 2; pos + 9 < bytes.size() && data[pos] == 255;)
				{
					auto marker = data[pos + 1];
					auto size = unsigned(data[pos + 2]) * 256 + data[pos + 3];
					if (size < 2 || pos + size + 2 > bytes.size()) break;
					if (marker >= 0xc0 && marker <= 0xc3 && size >= 8)
						return valid(unsigned(data[pos + 7]) * 256 + data[pos + 8],
							unsigned(data[pos + 5]) * 256 + data[pos + 6]);
					pos += size + 2;
				}
				return false;
			}
			int w{}, h{};
			return WebPGetInfo(data, bytes.size(), &w, &h) && valid(w, h);
		}

		bool hash_name(std::string_view name)
		{
			return name.size() == 64 && name.find_first_not_of("0123456789abcdef") == name.npos;
		}

		struct Store
		{
			session::Fd legacy, warframe, poe2, objects;

			int sources(Game game) const
			{
				return game == Game::warframe ? warframe.get() : poe2.get();
			}
		};

		constexpr auto directory_flags = O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC;

		Result<Store> open_store(std::string const& root, std::optional<Game> only, bool create = false)
		{
			Store store;
			session::Fd parent(::open(root.c_str(), directory_flags));
			if (parent.get() < 0 && errno == ENOENT)
			{
				if (!create) return store;
				std::error_code error;
				std::filesystem::create_directories(root, error);
				if (error) return fail(Errc::io, "create artwork directory", error.value());
				parent = session::Fd(::open(root.c_str(), directory_flags));
			}
			if (parent.get() < 0) return fail(Errc::io, "open artwork directory", errno);

			auto child = [create](session::Fd& out, int dir, char const* name)
			{
				if (dir < 0) return true;
				out = session::Fd(::openat(dir, name, directory_flags));
				if (out.get() >= 0) return true;
				if (errno != ENOENT) return false;
				if (!create) return true;
				if (::mkdirat(dir, name, 0700) && errno != EEXIST) return false;
				out = session::Fd(::openat(dir, name, directory_flags));
				return out.get() >= 0;
			};
			if (!child(store.legacy, parent.get(), "sources") || !child(store.objects, parent.get(), "objects") ||
				((!only || only == Game::warframe) && !child(store.warframe, store.legacy.get(), "warframe")) ||
				((!only || only == Game::poe2) && !child(store.poe2, store.legacy.get(), "poe2")))
				return fail(Errc::io, "open artwork store", errno);
			return store;
		}

		bool install(int dir, std::string const& key, std::string_view data)
		{
			struct stat st{};
			if (::fstatat(dir, key.c_str(), &st, AT_SYMLINK_NOFOLLOW))
			{
				if (errno != ENOENT) return false;
			}
			else if (!S_ISREG(st.st_mode)) return false;
			// Keep atomic replacement relative to the directory we actually opened.
			return replace_cache("/proc/self/fd/" + std::to_string(dir) + "/" + key, data);
		}

		struct Cached
		{
			Store store;
			std::string digest, bytes;
			bool stale{}, legacy{};
		};
		struct Object
		{
			ImageObject descriptor;
			bool publish{};
		};
		struct Installed
		{
			ImageObject descriptor;
			std::string previous;
			bool linked{true};
		};

		struct CloseDir
		{
			void operator()(DIR* dir) const
			{
				::closedir(dir);
			}
		};

		template <class Visit>
		Status visit_file(int dir, std::string const& name, Visit visit)
		{
			if (dir < 0) return {};
			struct stat st{};
			if (::fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW))
			{
				if (errno == ENOENT) return {};
				return fail(Errc::io, "inspect artwork", errno);
			}
			if (!S_ISREG(st.st_mode)) return {};
			return visit(name, std::uint64_t(st.st_size));
		}

		template <class Visit>
		Status visit_files(int dir, std::stop_token stop, Visit visit)
		{
			if (dir < 0) return {};
			int fd = ::openat(dir, ".", directory_flags);
			if (fd < 0) return fail(Errc::io, "open artwork listing", errno);
			std::unique_ptr<DIR, CloseDir> listing(::fdopendir(fd));
			if (!listing)
			{
				::close(fd);
				return fail(Errc::io, "open artwork listing");
			}
			while (!stop.stop_requested())
			{
				errno = 0;
				auto* entry = ::readdir(listing.get());
				if (!entry)
				{
					if (errno) return fail(Errc::io, "list artwork", errno);
					return {};
				}
				if (!hash_name(entry->d_name)) continue;
				if (auto status = visit_file(dir, entry->d_name, visit); !status) return status;
			}
			return fail(Errc::cancelled, "artwork inspection stopped");
		}

		template <class Visit>
		Status visit_references(int dir, std::stop_token stop, Visit visit)
		{
			return visit_files(dir, stop,
				[&](std::string const& key, std::uint64_t size) -> Status
				{
					if (size != 64) return {};
					auto digest = read_regular_at(dir, key, 64);
					if (digest.empty()) return fail(Errc::io, "read artwork reference");
					if (!hash_name(digest)) return {};
					return visit(key, digest);
				});
		}

		using Counts = std::map<std::string, std::size_t>;
		struct Inventory
		{
			ArtworkUsage usage;
			std::optional<Counts> references;
		};

		Result<Inventory> visit_artwork(std::string const& root, std::optional<ArtworkCache> request,
			std::set<std::string> const& retired, std::stop_token stop)
		{
			Inventory result;
			auto& usage = result.usage;
			usage.directory = root;
			bool clear = request && request->action == ArtworkCache::Action::clear;
			if (request)
			{
				usage.game = request->game;
				usage.epoch = request->epoch;
				if (clear) usage.cleared_bytes = 0;
			}

			// Open every participating directory before unlinking even the first ref.
			auto store = open_store(root, clear ? std::nullopt : usage.game);
			if (!store) return std::unexpected(store.error());
			int objects = store->objects.get();
			auto account = [&](int dir, std::string const& key, std::uint64_t size) -> Status
			{
				if (!request || clear)
				{
					if (::unlinkat(dir, key.c_str(), 0))
					{
						if (errno == ENOENT) return {};
						return fail(Errc::io, "remove artwork", errno);
					}
					if (clear) *usage.cleared_bytes += size;
				}
				else
				{
					++usage.files;
					usage.bytes += size;
					if (dir == objects) ++usage.images;
				}
				return {};
			};
			auto object = [&](std::string const& digest, std::uint64_t size) -> Status
			{
				if (result.references && result.references->contains(digest)) return {};
				return account(objects, digest, size);
			};
			auto selected_objects = [&](std::set<std::string> const& digests) -> Status
			{
				for (auto const& digest : digests)
				{
					if (stop.stop_requested()) return fail(Errc::cancelled, "artwork inspection stopped");
					if (auto status = visit_file(objects, digest, object); !status) return status;
				}
				return {};
			};
			if (!retired.empty())
			{
				if (auto status = selected_objects(retired); !status) return std::unexpected(status.error());
				return result;
			}

			std::array sources{store->legacy.get(), store->warframe.get(), store->poe2.get()};
			int selected = usage.game ? store->sources(*usage.game) : -1;
			if (request && !usage.game)
			{
				// Global operations also account for damaged refs and loose objects.
				if (clear) result.references.emplace();
				for (int dir : sources)
				{
					auto status = visit_files(
						dir, stop, [&](std::string const& key, std::uint64_t size) { return account(dir, key, size); });
					if (!status) return std::unexpected(status.error());
				}
			}
			else if (!request || clear)
			{
				// A legacy key has no owner until acquired, but still pins its object.
				// Read every surviving ref before deleting any selected ones.
				auto& pins = result.references.emplace();
				for (int dir : sources)
				{
					if (dir == selected) continue;
					auto status = visit_references(dir, stop,
						[&](std::string const&, std::string const& digest) -> Status
						{
							++pins[digest];
							return {};
						});
					if (!status) return std::unexpected(status.error());
				}
			}
			if (usage.game)
			{
				std::set<std::string> digests;
				auto refs = visit_references(selected, stop,
					[&](std::string const& key, std::string const& digest)
					{
						digests.insert(digest);
						return account(selected, key, digest.size());
					});
				if (!refs) return std::unexpected(refs.error());
				if (auto status = selected_objects(digests); !status) return std::unexpected(status.error());
			}
			else if (auto status = visit_files(objects, stop, object); !status) return std::unexpected(status.error());
			return result;
		}
	} // namespace

	struct Assets::State
	{
		struct Transfer
		{
			std::set<std::uint64_t> readers;
			ReadImage image;
			PublicRead source{};
			bool refresh{};
			Http::Ticket ticket{};
			std::optional<compute::Submission> job;
		};
		Jobs* jobs{};
		Http* http{};
		Send send;
		Observed observed;
		std::string root;
		std::map<std::string, Transfer> transfers;
		unsigned active{};
		struct Maintenance
		{
			std::uint64_t id;
			ArtworkCache operation;
			bool submitted{};
		};
		std::optional<Maintenance> maintenance;
		std::optional<compute::Submission> barrier;
		bool recover{true};
		std::optional<Counts> references;
		std::set<std::string> retired;

		void published(Installed const& item)
		{
			if (!references) return;
			auto& digest = item.descriptor.digest;
			if (!item.linked)
			{
				if (!references->contains(digest)) retired.insert(digest);
				return;
			}
			if (item.previous == digest) return;
			++(*references)[digest];
			// Another active graph may have retired this object before we published.
			retired.erase(digest);
			auto old = references->find(item.previous);
			if (old != references->end() && --old->second == 0)
			{
				retired.insert(old->first);
				references->erase(old);
			}
		}

		void maintain(bool automatic)
		{
			std::optional<ArtworkCache> request;
			if (!automatic)
			{
				maintenance->submitted = true;
				request = maintenance->operation;
			}
			else if (retired.empty())
			{
				// A failed recovery must disable incremental deletion until a
				// complete inventory succeeds. Do not retry on every image read.
				recover = false;
				references.reset();
			}
			compute::Graph graph;
			auto usage =
				graph.blocking([path = root, request, candidates = std::exchange(retired, {})](std::stop_token stop)
					{ return visit_artwork(path, request, candidates, stop); });
			auto job = jobs->submit(std::move(graph), usage,
				[this, request](Result<Inventory> result)
				{
					barrier.reset();
					if (result && result->references) references = std::move(result->references);
					if (request)
					{
						auto id = maintenance->id;
						maintenance.reset();
						if (request->action == ArtworkCache::Action::clear)
						{
							if (!result)
							{
								// A partial clear invalidates the old reference counts.
								references.reset();
								recover = true;
							}
							else if (!request->game) recover = false;
						}
						if (result) send(id, std::move(result->usage));
						else send(id, std::unexpected(Fault::storage));
					}
					pump();
				});
			if (job) barrier = std::move(*job);
			else
			{
				if (request)
				{
					auto id = maintenance->id;
					maintenance.reset();
					send(id, std::unexpected(Fault::busy));
				}
				pump();
			}
		}

		void pump()
		{
			// Stop admitting transfers until the last active graph publishes.
			// A scan never races an install or waits on a worker-held lock.
			if (barrier) return;
			// Jobs start after Assets. Recover lazily, never widen a scoped request
			// into a sweep, and only check zero-count candidates after publication.
			bool global_measure = maintenance && !maintenance->operation.game &&
			                      maintenance->operation.action == ArtworkCache::Action::measure;
			bool automatic = !retired.empty() || (recover && (global_measure || (!maintenance && !transfers.empty())));
			if (maintenance || automatic)
			{
				if (!active) maintain(automatic);
				return;
			}
			// Disk reads and decoders can hold both cached and remote bytes.
			// Bound the entire acquisition, not only its time on the network.
			while (active < 4)
			{
				auto next = std::ranges::find_if(transfers, [](auto& pair) { return !pair.second.job; });
				if (next == transfers.end()) return;
				++active;
				start(next->first, next->second);
			}
		}

		void complete(std::string const& key, Answer outcome)
		{
			auto item = transfers.extract(key);
			if (!item) return;
			--active;
			if (!item.mapped().readers.empty() && (outcome || outcome.error() != Fault::busy))
				observed(item.mapped().image, outcome);
			for (auto id : item.mapped().readers) send(id, outcome);
			pump();
		}

		void acquire(std::uint64_t id, ReadImage op)
		{
			auto url = address(op);
			if (url.empty()) return send(id, std::unexpected(Fault::invalid));
			auto key = picosha2::hash256_hex_string(url);
			auto [it, first] = transfers.try_emplace(key);
			auto& transfer = it->second;
			transfer.readers.insert(id);
			transfer.refresh |= op.refresh;
			if (!first) return;
			auto provider = op.source == ImageSource::poe_cdn ? Provider::poe_artwork : Provider::wf_artwork;
			transfer.source = {provider, std::move(url), limit};
			transfer.image = std::move(op);
			pump();
		}

		void start(std::string const& key, Transfer& transfer)
		{
			auto game = transfer.image.source == ImageSource::poe_cdn ? Game::poe2 : Game::warframe;
			auto objects = root + "/objects/";
			compute::Graph graph;
			auto bytes = graph.blocking(
				[path = root, key, game](std::stop_token) -> Result<Cached>
				{
					auto store = open_store(path, game, true);
					if (!store) return std::unexpected(store.error());
					Cached local;
					local.store = std::move(*store);
					struct stat st{};
					int dir = local.store.sources(game);
					if (::fstatat(dir, key.c_str(), &st, AT_SYMLINK_NOFOLLOW))
					{
						if (errno != ENOENT) return fail(Errc::io, "inspect artwork source", errno);
						dir = local.store.legacy.get();
						local.legacy = true;
					}
					else if (!S_ISREG(st.st_mode)) return fail(Errc::io, "invalid artwork source");
					auto digest = read_regular_at(dir, key, 64, &st);
					if (!hash_name(digest))
					{
						local.legacy = false;
						return local;
					}
					local.digest = digest;
					local.bytes = read_regular_at(local.store.objects.get(), digest, limit);
					local.stale = std::time(nullptr) - st.st_mtime >= 86400;
					return local;
				});
			auto known = graph.produce(
				[objects](compute::Team&, Cached const& local) -> std::optional<ImageObject>
				{
					if (!image(local.bytes) || picosha2::hash256_hex_string(local.bytes) != local.digest) return {};
					return ImageObject{objects + local.digest, local.digest, local.bytes.size(), local.stale};
				},
				bytes);
			auto remote = jobs->reactor<HttpResponse>(
				graph,
				[this, key](auto done, std::optional<ImageObject> const& local)
				{
					auto it = transfers.find(key);
					if (it == transfers.end()) return;
					if (it->second.readers.empty() || (local && (!local->stale || !it->second.refresh)))
						return done(HttpResponse{});
					it->second.ticket = http->read(std::move(it->second.source),
						[done = std::move(done)](HttpResponse result) mutable { done(std::move(result)); });
				},
				known);
			auto checked = graph.produce(
				[objects](
					compute::Team&, std::optional<ImageObject> const& local, HttpResponse const& data) -> Result<Object>
				{
					if (data.status == 200 && image(data.body()))
					{
						auto digest = picosha2::hash256_hex_string(data.body());
						return Object{{objects + digest, digest, data.body().size(), false}, true};
					}
					if (local) return Object{*local, false};
					return fail(Errc::decode, "artwork unavailable");
				},
				known, remote);
			auto output = graph.blocking(
				[key, game](std::stop_token, Object const& item, HttpResponse const& data,
					Cached const& local) -> Result<Installed>
				{
					auto& file = item.descriptor;
					int dir = local.store.sources(game);
					// Only this validated URL proves the legacy key's game. Rename
					// even on an offline hit, preserving the original freshness time.
					if (local.legacy &&
						::renameat2(local.store.legacy.get(), key.c_str(), dir, key.c_str(), RENAME_NOREPLACE))
						return fail(Errc::io, "adopt artwork source", errno);
					if (!item.publish) return Installed{file, local.digest};
					if (!install(local.store.objects.get(), file.digest, data.body()))
						return fail(Errc::io, "write artwork");
					return Installed{file, local.digest, install(dir, key, file.digest)};
				},
				checked, remote, bytes);
			auto job = jobs->submit(std::move(graph), output,
				[this, key](Result<Installed> result)
				{
					if (result)
					{
						published(*result);
						if (result->linked) complete(key, std::move(result->descriptor));
						else complete(key, std::unexpected(Fault::storage));
					}
					else
						complete(
							key, std::unexpected(result.error().code == Errc::io ? Fault::storage : Fault::provider));
				});
			if (job) transfer.job = std::move(*job);
			else complete(key, std::unexpected(Fault::busy));
		}
	};

	Assets::Assets() = default;
	Assets::~Assets() = default;
	bool Assets::valid(ReadImage const& image)
	{
		return !address(image).empty();
	}
	void Assets::start(Jobs& jobs, Http& http, std::string root, Send send, Observed observed)
	{
		state_ = std::make_unique<State>();
		state_->jobs = &jobs;
		state_->http = &http;
		state_->root = std::move(root);
		state_->send = std::move(send);
		state_->observed = std::move(observed);
	}
	void Assets::read(std::uint64_t id, ReadImage op)
	{
		state_->acquire(id, std::move(op));
	}
	void Assets::storage(std::uint64_t id, ArtworkCache op)
	{
		if ((op.game && op.game != Game::warframe && op.game != Game::poe2) ||
			(op.action != ArtworkCache::Action::measure && op.action != ArtworkCache::Action::clear))
			return state_->send(id, std::unexpected(Fault::invalid));
		if (state_->maintenance) return state_->send(id, std::unexpected(Fault::busy));
		if (!op.game && !state_->references && !state_->barrier) state_->recover = true;
		state_->maintenance.emplace(id, op);
		state_->pump();
	}
	void Assets::cancel(std::uint64_t id)
	{
		if (state_->maintenance && state_->maintenance->id == id)
		{
			// A submitted clear may already have removed files. Finish it once.
			if (!state_->maintenance->submitted)
			{
				state_->maintenance.reset();
				state_->pump();
			}
			return;
		}
		auto& transfers = state_->transfers;
		for (auto it = transfers.begin(); it != transfers.end(); ++it)
		{
			auto& entry = it->second;
			if (!entry.readers.erase(id)) continue;
			if (entry.readers.empty() && !entry.job) transfers.erase(it);
			break;
		}
	}
	void Assets::stop()
	{
		if (!state_) return;
		if (state_->barrier) state_->barrier->stop.request_stop();
		for (auto& [_, entry] : state_->transfers)
		{
			if (entry.job) entry.job->stop.request_stop();
			state_->http->cancel(entry.ticket);
		}
		state_->transfers.clear();
	}
} // namespace retinue::service
