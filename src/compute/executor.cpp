module;

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <stop_token>
#include <utility>
#include <vector>
#include <taskflow/taskflow.hpp>

module retinue.compute;

namespace retinue::compute
{

	namespace detail
	{

		Storage::Storage()
			: generation(
				  []
				  {
					  static std::atomic<std::uint64_t> next{1};
					  return next.fetch_add(1, std::memory_order_relaxed);
				  }())
		{
		}

		Storage::~Storage()
		{
			while (last)
			{
				auto* p = last;
				last = p->previous;
				p->destroy(p);
			}
		}

		// Inputs are values, not jobs. Only traverse reachable producers. Postorder
		// guarantees every producer has a batch before its first consumer is lowered.
		struct Plan
		{
			std::pmr::vector<Node*> batches;
			std::size_t live = 0;
			bool external = false;
			bool blocking = false;

			Plan(Node* root, std::pmr::memory_resource* arena) : batches(arena)
			{
				struct Visit
				{
					Node* node;
					std::size_t cursor = 0;
				};
				std::pmr::vector<Visit> stack(arena);
				std::pmr::vector<Node*> order(arena);
				stack.push_back({root});
				root->needed = true;
				while (!stack.empty())
				{
					auto& [node, cursor] = stack.back();
					if (cursor < node->inputs.size())
					{
						auto* source = node->inputs[cursor++];
						++source->consumers;
						if (!std::exchange(source->needed, true)) stack.push_back({source});
					}
					else
					{
						++live;
						if (node->run) order.push_back(node);
						stack.pop_back();
					}
				}
				for (auto* node : order)
				{
					Node* prior = nullptr;
					for (auto* source : node->inputs)
					{
						if (!source->run) continue;
						if (prior || source->consumers != 1)
						{
							prior = nullptr;
							break;
						}
						prior = source;
					}
					external |= node->issue != nullptr;
					blocking |= node->blocking;
					if (prior && !node->issue)
					{
						node->batch = prior->batch;
						prior->next = node;
					}
					else
					{
						node->batch = batches.size();
						batches.push_back(node);
					}
				}
			}

			template <class F>
			void connect(tf::Taskflow& flow, F execute, tf::Executor& executor, std::stop_token stop,
				tf::Executor* io = nullptr) const
			{
				std::pmr::vector<tf::Task> tasks(batches.get_allocator().resource());
				tasks.reserve(batches.size());
				for (auto* first : batches)
				{
					auto task = flow.emplace([execute, first](tf::Runtime& rt) { execute(first, rt); });
					auto entry = task;
					if (first->issue)
					{
						// Acquire before issuing so even synchronous completion cannot
						// lose a signal. A parked consumer occupies no executor thread.
						auto gate = std::make_shared<tf::Semaphore>(1);
						auto issue = [first, gate, stop, &executor]
						{
							first->issue(*first, stop,
								[gate, &executor]
								{
									tf::Taskflow signal;
									signal.emplace([gate] {}).release(*gate);
									executor.run(std::move(signal));
								});
						};
						// Taskflow borrows the semaphore. Keep the original in the
						// graph even if the blocking job signals before this task exits.
						if (first->blocking)
							entry = flow.emplace([io, issue = std::move(issue)] { io->silent_async(issue); });
						else entry = flow.emplace(std::move(issue));
						entry.acquire(*gate).precede(task);
						task.acquire(*gate);
					}
					for (auto* source : first->inputs)
						if (source->run) tasks[source->batch].precede(entry);
					tasks.push_back(task);
				}
			}
		};

		struct Run
		{
			std::unique_ptr<Storage> storage;
			std::move_only_function<void(Status) noexcept> complete;
			std::stop_source stop;
			std::atomic_flag failed{};
			Status result;

			void execute(Node* node, Team& team) noexcept
			{
				for (; node && !team.cancelled(); node = node->next)
				{
					if (auto status = node->run(*node, team); !status)
					{
						// Only the first failure writes. Completion reads after the graph join.
						if (!failed.test_and_set(std::memory_order_relaxed)) result = status;
						stop.request_stop();
						break;
					}
				}
			}
		};

	} // namespace detail

	struct Executor::Pool
	{
		Pool(unsigned workers, unsigned limit) : blocking_workers(limit), executor(workers) {}
		std::once_flag start;
		unsigned blocking_workers;
		// Drain the originating graphs before destroying the blocking team.
		std::unique_ptr<tf::Executor> io;
		tf::Executor executor;

		tf::Executor* blocking()
		{
			std::call_once(start, [this] { io = std::make_unique<tf::Executor>(blocking_workers); });
			return io.get();
		}
	};

	Executor::Executor(unsigned workers, unsigned blocking_workers)
	{
		pool_ = std::make_unique<Pool>(std::max(1u, workers), std::max(1u, blocking_workers));
	}

	Executor::~Executor() = default;
	unsigned Executor::size() const noexcept
	{
		return pool_->executor.num_workers();
	}

	void Team::fork(unsigned count, void const* state, void (*body)(void const*, unsigned) noexcept) const noexcept
	{
		if (!count) return;
		auto& rt = *static_cast<tf::Runtime*>(runtime_);
		auto const lanes = std::min(width_, count);
		auto part = [=](unsigned index) noexcept
		{
			for (std::uint64_t i = index; i < count; i += lanes) body(state, unsigned(i));
		};
		for (unsigned i = 1; i < lanes; ++i) rt.silent_async([=] { part(i); });
		part(0);
		if (lanes > 1) rt.corun();
	}

	Status Team::resolve(detail::Storage& storage, detail::Node* root) const
	{
		if (cancelled()) return fail(Errc::cancelled, "nested demand");
		detail::Plan plan(root, &storage.arena);
		if (plan.external) return fail(Errc::invalid, "external product requires asynchronous submission");
		if (plan.batches.empty()) return {};
		if (plan.batches.size() == 1)
		{
			Team caller(runtime_, width_, stop_);
			for (auto* node = plan.batches.front(); node; node = node->next)
			{
				if (cancelled()) return fail(Errc::cancelled, "nested demand");
				if (auto status = node->run(*node, caller); !status) return status;
			}
			return {};
		}
		detail::Run run;
		std::stop_callback cancel(stop_, [&]() noexcept { run.stop.request_stop(); });
		tf::Taskflow flow;
		plan.connect(
			flow,
			[&](detail::Node* first, tf::Runtime& rt)
			{
				Team team(&rt, width_, run.stop.get_token());
				run.execute(first, team);
			},
			static_cast<tf::Runtime*>(runtime_)->executor(), run.stop.get_token());
		static_cast<tf::Runtime*>(runtime_)->executor().corun(flow);
		if (!run.result) return run.result;
		if (cancelled()) return fail(Errc::cancelled, "nested demand");
		return {};
	}

	Submission Executor::submit(std::unique_ptr<detail::Storage> storage, detail::Node* root, Completion done)
	{
		auto run = std::make_shared<detail::Run>();
		run->storage = std::move(storage);
		run->complete = std::move(done);
		detail::Plan plan(root, &run->storage->arena);
		Submission receipt{run->stop, plan.live, plan.batches.size()};
		auto finish = [run]() noexcept
		{
			if (run->result && run->stop.stop_requested()) run->result = fail(Errc::cancelled, "graph execution");
			run->complete(run->result);
		};
		auto execute = [state = run.get(), width = size()](detail::Node* first, tf::Runtime& rt)
		{
			Team team(&rt, width, state->stop.get_token());
			state->execute(first, team);
		};
		auto& executor = pool_->executor;
		if (plan.batches.size() <= 1 && !plan.external)
		{
			executor.silent_async(
				[execute, first = plan.batches.empty() ? nullptr : plan.batches[0], finish = std::move(finish)](
					tf::Runtime& rt) mutable
				{
					if (first) execute(first, rt);
					finish();
				});
			return receipt;
		}

		tf::Taskflow flow;
		plan.connect(flow, execute, executor, run->stop.get_token(), plan.blocking ? pool_->blocking() : nullptr);
		executor.run(std::move(flow), std::move(finish));
		return receipt;
	}

} // namespace retinue::compute
