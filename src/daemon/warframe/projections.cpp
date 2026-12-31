module;
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>
#include <yyjson.h>

module retinue.daemon.warframe.projections;
import retinue.compute;
import retinue.daemon.reads;
import retinue.daemon.files;
import retinue.player.archive;

namespace retinue::service
{
	Stock::Source::Source(std::string bytes) : bytes_(std::move(bytes)) {}

	std::string Stock::Source::validate() const
	{
		// Disk and producer bytes are equally untrusted. The first consumer
		// validates off the reactor; failure remains invalid for this pin.
		auto plain = player::archive::unpack(bytes_);
		auto clean = player::archive::sanitize(plain);
		if (clean.empty() || plain != clean) bytes_ = player::archive::pack(clean);
		if (bytes_.empty()) return {};
		return clean;
	}

	std::string const& Stock::Source::packed() const
	{
		std::call_once(checked_, [this] { validate(); });
		return bytes_;
	}

	std::string Stock::Source::unpack() const
	{
		std::string first;
		std::call_once(checked_, [this, &first] { first = validate(); });
		if (!first.empty()) return first;
		return player::archive::unpack(bytes_);
	}

	namespace
	{
		std::uint64_t wall_time()
		{
			using namespace std::chrono;
			return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
		}

		struct Observation
		{
			std::uint64_t sequence{};
			std::uint32_t next{};
			Stock pending;
			std::shared_ptr<Stock::Equipment> equipment;
			std::shared_ptr<Stock::Instances> instances;
			std::shared_ptr<Stock::Upgrades> upgrades;
			std::string http, native;
			std::shared_ptr<Stock const> published;

			std::expected<StockReceipt, Fault> accept(
				ObserveStock update, Cursor revision, std::uint64_t offline_at_ms = 0)
			{
				if (!update.part)
				{
					if (update.sequence <= sequence) return std::unexpected(Fault::conflict);
					next = 0;
					pending = {};
					http.clear();
					native.clear();
					equipment.reset();
					instances.reset();
					upgrades.reset();
					sequence = update.sequence;
					pending.baseline = update.baseline;
					if (update.baseline)
					{
						if (published && update.baseline == published->baseline)
						{
							if (update.has_instances || update.has_upgrades) return std::unexpected(Fault::conflict);
							pending.equipment = published->equipment;
							pending.profile = published->profile;
							pending.instances = published->instances;
							pending.upgrades = published->upgrades;
							pending.http = published->http;
						}
						else
						{
							if (published && update.baseline < published->baseline)
								return std::unexpected(Fault::conflict);
							equipment = std::make_shared<Stock::Equipment>();
							if (update.has_instances) instances = std::make_shared<Stock::Instances>();
							if (update.has_upgrades) upgrades = std::make_shared<Stock::Upgrades>();
						}
						if (update.profile)
							pending.profile = std::make_shared<PlayerProfile const>(std::move(*update.profile));
					}
				}
				else if (sequence != update.sequence || next != update.part || pending.baseline != update.baseline)
					return std::unexpected(Fault::conflict);
				next = 0;
				if (pending.counts.size() + update.counts.size() > 65536 || (update.more && update.part == 639) ||
					(pending.http && !update.inventory_source.empty()) ||
					http.size() + update.inventory_source.size() > player::archive::packed_limit ||
					native.size() + update.native_source.size() > player::archive::packed_limit ||
					(!equipment && !update.equipment.empty()) || (!instances && !update.instances.empty()) ||
					(!upgrades && !update.upgrades.empty()) ||
					(upgrades && upgrades->rows.size() + update.upgrades.size() > 32768) ||
					(instances && instances->rows.size() + update.instances.size() > 8192) ||
					(equipment && equipment->size() + update.equipment.size() > 32768))
					return std::unexpected(Fault::invalid);
				http += update.inventory_source;
				native += update.native_source;
				for (auto& row : update.counts)
					if (!pending.counts.try_emplace(std::move(row.item), row.owned).second)
						return std::unexpected(Fault::invalid);
				for (auto& row : update.equipment)
					if (!equipment
							->try_emplace(
								std::move(row.item), row.owned, row.xp, row.subsumed, row.incarnon, row.shards)
							.second)
						return std::unexpected(Fault::invalid);
				for (auto& row : update.upgrades)
				{
					auto id = Stock::Upgrades::key(row.item, row.rank);
					if (!upgrades->rows.try_emplace(std::move(id), std::move(row)).second)
						return std::unexpected(Fault::invalid);
				}
				for (auto& item : update.instances)
				{
					auto key = item.id;
					if (!instances->rows.try_emplace(std::move(key), std::move(item)).second)
						return std::unexpected(Fault::invalid);
				}
				if (!update.more && equipment)
				{
					if (equipment->empty() && http.empty()) return std::unexpected(Fault::invalid);
					if (!equipment->empty()) pending.equipment = std::move(equipment);
					if (upgrades)
					{
						upgrades->cursor = revision;
						pending.upgrades = std::move(upgrades);
					}
					if (instances)
					{
						instances->cursor = revision;
						pending.instances = std::move(instances);
					}
				}
				if (update.more) next = update.part + 1;
				else
				{
					pending.cursor = revision;
					if (!http.empty()) pending.http = std::make_shared<Stock::Source const>(std::move(http));
					if (!native.empty()) pending.native = std::make_shared<Stock::Source const>(std::move(native));
					pending.observed_at_ms = offline_at_ms ? offline_at_ms : wall_time();
					pending.offline = offline_at_ms != 0;
					published = std::make_shared<Stock const>(std::move(pending));
				}
				return StockReceipt{sequence, update.part, !update.more};
			}
		};

		using Pin = std::shared_ptr<Stock const>;

		struct SourceChange
		{
			std::string name;
			bool hud{};
		};

		// Health publishes the companion namespaces together. Compare the bounded,
		// sanitized documents so an account change alone cannot wake a HUD watch.
		SourceChange changed_sources(std::string_view before, std::string_view after)
		{
			auto parse = [](std::string_view bytes)
			{
				return std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
					bytes.empty() ? nullptr : yyjson_read(bytes.data(), bytes.size(), YYJSON_READ_BIGNUM_AS_RAW),
					yyjson_doc_free);
			};
			auto old = parse(before), next = parse(after);
			auto* prior = yyjson_doc_get_root(old.get());
			auto* current = yyjson_doc_get_root(next.get());
			SourceChange change;
			auto mark = [&](yyjson_val* key)
			{
				std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
				change.hud |= name == "game" || name == "collector";
				if (!change.name.empty() || name.empty() || name.size() > 64 ||
					name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != name.npos)
					change.name = "sources";
				else change.name = name;
			};
			auto it = yyjson_obj_iter_with(current);
			while (auto* key = yyjson_obj_iter_next(&it))
			{
				auto* previous = yyjson_obj_getn(prior, yyjson_get_str(key), yyjson_get_len(key));
				if (!yyjson_equals(previous, yyjson_obj_iter_get_val(key))) mark(key);
			}
			it = yyjson_obj_iter_with(prior);
			while (auto* key = yyjson_obj_iter_next(&it))
				if (!yyjson_obj_getn(current, yyjson_get_str(key), yyjson_get_len(key))) mark(key);
			return change;
		}

		bool restorable(Stock const& stock)
		{
			// The compact profile can be omitted for a large pending queue. The
			// inventory document is independently complete; native counts are not.
			return stock.http || (stock.equipment && stock.profile);
		}

		struct CachedPlayer
		{
			Pin pin;
			std::shared_ptr<std::string const> sources;
			unsigned retries{};
		};

		struct InventoryCache
		{
			std::string path;
			std::mutex gate;
			bool finalized{};

			Result<std::optional<std::string>> read() const
			{
				struct stat st{};
				if (::lstat((path + ".failed").c_str(), &st) == 0 || errno != ENOENT)
					return fail(Errc::io, "uncommitted player inventory");
				return read_snapshot(path, max_inventory_file);
			}

			// Shutdown must submit its last save before Jobs stops delivering callbacks.
			// A slower earlier save must not replace it after it has committed.
			Result<bool> write(std::string const& bytes, bool last)
			{
				std::lock_guard lock(gate);
				if (finalized) return true;
				finalized = last;
				// An older file may belong to another account. Remember a failed
				// replacement across restarts when the directory is still writable.
				auto marker = path + ".failed";
				if (bytes.empty() || !replace_cache(path, bytes))
				{
					replace_cache(marker, "1");
					return fail(bytes.empty() ? Errc::decode : Errc::io, "save player inventory");
				}
				if (::unlink(marker.c_str()) != 0 && errno != ENOENT)
					return fail(Errc::io, "clear player inventory failure");
				return true;
			}
		};

		Result<CachedPlayer> restore_player(std::optional<std::string> const& bytes, Cursor mark)
		{
			if (!bytes) return CachedPlayer{};
			auto saved = decode_inventory(*bytes);
			Observation copy;
			if (!saved || saved->observed_at_ms > wall_time() ||
				!copy.accept(std::move(saved->stock), mark, saved->observed_at_ms))
				return fail(Errc::decode, "invalid saved inventory");

			// Validate the entire pair before publishing even its compact projections.
			auto& stock = *copy.published;
			auto sources = player::archive::sanitize(saved->sources);
			if ((stock.http && stock.http->packed().empty()) || (stock.native && stock.native->packed().empty()) ||
				(!saved->sources.empty() && sources.empty()))
				return fail(Errc::decode, "invalid saved player sources");
			return CachedPlayer{copy.published, std::make_shared<std::string const>(std::move(sources))};
		}

		// Retain the two independently versioned source documents, not an expanded
		// query tree. Epochs and delivery cursors are local to the new daemon.
		std::string serialize(Stock const& stock, std::shared_ptr<std::string const> const& sources)
		{
			SavedInventory snapshot{stock.observed_at_ms, {1, 0, false, {}, 1}};
			if (sources) snapshot.sources = *sources;
			auto& out = snapshot.stock;
			auto save = [](auto const& source, std::string& target)
			{
				if (!source) return true;
				target = source->packed();
				return !target.empty();
			};
			if (!save(stock.http, out.inventory_source) || !save(stock.native, out.native_source)) return {};
			if (stock.instances)
			{
				out.has_instances = true;
				out.instances.reserve(stock.instances->rows.size());
				for (auto& [_, row] : stock.instances->rows) out.instances.push_back(row);
			}
			if (stock.profile) out.profile = *stock.profile;
			out.counts.reserve(stock.counts.size());
			for (auto& [id, n] : stock.counts) out.counts.emplace_back(id, n);
			if (stock.equipment)
			{
				out.equipment.reserve(stock.equipment->size());
				for (auto& [id, e] : *stock.equipment)
					out.equipment.emplace_back(id, e.owned, e.xp, e.subsumed, e.incarnon, e.shards);
			}
			if (stock.upgrades)
			{
				out.has_upgrades = true;
				out.upgrades.reserve(stock.upgrades->rows.size());
				for (auto& [_, row] : stock.upgrades->rows) out.upgrades.push_back(row);
			}
			return encode_inventory(snapshot);
		}
	} // namespace

	struct Projections::State
	{
		uv_loop_t* loop{};
		Jobs* jobs{};
		Reads* reads{};
		RecipeSource* recipes{};
		Send send;
		Cursor cursor;
		Observation observation;
		std::shared_ptr<InventoryCache> cache = std::make_shared<InventoryCache>();
		std::function<void()> changed;
		std::function<void(char const*)> warn;
		Pin restored;
		CachedPlayer pending;
		std::shared_ptr<std::string const> sources;
		std::uint64_t save_after{};
		std::uint64_t player_revision = 1;
		std::uint64_t updated_at{}, hud_revision{};
		std::string source{"initial"}, hud_source{"initial"};
		std::map<std::uint64_t, WatchPlayer> watchers;
		enum class Restore
		{
			idle,
			pending,
			ready,
			failed
		};
		Restore restore{};
		bool game{}, desktop{}, io{}, save_failed{};
		std::uint64_t demand{}, last_request{}, retry_after{};
		std::map<std::uint64_t, Cursor> waiting;
		std::shared_ptr<Page const> page;
		std::uint64_t last_use{}, refresh{}, generation{}, catalog_revision{}, observation_revision{1};
		bool stopping{};
		std::optional<compute::Submission> running;

		void publish_player()
		{
			if (stopping || restore == Restore::pending) return;
			using enum WatchPlayer::View;
			for (auto it = watchers.begin(); it != watchers.end();)
			{
				auto [id, watch] = *it;
				if (restore == Restore::failed && watch.view == full)
				{
					it = watchers.erase(it);
					send(id, std::unexpected(Fault::storage));
					continue;
				}
				auto applied = watch.applied;
				auto latest = watch.view == hud ? hud_revision : player_revision;
				if (applied.epoch == cursor.epoch && applied.revision >= latest)
				{
					++it;
					continue;
				}
				it = watchers.erase(it);
				DatasetPage page{{cursor.epoch, player_revision}, {"source", "updated_at"}, {}, 1};
				auto& row = page.rows.emplace_back();
				row.emplace_back(watch.view == hud ? hud_source : source);
				if (updated_at) row.emplace_back(updated_at);
				else row.emplace_back();
				if (watch.view == metadata)
				{
					send(id, Reads::encode(std::move(page)));
					continue;
				}
				compute::Graph graph;
				auto data = graph.produce(
					[page = std::move(page), view = watch.view, stock = game ? observation.published : restored,
						aux = sources](compute::Team& team) mutable -> Answer
					{
						return player_projection(team, std::move(page), view, stock.get(),
							aux ? std::string_view(*aux) : std::string_view{});
					});
				reads->submit(id, std::move(graph), data);
			}
		}

		void advance(SourceChange change, std::uint64_t at)
		{
			++player_revision;
			source = std::move(change.name);
			updated_at = at;
			if (change.hud)
			{
				hud_revision = player_revision;
				hud_source = source;
			}
			publish_player();
		}

		void queue_save(bool source_only)
		{
			// Pair at publication, not disconnect: a count-only report cannot
			// replace this pair or bind a later account to an earlier inventory.
			auto const& current = observation.published;
			if (!current || !restorable(*current)) return;
			if (!source_only) save_after = 0;
			else if (!pending.pin) save_after = uv_now(loop) + 1000;
			pending = {current, sources};
			cache_work();
		}

		void failed_save(CachedPlayer const& save, std::uint64_t lease, bool retryable)
		{
			save_failed = true;
			if (stopping || !retryable || pending.pin || (game && lease != demand) || save.retries >= 2) return;
			pending = save;
			++pending.retries;
			save_after = uv_now(loop) + (game ? 5000 : 1000);
		}

		void finish_restore(Result<CachedPlayer> data)
		{
			restore = data ? Restore::ready : Restore::failed;
			if (!data) retry_after = uv_now(loop) + 1000;
			else if (data->pin)
			{
				restored = std::move(data->pin);
				sources = std::move(data->sources);
				++cursor.revision;
				advance({"restore", true}, restored->observed_at_ms);
			}
			if (!restored) publish_player();
			changed();
			pump();
		}

		// A disconnect cannot read yesterday's file ahead of today's write.
		void cache_work()
		{
			if (!stopping && io) return;
			if (pending.pin && (stopping || save_after <= uv_now(loop)))
			{
				auto save = std::exchange(pending, {});
				compute::Graph graph;
				auto bytes = graph.produce(
					[save](compute::Team&) -> Result<std::string> { return serialize(*save.pin, save.sources); });
				auto write = graph.blocking(
					[file = cache, last = stopping](std::stop_token, std::string const& bytes) -> Result<bool>
					{ return file->write(bytes, last); }, bytes);
				auto job = jobs->submit(std::move(graph), write,
					[this, save, lease = demand](Result<bool> saved)
					{
						io = false;
						if (!saved)
						{
							warn("Unable to cache player inventory");
							failed_save(save, lease, saved.error().code != Errc::decode);
						}
						else if (std::exchange(save_failed, false) && restore == Restore::failed)
							restore = Restore::pending;
						cache_work();
					});
				if (job)
				{
					io = true;
					return;
				}
				warn("Unable to schedule inventory save");
				failed_save(save, demand, true);
			}
			if (stopping || restore != Restore::pending || game) return;
			// The pending pair is write-only. Release blocked readers with an
			// error until a successful replacement can be decoded normally.
			if (save_failed) return finish_restore(fail(Errc::io, "uncommitted player inventory"));
			if (pending.pin) return;
			compute::Graph graph;
			auto bytes = graph.blocking([file = cache](std::stop_token) { return file->read(); });
			auto data =
				graph.produce([mark = Cursor{cursor.epoch, observation_revision}](compute::Team&,
								  std::optional<std::string> const& bytes) { return restore_player(bytes, mark); },
					bytes);
			auto job = jobs->submit(std::move(graph), data,
				[this, token = demand](Result<CachedPlayer> data)
				{
					io = false;
					if (stopping) return;
					if (token != demand) return cache_work();
					finish_restore(std::move(data));
				});
			if (job) io = true;
			else finish_restore(std::unexpected(job.error()));
		}

		void reject(Fault failure)
		{
			auto failed = std::exchange(waiting, {});
			for (auto [id, _] : failed) send(id, std::unexpected(failure));
		}

		void cancel_unused()
		{
			if (!waiting.empty()) return;
			if (running) running->stop.request_stop();
		}

		void pump()
		{
			if (running || stopping || waiting.empty() || restore == Restore::pending) return;
			if (restore == Restore::failed) return reject(Fault::storage);
			last_use = uv_now(loop);
			if (page && page->cursor == cursor)
			{
				for (auto it = waiting.begin(); it != waiting.end();)
				{
					auto [peer, applied] = *it;
					if (applied == cursor)
					{
						++it;
						continue;
					}
					it = waiting.erase(it);
					send(peer, page->delta && applied == page->base ? page->delta : page->baseline);
				}
				return;
			}
			compute::Graph graph;
			auto source = recipes->acquire(graph);
			auto output = graph.produce(
				[mark = cursor, stock = game ? observation.published : restored, base = page, prior = catalog_revision](
					compute::Team& team, Catalog const& source)
				{
					auto next = mark;
					if (prior && prior != source->revision) ++next.revision;
					return project(source, next, stock, base.get(), team);
				},
				source);
			auto job = jobs->submit(std::move(graph), output,
				[this, mark = cursor, source_generation = generation](Result<Page> data)
				{
					running.reset();
					if (!waiting.empty())
					{
						if (mark != cursor || source_generation != generation) return pump();
						if (data)
						{
							cursor = data->cursor;
							catalog_revision = data->catalog->revision;
							refresh = uv_now(loop) + 86400000;
							page = std::make_shared<Page const>(std::move(*data));
						}
						else if (data.error().code != Errc::cancelled) reject(Fault::storage);
					}
					pump();
				});
			if (!job) return reject(Fault::busy);
			running = std::move(*job);
		}
	};

	Projections::Projections() = default;
	Projections::~Projections() = default;

	void Projections::start(uv_loop_t& loop, Jobs& jobs, Reads& reads, RecipeSource& recipes, std::uint64_t epoch,
		Send send, std::string path, std::function<void()> changed, std::function<void(char const*)> warn)
	{
		auto s = std::make_unique<State>();
		s->recipes = &recipes;
		s->cursor = {epoch, 1};
		s->send = std::move(send);
		s->loop = &loop;
		s->jobs = &jobs;
		s->reads = &reads;
		s->cache->path = std::move(path);
		s->changed = std::move(changed);
		s->warn = std::move(warn);
		state_ = std::move(s);
	}

	void Projections::stop()
	{
		if (!state_) return;
		state_->stopping = true;
		state_->cache_work();
		state_->waiting.clear();
		state_->watchers.clear();
		state_->cancel_unused();
		state_->pump();
	}

	void Projections::watch(std::uint64_t peer, Cursor applied)
	{
		request_inventory();
		state_->waiting.emplace(peer, applied);
		state_->pump();
	}

	void Projections::watch(std::uint64_t peer, WatchPlayer watch)
	{
		request_inventory();
		state_->watchers.emplace(peer, watch);
		state_->publish_player();
	}

	std::expected<StockReceipt, Fault> Projections::observe(ObserveStock update)
	{
		auto& s = *state_;
		auto result = s.observation.accept(std::move(update), {s.cursor.epoch, s.observation_revision + 1});
		if (result && result->published)
		{
			++s.observation_revision;
			++s.cursor.revision;
			auto& fresh = s.observation.published;
			s.advance({"inventory"}, fresh->observed_at_ms);
			s.queue_save(false);
			s.pump();
		}
		return result;
	}

	void Projections::sources(std::string json)
	{
		auto& s = *state_;
		auto clean = player::archive::sanitize(json);
		if (clean.empty() || (s.sources && *s.sources == clean)) return;
		auto change = changed_sources(s.sources ? std::string_view(*s.sources) : std::string_view{}, clean);
		if (change.name.empty()) return;
		s.sources = std::make_shared<std::string const>(std::move(clean));
		s.queue_save(true);
		s.advance(std::move(change), wall_time());
	}

	Projections::Sources Projections::sources() const
	{
		return {{state_->cursor.epoch, state_->player_revision}, state_->sources};
	}

	std::shared_ptr<Stock const> Projections::stock() const
	{
		return state_->observation.published;
	}

	void Projections::demand(bool game, bool desktop)
	{
		auto& s = *state_;
		if (s.stopping) return;
		s.desktop = desktop;
		if (s.game != game)
		{
			s.game = game;
			++s.demand;
			if (game)
			{
				bool invalidate = s.restore != State::Restore::idle;
				bool clear = bool(s.restored);
				if (clear) ++s.cursor.revision;
				s.restored.reset();
				s.sources.reset();
				s.restore = State::Restore::idle;
				if (clear) s.advance({"clear", true}, wall_time());
				else s.publish_player();
				if (invalidate) s.changed();
				s.pump();
			}
		}
		if (!game && (desktop || !s.waiting.empty())) request_inventory();
	}

	void Projections::request_inventory()
	{
		auto& s = *state_;
		if (s.game || s.stopping) return;
		s.last_request = uv_now(s.loop);
		// Retry a failed read on fresh demand, never on a background timer.
		// A failed write instead requires a committed replacement.
		if (s.restore != State::Restore::idle &&
			(s.restore != State::Restore::failed || s.save_failed || s.last_request < s.retry_after))
			return;
		s.restore = State::Restore::pending;
		s.cache_work();
	}

	bool Projections::restoring() const
	{
		return state_->restore == State::Restore::pending;
	}

	bool Projections::storage_failed() const
	{
		return state_->restore == State::Restore::failed;
	}

	std::shared_ptr<Stock const> Projections::inventory() const
	{
		return state_->game ? stock() : state_->restored;
	}

	void Projections::cancel(std::uint64_t peer)
	{
		state_->watchers.erase(peer);
		if (state_->waiting.erase(peer)) state_->cancel_unused();
	}

	void Projections::withdraw()
	{
		auto& s = *state_;
		if (s.stopping) return;
		bool changed = bool(s.observation.published);
		s.save_after = 0;
		if (s.pending.pin) s.cache_work();
		s.sources.reset();
		s.observation = {};
		s.advance({"clear", true}, wall_time());
		if (changed)
		{
			++s.observation_revision;
			++s.cursor.revision;
			demand(false, s.desktop);
			s.changed();
			s.pump();
		}
		else demand(false, s.desktop);
	}

	void Projections::recipes_changed()
	{
		++state_->generation;
		state_->page.reset();
		state_->pump();
	}

	void Projections::expire()
	{
		auto& s = *state_;
		auto now = uv_now(s.loop);
		if (s.pending.pin && now >= s.save_after) s.cache_work();
		if (!s.desktop && s.waiting.empty() && s.watchers.empty() && s.restore == State::Restore::ready &&
			now - s.last_request >= 60000)
		{
			s.restored.reset();
			s.sources.reset();
			s.restore = State::Restore::idle;
		}
		if (s.running || !s.page) return;
		if (now >= s.refresh || (s.waiting.empty() && now - s.last_use >= 5000))
		{
			s.page.reset();
			s.pump();
		}
	}
} // namespace retinue::service
