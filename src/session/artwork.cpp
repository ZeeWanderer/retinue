module;
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.artwork;
import retinue.session.service;

namespace retinue::session
{
	using namespace std::chrono_literals;
	namespace
	{
		using Clock = Poll::Clock;
		using Key = std::pair<service::ImageSource, std::string>;
		using Dirty = std::shared_ptr<std::atomic_bool>;
		constexpr unsigned max_fetches = 8;

		struct Source
		{
			enum class Retry
			{
				none,
				awaiting,
				ready
			};
			std::map<unsigned, std::weak_ptr<PictureSlot const>> variants;
			std::weak_ptr<ui::ImageProvider const> resource;
			std::optional<service::ImageObject> object;
			Read query;
			Clock::time_point due{};
			bool refresh{};
			Retry retry{};

			void rebase()
			{
				query.cancel();
				due = {};
				refresh = object.has_value();
				retry = refresh ? Retry::awaiting : Retry::none;
			}
		};
	} // namespace

	struct Artwork::State
	{
		struct Resource final : ui::ImageProvider
		{
			std::weak_ptr<State> store;
			Key key;

			Lease resolve(unsigned edge) const override
			{
				auto state = store.lock();
				if (!state) return {};
				auto& weak = state->sources[key].variants[edge];
				if (auto pin = weak.lock()) return pin;
				Lease pin(new PictureSlot(nullptr),
					[signal = state->changed](PictureSlot const* slot)
					{
						delete slot;
						*signal = true;
					});
				weak = pin;
				*state->changed = true;
				return pin;
			}
		};

		std::unique_ptr<Pictures> pictures;
		std::map<Key, Source> sources;
		Dirty changed = std::make_shared<std::atomic_bool>(false);
		std::uint64_t epoch{};
		std::optional<Clock::time_point> due;
		std::vector<Source*> running;

		Status bind()
		{
			std::vector<PictureRequest> next;
			for (auto& [key, source] : sources)
			{
				if (!source.object) continue;
				auto& object = *source.object;
				bool retry = source.retry == Source::Retry::ready;
				if (retry) source.retry = Source::Retry::none;
				for (auto& [edge, weak] : source.variants)
					if (auto pin = weak.lock())
						next.emplace_back(object.digest, object.path, object.size, *pin, edge,
							service::ReadImage{key.first, key.second}, retry);
			}
			return pictures->demand(next);
		}

		Status update(Clock::time_point now)
		{
			bool changed_set = changed->exchange(false);
			bool rebind = changed_set;
			for (auto* source : running)
			{
				auto reply = source->query.take(now);
				if (reply && !*reply) continue;
				changed_set = true;
				auto* object = reply && **reply ? std::get_if<service::ImageObject>(&***reply) : nullptr;
				if (!object)
				{
					source->due = now + 30s;
					continue;
				}
				// Consume an explicit retry only after re-resolution, not when
				// re-binding the old pins or polling a stale source.
				if (source->retry == Source::Retry::awaiting) source->retry = Source::Retry::ready;
				rebind |= source->retry == Source::Retry::ready || !source->object ||
				          source->object->digest != object->digest;
				// Publish a warm disk hit immediately. Only refresh it while the
				// view still wants this source, and never loop on a stale reply.
				source->due = object->stale ? (source->refresh ? now + 60s : now) : Clock::time_point::max();
				source->refresh = object->stale;
				source->object = std::move(*object);
			}
			if (!changed_set && (!due || now < *due)) return {};
			running.clear();
			due.reset();
			for (auto it = sources.begin(); it != sources.end();)
			{
				auto& source = it->second;
				std::erase_if(source.variants, [](auto& v) { return v.second.expired(); });
				if (source.variants.empty())
				{
					it = sources.erase(it);
					continue;
				}
				if (source.query.pending()) running.push_back(&source);
				++it;
			}
			if (epoch)
			{
				for (auto& [key, source] : sources)
				{
					if (running.size() == max_fetches) break;
					if (source.query.pending() || source.due == Clock::time_point::max()) continue;
					if (source.due <= now)
					{
						service::ReadImage read{key.first, key.second, source.refresh};
						if (source.query.start(std::move(read), now + 30s))
						{
							running.push_back(&source);
							continue;
						}
						source.due = now + 5s;
					}
					if (!due || source.due < *due) due = source.due;
				}
			}
			return rebind ? bind() : Status{};
		}
	};

	Artwork::Artwork(std::shared_ptr<State> state) : state_(std::move(state)) {}
	Artwork::~Artwork() = default;
	Result<std::unique_ptr<Artwork>> Artwork::open(
		compute::Executor& executor, Pictures::Report handler, std::string thumbnail_directory)
	{
		auto pictures = Pictures::open(executor, handler, std::move(thumbnail_directory));
		if (!pictures) return std::unexpected(pictures.error());
		auto state = std::make_shared<State>();
		state->pictures = std::move(*pictures);
		return std::unique_ptr<Artwork>(new Artwork(std::move(state)));
	}
	ui::ImageResource Artwork::resource(service::ImageSource provider, std::string name)
	{
		if (name.empty()) return {};
		Key key{provider, std::move(name)};
		auto& weak = state_->sources[key].resource;
		if (auto existing = weak.lock()) return existing;
		auto result = std::make_shared<State::Resource>();
		result->store = state_;
		result->key = std::move(key);
		weak = result;
		*state_->changed = true;
		return result;
	}
	Status Artwork::advance(Clock::time_point now, std::uint64_t epoch)
	{
		auto& s = *state_;
		if (std::exchange(s.epoch, epoch) != epoch) refresh();
		if (auto ok = s.update(now); !ok) return ok;
		return s.pictures->advance();
	}
	void Artwork::watch(Poll& poll) const
	{
		auto& s = *state_;
		if (*s.changed) poll.wake_at({});
		auto until = s.due;
		for (auto* source : s.running) source->query.watch(poll, until);
		if (until) poll.wake_at(*until);
		s.pictures->watch(poll);
	}
	std::size_t Artwork::bytes() const
	{
		return state_->pictures->bytes();
	}
	bool Artwork::pending() const
	{
		return *state_->changed || !state_->running.empty() || state_->pictures->busy();
	}
	void Artwork::refresh()
	{
		state_->running.clear();
		for (auto& [_, source] : state_->sources) source.rebase();
		*state_->changed = true;
	}
	service::ReportArtwork Artwork::take_outcomes()
	{
		return state_->pictures->take_outcomes();
	}
} // namespace retinue::session
