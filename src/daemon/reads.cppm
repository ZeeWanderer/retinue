module;
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>

export module retinue.daemon.reads;
import retinue.operations;
import retinue.compute;
import retinue.daemon.jobs;

export namespace retinue::service
{
	using Payload = std::shared_ptr<std::string const>;
	using Delivery = std::expected<Payload, Fault>;
	using Publish = std::function<void(std::uint64_t, Answer)>;
	using PublishPage = std::function<void(std::uint64_t, Delivery)>;

	// One-shot projections are cancellable independently of any source refresh.
	// Dropping a reader revokes publication but does not discard its input pins
	// until the graph has acknowledged cancellation.
	class Reads
	{
		using Ticket = std::uint64_t;
		using Current = std::move_only_function<bool()>;
		Jobs& jobs_;
		PublishPage send_;
		std::map<Ticket, compute::Submission> active_;
		unsigned running_{};

	public:
		Reads(Jobs& jobs, PublishPage send) : jobs_(jobs), send_(std::move(send)) {}
		static Delivery encode(Answer const& value)
		{
			if (!value) return std::unexpected(value.error());
			auto bytes = response_body(value);
			if (bytes.empty()) return std::unexpected(Fault::invalid);
			return std::make_shared<std::string const>(std::move(bytes));
		}
		void publish(Ticket id, Delivery value)
		{
			send_(id, std::move(value));
		}
		void submit(Ticket id, compute::Graph graph, compute::Product<Answer> value, Current current = {})
		{
			if (running_ >= 8) return send_(id, std::unexpected(Fault::busy));
			auto payload = graph.produce([](compute::Team&, Answer const& answer) { return encode(answer); }, value);
			auto job = jobs_.submit(std::move(graph), payload,
				[this, id, current = std::move(current)](Result<Delivery> data) mutable
				{
					--running_;
					if (!active_.erase(id)) return;
					if (current && !current()) return send_(id, std::unexpected(Fault::conflict));
					if (!data) return send_(id, std::unexpected(Fault::provider));
					send_(id, std::move(*data));
				});
			if (!job) return send_(id, std::unexpected(Fault::busy));
			++running_;
			active_.emplace(id, std::move(*job));
		}
		void cancel(Ticket id)
		{
			if (auto node = active_.extract(id)) node.mapped().stop.request_stop();
		}
		void stop()
		{
			for (auto& [_, job] : active_) job.stop.request_stop();
			active_.clear();
		}
	};
} // namespace retinue::service
