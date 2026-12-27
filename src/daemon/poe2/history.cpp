module;
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <sys/stat.h>

module retinue.daemon.poe2.service;
import retinue.compute;
import retinue.daemon.files;
import retinue.operations;

namespace retinue::service::exile
{
	void Player::tick(std::uint64_t now)
	{
		if (save_ != Save::scheduled || now < next_save_) return;
		next_save_ = now + 10000;
		checkpoint();
	}

	void Player::checkpoint()
	{
		if (!pending_)
		{
			if (save_ != Save::scheduled) return;
			// Only observation evidence crosses a lease boundary. In particular, do
			// not retain rate windows or the identity used to select a trade league.
			auto out = std::make_shared<ExileSession>();
			out->historical = true;
			out->cursor = state_.cursor;
			out->latest = state_.latest;
			out->events.reserve(events_.size());
			for (auto& event : events_) out->events.push_back(event.data);
			pending_ = std::move(out);
		}
		save_ = Save::ready;
		history_work();
	}

	void Player::stop(std::move_only_function<void()> drained)
	{
		waiting_.clear();
		readers_.clear();
		checkpoint();
		drained_ = std::move(drained);
		history_work();
	}

	void Player::finish_history(std::optional<ExileSession> saved, bool failed)
	{
		for (auto [id, events] : std::exchange(readers_, {}))
		{
			if (failed) publish_(id, std::unexpected(Fault::storage));
			else if (!saved) publish_(id, state_);
			else
			{
				auto reply = *saved;
				reply.cursor = state_.cursor;
				if (!events) reply.events.clear();
				publish_(id, std::move(reply));
			}
		}
	}

	void Player::history_work()
	{
		// One in-flight job and one replaceable successor. Reads queue behind
		// the final write, so a fresh terminal cannot race a disconnect.
		if (io_) return;
		if (save_ == Save::ready)
		{
			// Consume one request, not the evidence. Failure alone never queues a retry.
			save_ = Save::idle;
			compute::Graph graph;
			auto bytes = graph.produce(
				[data = pending_](compute::Team&) -> Result<std::string> { return encode_history(*data); });
			auto write = graph.blocking([path = path_](std::stop_token stop, std::string const& data) -> Result<bool>
				{ return !stop.stop_requested() && !data.empty() && replace_cache(path, data); }, bytes);
			if (jobs_->submit(std::move(graph), write,
					[this, data = pending_](Result<bool> saved)
					{
						io_ = false;
						if (!saved || !*saved) std::fputs("PoE2: unable to cache observation history\n", stderr);
						else if (pending_ == data)
						{
							// A flush requested during this write is already satisfied.
							pending_.reset();
							save_ = Save::idle;
						}
						history_work();
					}))
			{
				io_ = true;
				return;
			}
			std::fputs("PoE2: unable to schedule observation history save\n", stderr);
		}
		if (drained_)
		{
			auto done = std::move(drained_);
			return done();
		}
		if (readers_.empty()) return;
		if (pending_) return finish_history({}, true);
		compute::Graph graph;
		auto bytes = graph.blocking(
			[path = path_](std::stop_token) -> Result<std::string>
			{
				auto data = read_regular(path, max_reply);
				struct stat st{};
				if (data.empty() && (!::lstat(path.c_str(), &st) || errno != ENOENT))
					return fail(Errc::io, "unreadable PoE2 observation history");
				return data;
			});
		auto restore = graph.produce(
			[](compute::Team&, std::string const& bytes) -> Result<std::optional<ExileSession>>
			{
				if (bytes.empty()) return std::nullopt;
				auto saved = decode_history(bytes);
				if (!saved) return fail(Errc::decode, "invalid PoE2 observation history");
				return saved;
			},
			bytes);
		if (jobs_->submit(std::move(graph), restore,
				[this, cursor = state_.cursor](Result<std::optional<ExileSession>> saved)
				{
					io_ = false;
					// A new attach has already answered the original readers.
					if (cursor == state_.cursor)
					{
						if (saved) finish_history(std::move(*saved), false);
						else finish_history({}, true);
					}
					history_work();
				}))
			io_ = true;
		else finish_history({}, true);
	}
} // namespace retinue::service::exile
