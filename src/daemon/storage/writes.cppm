module;
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <stop_token>
#include <utility>
#include <variant>
#include <vector>

export module retinue.daemon.storage.writes;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.operations;
import retinue.daemon.storage.store;

export namespace retinue::service
{
	// This queue owns accepted database operations, not their reply addresses.
	// Work remains ordered across disconnects and the generation drain barrier.
	class Writes
	{
		using Work = std::move_only_function<Answer(Store&)>;
		using Acquisitions = std::vector<ResolutionIssue>;
		using Publish = std::move_only_function<void(Answer)>;
		struct Entry
		{
			std::variant<Work, Acquisitions> work;
			Publish publish;
		};
		Store& store_;
		Jobs& jobs_;
		std::deque<Entry> pending_;
		bool running_{}, draining_{}, acquisition_fault_{};

		void enqueue(Entry entry)
		{
			if (draining_ || pending_.size() >= 32) return entry.publish(std::unexpected(Fault::busy));
			pending_.push_back(std::move(entry));
			pump();
		}

		void pump()
		{
			if (running_) return;
			while (!pending_.empty())
			{
				auto& entry = pending_.front();
				compute::Graph graph;
				auto receipt = graph.blocking(
					[this, work = std::move(entry.work)](std::stop_token) mutable
					{
						if (auto* batch = std::get_if<Acquisitions>(&work)) return store_.artwork(*batch);
						return std::get<Work>(work)(store_);
					});
				auto submitted = jobs_.submit(std::move(graph), receipt,
					[this](Result<Answer> result)
					{
						auto publish = std::move(pending_.front().publish);
						pending_.pop_front();
						publish(result ? std::move(*result) : Answer(std::unexpected(Fault::storage)));
						running_ = false;
						pump();
					});
				if (submitted)
				{
					running_ = true;
					return;
				}
				auto publish = std::move(entry.publish);
				pending_.pop_front();
				publish(std::unexpected(Fault::busy));
			}
			if (draining_) jobs_.stop();
		}

	public:
		Writes(Store& store, Jobs& jobs) : store_(store), jobs_(jobs) {}

		void accept(Work work, Publish publish)
		{
			enqueue({std::move(work), std::move(publish)});
		}
		// Only merge adjacent outcomes still owned by the reactor. An edit or
		// diagnostic read in between is an ordering boundary, even during a burst.
		void acquired(ResolutionIssue issue)
		{
			if (!draining_ && pending_.size() > unsigned(running_))
			{
				auto* tail = std::get_if<Acquisitions>(&pending_.back().work);
				if (tail && tail->size() < ReportArtwork::limit)
				{
					tail->push_back(std::move(issue));
					return;
				}
			}
			Acquisitions batch;
			batch.push_back(std::move(issue));
			enqueue({std::move(batch), [this](Answer saved)
				{
					if (!saved) acquisition_fault_ = true;
				}});
		}
		bool acquisition_fault() const
		{
			return acquisition_fault_;
		}
		bool idle() const
		{
			return !running_ && pending_.empty();
		}
		void drain()
		{
			draining_ = true;
			pump();
		}
	};
} // namespace retinue::service
