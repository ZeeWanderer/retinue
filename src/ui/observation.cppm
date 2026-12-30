module;

#include <concepts>
#include <cstddef>
#include <memory>
#include <functional>
#include <cassert>
#include <string_view>
#include <algorithm>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

export module retinue.ui:observation;
import :program;
import retinue.ui.dialect;

namespace retinue::ui::detail
{

	inline thread_local std::shared_ptr<Animation const> transaction;

	class Observer;

	struct Source
	{
		struct Reader
		{
			Observer* target;
			std::size_t watch;
		};
		std::vector<Reader> readers;

		// Handles alias a node in the owner's tree. The tree never owns a handle
		// or a user's commit callback, and each member path has one identity.
		struct Field;
		Source* root = this;
		std::vector<std::unique_ptr<Field>> fields;
		Field* field(void const* key);
		void publish(bool notify = true) const;

		template <class T>
		bool set(T& value, T&& next) const
		{
			if constexpr (std::equality_comparable<T>)
				if (value == next) return false;
			value = std::move(next);
			root->publish();
			return true;
		}
	};

	struct Source::Field : Source
	{
		void const* key;
		std::function<bool()> refresh;
	};

	inline Source::Field* Source::field(void const* key)
	{
		for (auto const& entry : fields)
			if (entry->key == key) return entry.get();
		auto& entry = fields.emplace_back(std::make_unique<Field>());
		entry->root = root;
		entry->key = key;
		return entry.get();
	}

	// Both sides keep a back-index. Removing a branch detaches its subscriptions
	// without scanning every other row that happens to read the same property.
	class Observer
	{
	public:
		explicit Observer(Observer* parent) : parent_(parent) {}
		Observer(Observer const&) = delete;
		~Observer()
		{
			detach();
		}

		void invalidate()
		{
			dirty = true;
			motion = transaction;
			for (auto* p = this; p && p != current_ && !p->pending; p = p->parent_)
			{
				p->pending = true;
				if (p->parent_ && p->parent_ != current_) p->parent_->changed_children.push_back(p->slot);
			}
		}

		struct Evaluation
		{
			Observer* previous;
			explicit Evaluation(Observer& target) : previous(std::exchange(current_, &target))
			{
				target.detach();
				target.dirty = false;
			}
			~Evaluation()
			{
				current_ = previous;
			}
			Evaluation(Evaluation const&) = delete;
		};

		static void access(std::shared_ptr<Source> const& source)
		{
			if (!current_) return;
			auto& readers = source->readers;
			if (!readers.empty() && readers.back().target == current_) return;
			auto& watches = current_->watches_;
			readers.push_back({current_, watches.size()});
			watches.push_back({source, readers.size() - 1});
		}

		bool observing() const
		{
			return !watches_.empty();
		}

		// The property table is cold: stateless bodies allocate nothing for it.
		template <class T>
		T& retain(void const* key, auto&& make)
		{
			if (auto* found = local<T>(key)) return *found;
			auto item = std::make_shared<T>(std::invoke(std::forward<decltype(make)>(make)));
			properties_.push_back({key, item});
			return *item;
		}

		template <class T>
		T* local(void const* key)
		{
			for (auto& p : properties_)
				if (p.key == key) return static_cast<T*>(p.value.get());
			return nullptr;
		}

		template <class T>
		T const* inherited(void const* key)
		{
			for (auto* p = this; p; p = p->parent_)
				if (auto* found = p->local<T>(key)) return found;
			return nullptr;
		}

		static Observer& current()
		{
			assert(current_ && "dynamic properties are resolved in a view body");
			return *current_;
		}

		std::shared_ptr<Animation const> motion;
		bool disablesAnimations{};
		bool dirty = true;
		bool pending = true;
		std::size_t slot{};
		std::vector<std::size_t> changed_children;

	private:
		void detach()
		{
			while (!watches_.empty())
			{
				auto& watch = watches_.back();
				auto& readers = watch.source->readers;
				if (watch.index != readers.size() - 1)
				{
					auto moved = readers.back();
					readers[watch.index] = moved;
					moved.target->watches_[moved.watch].index = watch.index;
				}
				readers.pop_back();
				watches_.pop_back();
			}
		}
		struct Watch
		{
			std::shared_ptr<Source> source;
			std::size_t index;
		};
		std::vector<Watch> watches_;
		struct Property
		{
			void const* key;
			std::shared_ptr<void> value;
		};
		std::vector<Property> properties_;
		Observer* parent_;
		static inline thread_local Observer* current_{};
	};

	inline void Source::publish(bool notify) const
	{
		// A path prefix need not itself be observed or even comparable.
		for (auto const& entry : fields) entry->publish(entry->refresh && entry->refresh());
		if (!notify) return;
		for (auto [target, _] : readers) target->invalidate();
	}

} // namespace retinue::ui::detail

namespace retinue::ui::detail
{

	template <std::size_t N>
	struct Name
	{
		char bytes[N];
		consteval Name(char const (&name)[N])
		{
			std::copy_n(name, N, bytes);
		}
	};
	template <Name name, class T>
	inline char draft_key;
	template <class Key>
	inline char environment_key;
	template <auto Member>
	inline char member_key;

} // namespace retinue::ui::detail

export namespace retinue::ui
{
	template <class T>
	class ReadOnly;

	// Resolve relative selectors to member pointers, not strings or offsets.
	// The same path written twice must reach the same observation nodes.
	template <auto... Steps>
	struct KeyPath
	{
	private:
		template <class Root, auto... Members>
		static constexpr decltype(auto) resolve(auto const& use)
		{
			if constexpr (sizeof...(Members) == sizeof...(Steps)) return use.template operator()<Members...>();
			else
			{
				constexpr auto step = std::get<sizeof...(Members)>(std::tuple{Steps...});
				constexpr auto member = [=]
				{
					if constexpr (std::is_member_object_pointer_v<decltype(step)>) return step;
					else return step.template operator()<std::remove_cv_t<Root>>();
				}();
				static_assert(std::is_member_object_pointer_v<decltype(member)>, "expected a stored property");
				using Next = std::remove_reference_t<decltype(std::declval<Root&>().*member)>;
				return resolve<Next, Members..., member>(use);
			}
		}

	public:
		template <class T>
		constexpr decltype(auto) operator()(T const& root) const
		{
			return resolve<T>([&]<auto... Members>() -> decltype(auto) { return (root.*....*Members); });
		}
		template <auto... Tail>
		constexpr auto appending(KeyPath<Tail...>) const
		{
			return KeyPath<Steps..., Tail...>{};
		}

		template <class T>
		friend class ReadOnly;
	};

	template <class F>
	decltype(auto) withAnimation(Animation animation, F&& action)
	{
		struct Scope
		{
			std::shared_ptr<Animation const> previous;
			~Scope()
			{
				detail::transaction = std::move(previous);
			}
		} scope{std::exchange(detail::transaction, std::make_shared<Animation const>(animation))};
		return std::invoke(std::forward<F>(action));
	}

	template <class T>
	class Binding;
	template <class T>
	class Observable;

	template <class T>
	class ReadOnly
	{
		template <class>
		friend class ReadOnly;
		friend class Observable<T>;
		friend class Binding<T>;
		std::shared_ptr<detail::Source> node_;
		T* value_;
		ReadOnly(std::shared_ptr<detail::Source> node, T* value) : node_(std::move(node)), value_(value) {}

	public:
		using value_type = T;
		bool operator==(ReadOnly const&) const = default;
		[[nodiscard]] T const& operator()() const
		{
			detail::Observer::access(node_);
			return *value_;
		}
		[[nodiscard]] T const* operator->() const
		{
			return std::addressof(operator()());
		}

		template <auto... Steps>
		[[nodiscard]] auto project(KeyPath<Steps...> path) const
		{
			return path.template resolve<T>(
				[this]<auto... Members>()
				{
					if constexpr (sizeof...(Members) == 0) return *this;
					else return this->template project<Members...>();
				});
		}

		template <auto Member, auto... Rest>
		[[nodiscard]] auto project() const
		{
			static_assert(std::is_member_object_pointer_v<decltype(Member)> && Member != nullptr);
			auto* value = std::addressof(value_->*Member);
			using Field = std::remove_pointer_t<decltype(value)>;
			auto* node = node_->field(&detail::member_key<Member>);
			ReadOnly<Field> child({node_, node}, value);
			if constexpr (sizeof...(Rest) != 0) return child.template project<Rest...>();
			else
			{
				static_assert(std::equality_comparable<Field> && std::copyable<std::remove_cv_t<Field>>);
				// Compare a snapshot, but always read and edit the live subobject.
				if (!node->refresh)
				{
					node->refresh = [value, previous = *value]() mutable
					{
						if (previous == *value) return false;
						previous = *value;
						return true;
					};
				}
				return child;
			}
		}
	};

	// Observables live on the event owner. A value read while evaluating a component
	// subscribes that instance, not the entire window.
	template <class T>
	class Observable
	{
		struct Value : detail::Source
		{
			explicit Value(T initial) : value(std::move(initial)) {}
			T value;
		};

	public:
		explicit Observable(T initial) : data_(std::make_shared<Value>(std::move(initial))) {}
		bool operator==(Observable const&) const = default;
		[[nodiscard]] ReadOnly<T> project() const
		{
			return {data_, std::addressof(data_->value)};
		}
		template <auto... Steps>
		[[nodiscard]] auto project(KeyPath<Steps...> path) const
		{
			return project().project(path);
		}
		template <auto Member, auto... Rest>
		[[nodiscard]] auto project() const
		{
			return project().template project<Member, Rest...>();
		}
		[[nodiscard]] Binding<T> binding() const
		{
			return Binding<T>(project());
		}
		template <auto... Steps>
		[[nodiscard]] auto binding(KeyPath<Steps...> path) const
		{
			return binding().binding(path);
		}
		template <auto Member, auto... Rest>
		[[nodiscard]] auto binding() const
		{
			return binding().template binding<Member, Rest...>();
		}
		[[nodiscard]] T const& operator()() const
		{
			detail::Observer::access(data_);
			return data_->value;
		}
		[[nodiscard]] T const* operator->() const
		{
			return &operator()();
		}
		// Aggregate models can apply an event in place. Return false for a no-op.
		template <class F>
			requires std::same_as<std::invoke_result_t<F, T&>, bool>
		bool update(F&& apply) const
		{
			if (!std::invoke(std::forward<F>(apply), data_->value)) return false;
			data_->publish();
			return true;
		}
		bool set(T next) const
		{
			return data_->set(data_->value, std::move(next));
		}

	private:
		std::shared_ptr<Value> data_;
	};

	// A child can edit a parent's property without knowing the rest of its model.
	template <class T>
	class Binding
	{
		ReadOnly<T> source_;
		using Commit = std::function<void(T const&)>;
		using Notification = std::function<void()>;
		std::shared_ptr<Notification> commit_;
		template <class>
		friend class Binding;
		friend class Observable<T>;
		explicit Binding(ReadOnly<T> source, std::shared_ptr<Notification> commit = {})
			: source_(std::move(source)), commit_(std::move(commit))
		{
		}

	public:
		[[nodiscard]] T const& operator()() const
		{
			return source_();
		}
		[[nodiscard]] ReadOnly<T> project() const
		{
			return source_;
		}
		template <auto... Steps>
		[[nodiscard]] auto project(KeyPath<Steps...> path) const
		{
			return source_.project(path);
		}
		template <auto... Steps>
		[[nodiscard]] auto binding(KeyPath<Steps...> path) const
		{
			auto child = project(path);
			using Field = typename decltype(child)::value_type;
			static_assert(!std::is_const_v<Field>);
			return Binding<Field>(std::move(child), commit_);
		}
		template <auto Member, auto... Rest>
		[[nodiscard]] auto project() const
		{
			return source_.template project<Member, Rest...>();
		}
		template <auto Member, auto... Rest>
		[[nodiscard]] auto binding() const
		{
			return binding(KeyPath<Member, Rest...>{});
		}
		[[nodiscard]] Binding onChange([[clang::annotate("retinue", dialect::Role::retained)]] Commit callback) const
		{
			auto result = *this;
			result.commit_ = std::make_shared<Notification>(
				[first = commit_, next = std::move(callback), value = source_.value_]
				{
					if (first) (*first)();
					next(*value);
				});
			return result;
		}
		bool set(T next) const
		{
			if (!source_.node_->set(*source_.value_, std::move(next))) return false;
			if (commit_) (*commit_)();
			return true;
		}
		bool operator==(Binding const&) const = default;
	};

	// Focus is writable by the view and by the accepted input destination.
	template <class T = bool>
	class FocusState
	{
		Observable<T> current_{T{}};

	public:
		[[nodiscard]] T const& operator()() const
		{
			return current_();
		}
		bool set(T next) const
		{
			return current_.set(std::move(next));
		}
		bool operator==(FocusState const&) const = default;
	};

	template <class T>
	class GestureState
	{
		T initial_;
		Observable<T> value_;

	public:
		explicit GestureState(T initial = {}) : initial_(initial), value_(std::move(initial)) {}
		[[nodiscard]] T const& operator()() const
		{
			return value_();
		}
		bool operator==(GestureState const&) const = default;

	private:
		friend class DragGesture;
	};

	// A name belongs to one view identity, not to an evaluation order.
	template <detail::Name name, class Handle, class Make>
	Handle const& mountedProperty(Make make)
	{
		static constexpr char slot{};
		return detail::Observer::current().retain<Handle>(&slot, std::move(make));
	}

	template <detail::Name name, class T>
		requires(!std::invocable<T>)
	Observable<T> state(T initial)
	{
		return detail::Observer::current().retain<Observable<T>>(
			&detail::draft_key<name, T>, [&] { return Observable<T>(std::move(initial)); });
	}

	template <detail::Name name, std::invocable Make>
	auto state(Make make)
	{
		using T = std::remove_cvref_t<std::invoke_result_t<Make>>;
		return detail::Observer::current().retain<Observable<T>>(
			&detail::draft_key<name, T>, [&] { return Observable<T>(std::invoke(make)); });
	}

	template <class Key>
	using EnvironmentValue = std::remove_cvref_t<decltype(Key::initial)>;

	template <class Key>
	EnvironmentValue<Key> const& inherited()
	{
		using Property = Observable<EnvironmentValue<Key>>;
		auto& owner = detail::Observer::current();
		if (auto* source = owner.inherited<Property>(&detail::environment_key<Key>)) return (*source)();
		return Key::initial;
	}
} // namespace retinue::ui
