module;

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <stop_token>
#include <type_traits>
#include <utility>

export module retinue.compute;
export import retinue.result;

export namespace retinue::compute
{

	class Executor;
	class Graph;
	namespace detail
	{
		struct Node;
		struct Storage;
	} // namespace detail

	// A team only exists while a producer runs. The calling worker is lane zero.
	class Team
	{
	public:
		Team(Team const&) = delete;
		Team& operator=(Team const&) = delete;
		[[nodiscard]] unsigned size() const noexcept
		{
			return width_;
		}
		[[nodiscard]] bool cancelled() const noexcept
		{
			return stop_.stop_requested();
		}

		template <class F>
			requires std::is_nothrow_invocable_v<F const&, unsigned>
		void lanes(unsigned count, F const& f) const noexcept
		{
			fork(count, &f, [](void const* state, unsigned lane) noexcept { (*static_cast<F const*>(state))(lane); });
		}

	private:
		friend class Graph;
		friend class Executor;
		Team(void* runtime, unsigned width, std::stop_token stop)
			: runtime_(runtime), width_(width), stop_(std::move(stop))
		{
		}
		void fork(unsigned, void const*, void (*)(void const*, unsigned) noexcept) const noexcept;
		Status resolve(detail::Storage&, detail::Node*) const;
		void* runtime_;
		unsigned width_;
		std::stop_token stop_;
	};

	struct Submission
	{
		std::stop_source stop;
		std::size_t live_products;
		std::size_t batches;
	};

	// A dropped completion abandons the product but still unblocks the graph.
	// Exactly one owner may write the slot before signalling its consumers.
	template <class T>
	class Completion
	{
		std::move_only_function<void(Result<T>)> finish_;

	public:
		explicit Completion(std::move_only_function<void(Result<T>)> finish) : finish_(std::move(finish)) {}
		Completion(Completion&& other) noexcept : finish_(std::exchange(other.finish_, {})) {}
		Completion& operator=(Completion&&) = delete;
		~Completion()
		{
			if (finish_) finish_(fail(Errc::cancelled, "abandoned external product"));
		}
		void operator()(Result<T> result)
		{
			if (auto finish = std::exchange(finish_, {})) finish(std::move(result));
		}
	};

} // namespace retinue::compute

namespace retinue::compute::detail
{

	using Resume = std::move_only_function<void()>;

	struct Node
	{
		Node* previous = nullptr;
		Node* next = nullptr;
		std::span<Node* const> inputs;
		Status (*run)(Node&, Team&) = nullptr;
		void (*issue)(Node&, std::stop_token, Resume) = nullptr;
		void (*destroy)(Node*) noexcept;
		std::size_t consumers = 0;
		std::size_t batch = 0;
		bool needed = false;
		bool blocking = false;
	};

	template <class T>
	struct Slot : Node
	{
		std::optional<T> value;
	};

	// All indices and captures die together. The typed destructors matter for
	// imported images, leases and other non-trivial captures in culled branches.
	struct Storage
	{
		Storage();
		Storage(Storage const&) = delete;
		~Storage();

		template <class T, class... Args>
		T* make(Args&&... args)
		{
			void* bytes = arena.allocate(sizeof(T), alignof(T));
			auto* obj = std::construct_at(static_cast<T*>(bytes), std::forward<Args>(args)...);
			obj->destroy = [](Node* n) noexcept
			{
				std::destroy_at(static_cast<T*>(n));
			};
			obj->previous = std::exchange(last, obj);
			return obj;
		}

		std::uint64_t const generation;
		std::pmr::monotonic_buffer_resource arena;
		Node* last = nullptr;
	};

	template <class R>
	struct Output
	{
		using Type = R;
	};
	template <class R>
	struct Output<Result<R>>
	{
		using Type = R;
	};

	template <class F, class T, class... Inputs>
	struct External final : Slot<T>
	{
		F start;
		std::array<Node*, sizeof...(Inputs)> reads;
		std::optional<Error> error;

		External(F fn, Slot<Inputs>*... refs) : start(std::move(fn)), reads{refs...}
		{
			this->inputs = reads;
			this->issue = [](Node& node, std::stop_token stop, Resume resume)
			{
				static_cast<External&>(node).launch(stop, std::move(resume), std::index_sequence_for<Inputs...>{});
			};
			this->run = [](Node& node, Team&) -> Status
			{
				if (auto error = static_cast<External&>(node).error) return std::unexpected(*error);
				return {};
			};
		}
		template <std::size_t... I>
		void launch(std::stop_token stop, Resume resume, std::index_sequence<I...>)
		{
			Completion<T> done(
				[this, resume = std::move(resume)](Result<T> value) mutable
				{
					if (value) this->value.emplace(std::move(*value));
					else error = value.error();
					resume();
				});
			if (!stop.stop_requested())
				std::invoke(start, std::move(done), stop, *static_cast<Slot<Inputs> const*>(reads[I])->value...);
		}
	};

	template <class F, class T, class... Inputs>
	struct Producer final : Slot<T>
	{
		[[no_unique_address]] F function;
		std::array<Node*, sizeof...(Inputs)> reads;

		Producer(F fn, Slot<Inputs>*... refs) : function(std::move(fn)), reads{refs...}
		{
			this->inputs = reads;
			this->run = [](Node& node, Team& team)
			{
				return static_cast<Producer&>(node).invoke(team, std::index_sequence_for<Inputs...>{});
			};
		}
		template <std::size_t... I>
		Status invoke(Team& team, std::index_sequence<I...>)
		{
			auto value = std::invoke(function, team, *static_cast<Slot<Inputs> const*>(reads[I])->value...);
			if constexpr (std::same_as<decltype(value), Result<T>>)
			{
				if (!value) return std::unexpected(value.error());
				this->value.emplace(std::move(*value));
			}
			else
			{
				this->value.emplace(std::move(value));
			}
			return {};
		}
	};

} // namespace retinue::compute::detail

export namespace retinue::compute
{

	template <class T>
	class Product
	{
	public:
		bool operator==(Product const&) const = default;

	private:
		friend class Graph;
		Product(std::uint64_t generation, detail::Slot<T>* slot) : generation_(generation), slot_(slot) {}
		std::uint64_t generation_;
		detail::Slot<T>* slot_;
	};

	// The pass borrows its inputs in declaration order, independently of the
	// order in which producers finish. No materialized array of product values.
	template <class T>
	class Reads
	{
	public:
		[[nodiscard]] std::size_t size() const noexcept
		{
			return refs_.size();
		}
		[[nodiscard]] T const& operator[](std::size_t i) const noexcept
		{
			return *static_cast<detail::Slot<T> const*>(refs_[i])->value;
		}

	private:
		friend class Graph;
		explicit Reads(std::span<detail::Node* const> refs) : refs_(refs) {}
		std::span<detail::Node* const> refs_;
	};

	class Executor
	{
	public:
		explicit Executor(unsigned workers, unsigned blocking_workers = 1);
		~Executor();
		Executor(Executor const&) = delete;
		Executor& operator=(Executor const&) = delete;
		[[nodiscard]] unsigned size() const noexcept;

	private:
		friend class Graph;
		using Completion = std::move_only_function<void(Status) noexcept>;
		Submission submit(std::unique_ptr<detail::Storage>, detail::Node*, Completion);
		struct Pool;
		std::unique_ptr<Pool> pool_;
	};

	// A graph describes one demand. Inputs are earlier versions in this graph,
	// so cycles cannot be expressed. Products outside the root closure never run.
	class Graph
	{
	public:
		// A finite blocking call is a graph edge, not a wait on a CPU worker.
		// Its arguments are pinned until it returns, even on cancellation.
		template <class F, class... Inputs>
		auto blocking(F read, Product<Inputs>... inputs)
		{
			using T = typename detail::Output<std::invoke_result_t<F&, std::stop_token, Inputs const&...>>::Type;
			auto operation = external<T>(
				[read = std::move(read)](Completion<T> done, std::stop_token stop, Inputs const&... values) mutable
				{ done(std::invoke(read, stop, values...)); }, inputs...);
			if (operation.slot_) operation.slot_->blocking = true;
			return operation;
		}

		template <class T, class F, class... Inputs>
		Product<T> external(F start, Product<Inputs>... inputs)
		{
			if (!storage_ || !(owns(inputs) && ...)) return {0, nullptr};
			auto* slot = storage_->make<detail::External<F, T, Inputs...>>(std::move(start), inputs.slot_...);
			return {storage_->generation, slot};
		}

		template <class T>
		Product<T> input(T value)
		{
			if (!storage_) return {0, nullptr};
			auto& owner = *storage_;
			auto* slot = owner.make<detail::Slot<T>>();
			slot->value.emplace(std::move(value));
			return {owner.generation, slot};
		}

		template <class F, class... T>
		auto produce(F fn, Product<T>... inputs)
		{
			using R = typename detail::Output<std::invoke_result_t<F&, Team&, T const&...>>::Type;
			static_assert(std::is_object_v<R>, "a producer returns its output by value");
			if (!storage_ || !(owns(inputs) && ...)) return Product<R>{0, nullptr};
			auto& owner = *storage_;
			auto* slot = owner.make<detail::Producer<F, R, T...>>(std::move(fn), inputs.slot_...);
			return Product<R>{owner.generation, slot};
		}

		template <class T, class F>
		auto gather(std::span<Product<T> const> inputs, F fn)
		{
			using R = typename detail::Output<std::invoke_result_t<F&, Team&, Reads<T>>>::Type;
			if (!storage_) return Product<R>{0, nullptr};
			for (auto input : inputs)
				if (!owns(input)) return Product<R>{0, nullptr};
			using Ref = detail::Node*;
			auto& arena = storage_->arena;
			auto refs = std::span(
				inputs.empty() ? nullptr : static_cast<Ref*>(arena.allocate(inputs.size() * sizeof(Ref), alignof(Ref))),
				inputs.size());
			for (std::size_t i = 0; i < inputs.size(); ++i) refs[i] = inputs[i].slot_;
			auto out = produce(
				[fn = std::move(fn), refs](Team& team) mutable { return std::invoke(fn, team, Reads<T>(refs)); });
			out.slot_->inputs = refs;
			return out;
		}

		// Completion runs on a worker. The session owner, never the worker, accepts a version.
		template <class T, class F>
			requires std::is_nothrow_invocable_v<F&, Result<T>>
		[[nodiscard]] Result<Submission> submit(Executor& pool, Product<T> root, F done) &&
		{
			if (!owns(root)) return fail(Errc::invalid, "graph product");
			auto complete = [target = root.slot_, done = std::move(done)](Status status) mutable noexcept
			{
				if (status) done(Result<T>(std::in_place, std::move(*target->value)));
				else done(std::unexpected(status.error()));
			};
			return pool.submit(std::move(storage_), root.slot_, std::move(complete));
		}

		// A producer may discover the exact read set only after its inputs exist.
		// The new scope cannot reference mutable slots in the enclosing graph.
		template <class T>
		[[nodiscard]] Result<T> resolve(Team& team, Product<T> root) &&
		{
			if (!owns(root)) return fail(Errc::invalid, "nested graph product");
			auto storage = std::move(storage_);
			if (auto status = team.resolve(*storage, root.slot_); !status) return std::unexpected(status.error());
			return std::move(*root.slot_->value);
		}

	private:
		template <class T>
		bool owns(Product<T> product) const
		{
			return storage_ && product.slot_ && storage_->generation == product.generation_;
		}
		std::unique_ptr<detail::Storage> storage_ = std::make_unique<detail::Storage>();
	};

} // namespace retinue::compute
