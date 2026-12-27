module;

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <concepts>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

export module retinue.ui:composition;
import :observation;
import :edit;
import :program;
import :scroll;
import retinue.ui.dialect;

namespace retinue::ui::detail
{
	struct EnabledKey
	{
		static constexpr bool initial = true;
	};

	struct ReducedMotionKey
	{
		static constexpr bool initial = false;
	};
} // namespace retinue::ui::detail

export namespace retinue::ui
{
	/// A resource resolves on the view owner. The returned observable, not
	/// the provider or its I/O, is retained for the lifetime of this use.
	struct ImageProvider
	{
		using Pixels = std::shared_ptr<paint::Image const>;
		using Lease = std::shared_ptr<Observable<Pixels> const>;
		virtual ~ImageProvider() = default;
		// Zero requests the source, for intrinsic size or unfiltered pixels.
		virtual Lease resolve(unsigned edge) const = 0;
	};
	using ImageResource = std::shared_ptr<ImageProvider const>;
	struct DisplayScale
	{
		static constexpr double initial = 1;
	};

	inline bool isEnabled()
	{
		return inherited<detail::EnabledKey>();
	}

	inline bool reducedMotion()
	{
		return inherited<detail::ReducedMotionKey>();
	}

	// Return std::tie(...) of the floating-point inputs that determine layout.
	// Only these inputs are sampled; other data is always the current model.
	template <class V>
	concept Animatable = requires(V& view) { view.animatableData(); };

	struct FontFamilies
	{
		static inline Fonts const initial{};
	};
	struct ButtonState
	{
		bool isHovered{}, isPressed{}, isKeyboardFocused{}, isEnabled{true};
		bool operator==(ButtonState const&) const = default;
	};

	// The source can be inside a scroll clip and the interactive content outside it.
	// Only the mounted source supplies identity and geometry, including on a handoff.
	template <class Key>
	struct HoverState
	{
		struct Active
		{
			Key value;
			Rect anchor;
			Action source;
			bool operator==(Active const&) const = default;
		};
		Observable<std::optional<Active>> active{std::nullopt};
		auto const& operator()() const
		{
			return active();
		}
		bool operator==(HoverState const&) const = default;
	};

	struct FocusSection
	{
		bool isDefault{};
	};
	struct TextFieldStyle
	{
		Color selection{0x805b9bff};
		std::optional<ContentWidth> fit{};
		bool operator==(TextFieldStyle const&) const = default;
	};
	struct FrameOptions
	{
		std::optional<double> width{}, height{};
		double minWidth{}, maxWidth = std::numeric_limits<double>::infinity();
		double minHeight{}, maxHeight = std::numeric_limits<double>::infinity();
		Alignment alignment{};
	};
	struct Background
	{
		double cornerRadius{};
		EdgeInsets inset{};
	};
	struct Border
	{
		double width = 1;
		double cornerRadius{};
	};
	struct InnerShadow
	{
		double blur = 4, spread{}, cornerRadius{};
	};
	struct Font
	{
		double size = 14;
		std::size_t family{};
		bool operator==(Font const&) const = default;
	};

	struct DragValue
	{
		Point origin;
		Point startLocation;
		Point location;
		[[nodiscard]] Point translation() const
		{
			return {location.x - startLocation.x, location.y - startLocation.y};
		}
	};

	struct GestureOptions
	{
		bool isEnabled = true;
	};

	class DragGesture
	{
	public:
		using Value = DragValue;
		struct Options
		{
			double minimumDistance{};
		};
		DragGesture() = default;
		explicit DragGesture(Options options) : minimum_(std::max(0., options.minimumDistance)) {}
		[[nodiscard]] bool reached(Value value) const
		{
			auto delta = value.translation();
			return delta.x * delta.x + delta.y * delta.y >= minimum_ * minimum_;
		}

		DragGesture onChanged(
			[[clang::annotate("retinue", dialect::Role::retained)]] std::invocable<Value> auto callback) &&
		{
			changed_ = std::move(callback);
			return std::move(*this);
		}
		DragGesture onEnded(
			[[clang::annotate("retinue", dialect::Role::retained)]] std::invocable<Value> auto callback) &&
		{
			ended_ = std::move(callback);
			return std::move(*this);
		}
		template <class T, class Update>
			requires std::invocable<Update&, Value, T&>
		DragGesture updating(
			GestureState<T> state, [[clang::annotate("retinue", dialect::Role::retained)]] Update update) &&
		{
			update_ = [state, update = std::move(update)](Value value) mutable
			{
				auto next = state();
				update(value, next);
				state.value_.set(std::move(next));
			};
			reset_ = [state]
			{
				state.value_.set(state.initial_);
			};
			return std::move(*this);
		}
		void change(Value value) const
		{
			if (update_) update_(value);
			if (changed_) changed_(value);
		}
		void finish(std::optional<Value> final) const
		{
			if (final && ended_) ended_(*final);
			if (reset_) reset_();
		}

	private:
		double minimum_{};
		std::function<void(Value)> changed_, ended_, update_;
		std::function<void()> reset_;
	};

	// Keep the user's requested origin separate from the currently available space.
	// A smaller viewport or a temporary scale change need not move it permanently.
	class PanelPosition
	{
		Observable<std::optional<Point>> requested_{std::nullopt};
		GestureState<std::optional<Point>> dragging_{};

	public:
		bool operator==(PanelPosition const&) const = default;
		void set(Point origin) const
		{
			requested_.set(origin);
		}
		void reset() const
		{
			requested_.set({});
		}
		[[nodiscard]] Point resolve(Rect bounds, Size minimum, Point initial) const
		{
			auto p = dragging_().value_or(requested_().value_or(initial));
			return {std::clamp(p.x, bounds.x, std::max(bounds.x, bounds.right() - minimum.width)),
				std::clamp(p.y, bounds.y, std::max(bounds.y, bounds.bottom() - minimum.height))};
		}
		[[nodiscard]] DragGesture dragGesture(
			[[clang::annotate("retinue", dialect::Role::retained)]] std::function<void(Point)> committed = {}) const
		{
			return DragGesture({.minimumDistance = 2})
			    .updating(dragging_, [](DragValue value, auto& origin) { origin = value.origin + value.translation(); })
			    .onEnded(
					[position = *this, committed = std::move(committed)](DragValue value)
					{
						if (value.location == value.startLocation) return;
						auto origin = value.origin + value.translation();
						position.set(origin);
						if (committed) committed(origin);
					});
		}
	};

} // namespace retinue::ui

namespace retinue::ui::detail
{

	struct FocusLink
	{
		std::function<bool()> selected;
		std::function<void(bool)> assign;
	};
	struct FocusKey
	{
		static inline std::shared_ptr<FocusLink const> const initial{};
	};
	struct SubmitKey
	{
		static inline std::shared_ptr<std::function<void()> const> const initial{};
	};
	struct EditorBinding
	{
		TextInput input;
		EnvironmentValue<SubmitKey> submit;
	};

	class Builder;

	struct Callbacks
	{
		std::function<void(Rect)> activate{};
		std::function<void(Rect)> context{};
		std::function<void(bool)> hover{};
		std::shared_ptr<DragGesture const> drag{};
		double scale = 1;
		Observer* style{};
	};

	struct EventTable
	{
		static inline std::atomic<std::uint64_t> next{1};
		using Attachment = std::function<void(std::optional<HoverAnchor>)>;
		using Entry = std::variant<Callbacks, EditorBinding, Scroll, std::string, Attachment>;
		std::unordered_map<std::uint64_t, Entry> entries;
		std::optional<Action> hovered, keyboardFocus;
		bool pressed{};
		std::vector<Action> regions;
		struct Help
		{
			HoverAnchor anchor;
			std::string text;
			Time entered;
		};
		Observable<std::optional<Help>> help{std::nullopt};
		std::optional<Action> attachment;

		void attach(std::optional<HoverAnchor> const& anchor)
		{
			auto* update = anchor ? find<Attachment>(anchor->action) : nullptr;
			if (attachment && (!update || *attachment != anchor->action))
			{
				if (auto* clear = find<Attachment>(*attachment)) (*clear)({});
				attachment.reset();
			}
			if (update && !anchor->continuation)
			{
				attachment = anchor->action;
				(*update)(anchor);
			}
		}

		struct FocusEntry
		{
			Action action;
			std::shared_ptr<FocusLink const> link;
		};
		std::unordered_map<std::uint64_t, FocusEntry> focus;
		bool focus_changed{};

		void erase(std::uint64_t token)
		{
			if (attachment && attachment->subject == token) attach({});
			entries.erase(token);
			if (!focus.empty() && focus.erase(token)) focus_changed = true;
		}

		template <class T>
		T* find(Action action)
		{
			auto it = entries.find(action.subject);
			if (it == entries.end() || action.command != UINT64_MAX - it->second.index()) return nullptr;
			return std::get_if<T>(&it->second);
		}

		struct Wake
		{
			Time started;
			Time due;
		};
		Time now{};
		std::unordered_map<Observer*, Wake> clocks;
		std::unordered_set<Observer*> frames;
	};

	struct AnimatedScalar
	{
		double from{}, target{};
		Time start{};
		Animation timing{};

		double value(Time now) const
		{
			if (from == target) return target;
			return std::lerp(from, target, timing.progress(now - start));
		}
		bool sample(double next, Time now, Animation const* change, bool reduced, double& result)
		{
			if (reduced || (next != target && (!change || change->duration.count() <= 0)))
			{
				from = target = next;
			}
			else if (next != target)
			{
				from = value(now);
				target = next;
				start = now;
				timing = *change;
			}
			result = value(now);
			if (result == target) from = target;
			return from != target;
		}
	};

	template <std::size_t N>
	struct AnimationInputs
	{
		inline static char key;
		std::array<AnimatedScalar, N> tracks;
	};

	using Address = ir::Address;

	// Only the mounted interval owns keys. Keep the declaration weak so a
	// replaced model or captured callback is never kept alive by reconciliation.
	struct GridWindow
	{
		static inline char key;
		std::weak_ptr<void const> declaration;
		ir::Matrix previous{};
		double scale{};
		std::unordered_set<std::uint64_t> keys;
	};

	struct AddressHash
	{
		std::size_t operator()(Address const& a) const noexcept
		{
			return a.hash();
		}
	};

	class Instance
	{
	public:
		explicit Instance(Instance* parent)
			: events(parent ? parent->events : std::make_shared<EventTable>()),
			  observer(parent ? &parent->observer : nullptr)
		{
		}
		virtual ~Instance()
		{
			release_events();
			if (!events->clocks.empty()) events->clocks.erase(&observer);
			if (!events->frames.empty()) events->frames.erase(&observer);
		}
		std::shared_ptr<EventTable> events;
		std::vector<std::uint64_t> tokens;
		void release_events()
		{
			for (auto id : tokens) events->erase(id);
			tokens.clear();
		}
		virtual void evaluate(Builder&) const = 0;
		virtual void const* type() const = 0;
		Result<ir::Snapshot> update(Animation const* timing = nullptr);
		Observer observer;
		Address address{};
		double layout_scale = 1;
		struct ImageUse
		{
			ImageResource source;
			ImageProvider::Lease lease;
			ImageProvider::Pixels last;
			unsigned edge{};
			bool resizing{};
		};
		std::unique_ptr<std::vector<ImageUse>> images;
		std::vector<std::unique_ptr<Instance>> children;
		ir::Snapshot current;
		static inline std::atomic<std::uint64_t> next{1};
		std::uint64_t const identity = next.fetch_add(1, std::memory_order_relaxed);
	};

	// A different component or argument signature at a structural position starts a
	// new lifetime. No type erasure or hashing is needed for the actual arguments.
	template <class F, class... Args>
	struct Call final : Instance
	{
		using Arguments = std::tuple<Args...>;
		static inline char identity;
		std::optional<Arguments> inputs;

		Call(Instance* parent, Arguments args) : Instance(parent), inputs(std::move(args)) {}
		void const* type() const override
		{
			return &identity;
		}
		void evaluate(Builder& builder) const override;
		void bind(Arguments args)
		{
			if constexpr ((std::equality_comparable<Args> && ...))
				if (args == *inputs) return;
			inputs.emplace(std::move(args));
			observer.dirty = observer.pending = true;
		}
	};

	class Builder
	{
	public:
		Builder(Instance& owner, Animation const* timing)
			: scale(owner.layout_scale), owner_(owner), timing_(timing), old_(std::move(owner.children))
		{
			owner_.children.reserve(old_.size());
		}
		~Builder()
		{
			if (owner_.images) owner_.images->resize(image_count_);
			while (owner_.tokens.size() > used_)
			{
				owner_.events->erase(owner_.tokens.back());
				owner_.tokens.pop_back();
			}
		}

		double scale;
		Size imageProposal{};
		ImageProvider::Pixels pixels(ImageResource const& resource, Size size, Interpolation mode)
		{
			if (!resource) return {};
			double edge = std::ceil(std::max(size.width, size.height) * scale * inherited<DisplayScale>());
			auto requested = mode != Interpolation::none && edge > 0 && edge <= std::numeric_limits<unsigned>::max() ?
			                     unsigned(edge) :
			                     0u;
			// Keep demand here, not in the diffable body. Two unrelated pending
			// images have identical ink but must watch different completions.
			auto& images = owner_.images;
			if (!images) images = std::make_unique<std::vector<Instance::ImageUse>>();
			if (images->size() == image_count_) images->emplace_back();
			auto& current = (*images)[image_count_++];
			if (current.source != resource || current.edge != requested)
			{
				// A zoom or monitor change may keep the previous rendition
				// visible until its replacement arrives. A new item may not.
				current.resizing = current.source == resource && requested && current.last;
				if (!current.resizing) current.last.reset();
				current.source = resource;
				current.edge = requested;
				current.lease = resource->resolve(requested);
			}
			if (!current.lease) return {};
			auto& pixels = (*current.lease)();
			if (pixels) current.resizing = false;
			if (!current.resizing) current.last = pixels;
			return current.last;
		}
		bool sampled_layout{};
		void sample(std::floating_point auto&... fields)
		{
			using Inputs = AnimationInputs<sizeof...(fields)>;
			auto& observer = owner_.observer;
			auto& state =
				observer.retain<Inputs>(&Inputs::key, [&] { return Inputs{{AnimatedScalar{fields, fields}...}}; });
			sampled_layout = true;
			auto& events = *owner_.events;
			bool reduced = reducedMotion();
			std::size_t index{};
			bool moving = false;
			auto project = [&](auto& field)
			{
				double result;
				moving |= state.tracks[index++].sample(field, events.now, timing_, reduced, result);
				field = result;
			};
			(project(fields), ...);
			if (moving) events.frames.insert(&observer);
			else events.frames.erase(&observer);
		}
		template <class Root>
		void bind(Root root)
		{
			body_ = std::make_shared<ir::Bindings<Root> const>(std::move(root), scale);
		}
		Time now() const
		{
			return owner_.events->now;
		}
		auto const& help() const
		{
			return owner_.events->help();
		}
		void schedule(std::optional<Time> next)
		{
			auto& clocks = owner_.events->clocks;
			if (!next) clocks.erase(&owner_.observer);
			else if (*next <= now()) reject({Errc::invalid, "timeline deadline"});
			else clocks.insert_or_assign(&owner_.observer, EventTable::Wake{now(), *next});
		}
		std::chrono::duration<double> timeline(std::chrono::milliseconds period, std::chrono::milliseconds delay = {})
		{
			auto& table = *owner_.events;
			if (period <= period.zero() || delay < delay.zero())
			{
				reject({Errc::invalid, "timeline interval"});
				return {};
			}
			auto& wake = table.clocks.try_emplace(&owner_.observer, table.now + delay, table.now).first->second;
			auto elapsed = std::max(table.now - wake.started, Time::duration::zero());
			// Missed ticks collapse to one update without changing the phase.
			wake.due = wake.started + elapsed + (period - elapsed % period);
			return elapsed;
		}
		// An absent listener still owns its structural slot. Otherwise a later
		// sibling can inherit a live press or a previously published callback.
		Action omitListener()
		{
			if (used_ == owner_.tokens.size()) owner_.tokens.push_back(0);
			auto id = std::exchange(owner_.tokens[used_++], 0);
			if (id) owner_.events->erase(id);
			return {};
		}
		Action listen(EventTable::Entry event)
		{
			if (!isEnabled()) return omitListener();
			auto kind = UINT64_MAX - event.index();
			if (used_ == owner_.tokens.size()) owner_.tokens.push_back(0);
			auto& id = owner_.tokens[used_++];
			if (!id) id = EventTable::next.fetch_add(1, std::memory_order_relaxed);
			auto& table = *owner_.events;
			auto* callbacks = std::get_if<Callbacks>(&event);
			if (callbacks) callbacks->scale = scale;
			Action action{kind, id};
			if ((callbacks && callbacks->activate) || std::holds_alternative<EditorBinding>(event))
			{
				if (auto link = inherited<FocusKey>())
				{
					link->selected(); // Subscribe this control, not its entire container.
					table.focus.insert_or_assign(id, EventTable::FocusEntry{action, std::move(link)});
					table.focus_changed = true;
				}
				else if (!table.focus.empty() && table.focus.erase(id)) table.focus_changed = true;
			}
			table.entries.insert_or_assign(id, std::move(event));
			return action;
		}
		std::size_t cursor() const
		{
			return owner_.children.size();
		}
		ButtonState buttonState(Action id) const
		{
			auto& events = *owner_.events;
			if (!id.command) return {.isEnabled = false};
			return {events.hovered == id, events.hovered == id && events.pressed, events.keyboardFocus == id};
		}
		std::size_t site(std::size_t count = 1)
		{
			auto start = site_;
			site_ += count;
			return start;
		}
		void withinRow(std::optional<std::uint64_t> parent, auto expand)
		{
			if (!parent) return expand();
			auto path = std::make_shared<Address::Path>();
			if (parents_) *path = *parents_;
			path->push_back(*parent);
			auto outer = std::exchange(parents_, std::move(path));
			expand();
			parents_ = std::move(outer);
		}

		// A grid has a dedicated owner and exactly one mount per item. Only
		// immutable, unobserved builders can bypass normal keyed reconciliation.
		ir::Mount grid(ir::Matrix const& matrix, std::size_t end, auto const& declaration, auto key, auto make)
		{
			auto& window = owner_.observer.retain<GridWindow>(&GridWindow::key, [] { return GridWindow{}; });
			bool stable = window.declaration.lock() == declaration && window.scale == scale &&
			              window.previous.same_geometry(matrix);
			auto first = window.previous.first;
			window.declaration.reset();
			// New indices in this declaration are new lifetimes. Keep ordinary
			// match() for reorders, data replacement and changed builder inputs.
			std::vector<std::unique_ptr<Instance>> prior;
			if (stable)
			{
				prior.swap(old_);
				auto drop = [&](std::size_t i)
				{
					window.keys.erase(prior[i]->address.key);
				};
				for (std::size_t i = 0; i < prior.size() && first + i < matrix.first; ++i) drop(i);
				for (auto i = prior.size(); i && first + i > end; --i) drop(i - 1);
			}
			else
			{
				window.keys.clear();
				window.keys.reserve(end - matrix.first);
			}
			auto slot = site();
			for (auto i = matrix.first; i < end; ++i)
			{
				if (i >= first && i - first < prior.size())
				{
					auto& child = prior[i - first];
					child->observer.slot = cursor();
					owner_.children.push_back(std::move(child));
					continue;
				}
				std::uint64_t id = key(i);
				if (!window.keys.insert(id).second)
				{
					reject({Errc::invalid, "duplicate grid key"});
					break;
				}
				make(i).keyed(*this, slot, id);
			}
			// Retire outgoing actions, watches and image leases after the new
			// children update, outside observation tracking, as in match().
			if (stable) old_.swap(prior);
			// Evaluation replaces this owner's watches. A directly observed key
			// or builder must run again to resubscribe. Child watches move with it.
			if (status_ && !owner_.observer.observing())
			{
				window.declaration = declaration;
				window.scale = scale;
				window.previous = matrix;
			}
			return {0, cursor()};
		}

		ir::Measured measure(std::size_t index, Proposal proposal)
		{
			if (proposal.width) *proposal.width *= scale;
			if (proposal.height) *proposal.height *= scale;
			auto version = owner_.children[index]->update(timing_);
			if (!version)
			{
				reject(version.error());
				return {};
			}
			ir::Measured prior;
			if (owner_.current)
			{
				auto previous = (*owner_.current->body)[0].op.get<ir::Arrangement>();
				if (previous && index < previous->measured.size()) prior = previous->measured[index];
			}
			auto node = measure_prefix(std::move(*version), proposal, inherited<FontFamilies>(), std::move(prior));
			if (node) return std::move(*node);
			reject(node.error());
			return {};
		}

		void reject(Error error)
		{
			if (status_) status_ = std::unexpected(error);
		}
		Status status() const
		{
			return status_;
		}
		std::shared_ptr<ir::Body const> finish() &&
		{
			return std::move(body_);
		}

		template <class F, class... Args>
		void mount(Address addr, std::tuple<Args...> inputs)
		{
			using Child = Call<F, Args...>;
			auto index = owner_.children.size();
			addr.parents = parents_;
			auto state = match(addr, index);
			if (state && state->type() == &Child::identity)
			{
				static_cast<Child&>(*state).bind(std::move(inputs));
			}
			else
			{
				state = std::make_unique<Child>(&owner_, std::move(inputs));
				state->address = addr;
			}
			if (state->layout_scale != scale)
			{
				state->layout_scale = scale;
				state->observer.dirty = state->observer.pending = true;
			}
			state->observer.slot = index;
			owner_.children.push_back(std::move(state));
		}

	private:
		std::unique_ptr<Instance> match(Address const& addr, std::size_t index)
		{
			if (old_.empty()) return {};
			if (index < old_.size() && old_[index] && old_[index]->address == addr) return std::move(old_[index]);
			// Allocate the key index only when the previous order no longer fits.
			if (!indexed_)
			{
				indexed_ = true;
				for (std::size_t i = 0; i < old_.size(); ++i)
					if (old_[i]) by_key_.emplace(old_[i]->address, i);
			}
			auto it = by_key_.find(addr);
			return it == by_key_.end() ? nullptr : std::move(old_[it->second]);
		}

		Instance& owner_;
		Animation const* timing_;
		std::vector<std::unique_ptr<Instance>> old_;
		std::unordered_map<Address, std::size_t, AddressHash> by_key_;
		std::shared_ptr<Address::Path const> parents_;
		bool indexed_{};
		std::size_t site_{}, used_{}, image_count_{};
		std::shared_ptr<ir::Body const> body_;
		Status status_;
	};

	inline Result<ir::Snapshot> Instance::update(Animation const* timing)
	{
		if (!observer.pending) return current;
		observer.pending = false;
		auto draft = std::make_shared<ir::Region>();
		draft->identity = identity;
		draft->key = {address, type()};
		auto update_child = [&](std::size_t index) -> Status
		{
			auto child = children[index]->update(timing);
			if (!child) return std::unexpected(child.error());
			draft->children[index] = std::move(*child);
			return {};
		};
		auto retry = [&](Status error) -> Result<ir::Snapshot>
		{
			observer.invalidate();
			return std::unexpected(error.error());
		};
		// Only a change to the measured prefix can affect the allocation.
		// Scrolling and field edits in the remaining slot bypass this builder.
		if (!observer.dirty && current)
			if (auto layout = (*current->body)[0].op.get<ir::Arrangement>())
				observer.dirty = std::ranges::any_of(
					observer.changed_children, [&](std::size_t i) { return i < layout->measured.size(); });
		if (observer.dirty)
		{
			observer.changed_children.clear();
			if (observer.motion) timing = observer.motion.get();
			Builder builder(*this, timing);
			{
				Observer::Evaluation scope(observer);
				evaluate(builder);
			}
			if (auto status = builder.status(); !status) return retry(status);
			draft->sampled_layout = builder.sampled_layout;
			draft->body = std::move(builder).finish();
			draft->motion = std::exchange(observer.motion, {});
			if (draft->sampled_layout) timing = nullptr;
			else if (draft->motion) timing = draft->motion.get();
			if (current && draft->body->changes(*current->body) == 0) draft->body = current->body;
			draft->children.resize(children.size());
			for (std::size_t i = 0; i < children.size(); ++i)
				if (auto status = update_child(i); !status) return retry(status);
		}
		else
		{
			*draft = *current;
			auto affected = std::exchange(observer.changed_children, {});
			for (auto i : affected)
				if (auto status = update_child(i); !status) return retry(status);
		}
		// Refresh subscriptions and owner-side actions even if the evaluated
		// program has no visible or interactive change to publish.
		if (current && draft->body == current->body && draft->children == current->children) return current;
		auto inputs = draft->body->inputs;
		draft->reads = inputs.local;
		draft->has_motion = bool(draft->motion);
		for (auto const& child : draft->children)
		{
			draft->has_motion |= child->has_motion;
			draft->reads.include(
				{inputs.forwarded.width && child->reads.width, inputs.forwarded.height && child->reads.height});
		}
		current = std::move(draft);
		return current;
	}

} // namespace retinue::ui::detail

namespace retinue::ui::detail
{

	template <class F>
	struct Expression;
	template <class F, class... Args>
	struct Invocation;

	struct Body
	{
		static void evaluate(Builder& builder, auto const& view)
		{
			if constexpr (Animatable<std::remove_cvref_t<decltype(view)>>)
			{
				auto sampled = view;
				std::apply([&](auto&... fields) { builder.sample(fields...); }, sampled.animatableData());
				sampled.retinueProject({builder});
			}
			else view.retinueProject({builder});
		}
	};

	template <class F, class... Args>
	void Call<F, Args...>::evaluate(Builder& builder) const
	{
		if constexpr (std::same_as<F, Body>) Body::evaluate(builder, std::get<0>(*inputs));
		else builder.bind(std::apply(F{}, *inputs).bind(builder));
	}
	// The modifier always owns a region. Scaling cannot leak to an outer
	// modifier or sibling; independently updated children inherit it on mount.
	struct Scaled
	{
		auto operator()(auto const& child, double factor) const
		{
			return Expression{[&child, factor](Builder& out)
				{
					double scale = out.scale * factor;
					if (std::isfinite(scale) && scale > 0) out.scale = scale;
					else out.reject({Errc::invalid, "layout scale"});
					return std::remove_cvref_t<decltype(child)>(child).bind(out);
				}};
		}
	};

	struct Inline
	{
		auto operator()(auto const& expression) const
		{
			return expression;
		}
	};

	template <class Key>
	struct Provide
	{
		auto operator()(auto const& child, EnvironmentValue<Key> const& value) const
		{
			using Property = Observable<EnvironmentValue<Key>>;
			auto& source = Observer::current().retain<Property>(&environment_key<Key>, [&] { return Property(value); });
			source.set(value);
			return child;
		}
	};

	template <class Trigger>
	struct Animated
	{
		inline static char key;
		auto operator()(auto const& child, Animation timing, Trigger const& value) const
		{
			auto& owner = Observer::current();
			bool first = false;
			auto& last = owner.retain<Trigger>(&key,
				[&]
				{
					first = true;
					return value;
				});
			if ((first && timing.initial) || last != value)
			{
				last = value;
				owner.motion = std::make_shared<Animation const>(timing);
			}
			return child;
		}
	};

	// Deducing this keeps chained modifiers concrete even on component calls.
	struct Decorated
	{
		auto operator()(auto const& primary, auto const& secondary, ir::Decoration style) const;
	};

	struct FontDefaults
	{
		static constexpr Font initial{};
	};
	struct InkDefaults
	{
		static constexpr Color initial{0xffffffff};
	};
	struct FieldDefaults
	{
		static constexpr TextFieldStyle initial{};
	};

	template <class Label, class Style = std::monostate>
	struct Interactive;

	template <class Label, class Value>
	struct Tagged;

	struct [[clang::annotate("retinue", dialect::Role::content)]] Modifiers
	{
		auto tag(this auto self, auto value)
		{
			return Tagged<decltype(self), decltype(value)>{{}, std::move(self), std::move(value)};
		}
		auto modifier(this auto self, auto transform)
		{
			return transform.body(std::move(self));
		}
		auto id(this auto self, std::uint64_t key)
		{
			return Expression{[child = std::move(self), key](Builder& out) mutable
				{
					auto first = out.cursor();
					std::move(child).keyed(out, out.site(), key);
					return ir::leaf(ir::Mount{first, out.cursor() - first});
				}};
		}
		auto font(this auto self, Font style)
		{
			return std::move(self).template environment<FontDefaults>(style);
		}
		auto font(this auto self, double size)
		{
			return std::move(self).font(Font{size});
		}
		auto layoutScale(this auto self, double factor)
		{
			return Invocation<Scaled, decltype(self), double>{{}, {std::move(self), factor}};
		}
		auto foregroundStyle(this auto self, Color color)
		{
			return std::move(self).template environment<InkDefaults>(color);
		}
		auto textFieldStyle(this auto self, TextFieldStyle style)
		{
			return std::move(self).template environment<FieldDefaults>(style);
		}
		auto onSubmit(
			this auto self, [[clang::annotate("retinue", dialect::Role::retained)]] std::invocable auto handler)
		{
			return std::move(self).template environment<SubmitKey>(
				std::make_shared<std::function<void()> const>(std::move(handler)));
		}
		template <std::equality_comparable Value>
		auto animation(this auto self, Animation timing, Value value)
		{
			return Invocation<Animated<Value>, decltype(self), Animation, Value>{
				{}, {std::move(self), timing, std::move(value)}};
		}
		auto transition(this auto self, Transition transition)
		{
			return Expression{[view = std::move(self), transition](detail::Builder& out) mutable
				{
					auto range = std::move(view).bind(out);
					static_assert(std::same_as<decltype(range.data), ir::Mount>,
						"apply transition to a component, conditional or keyed collection");
					range.data.transition = transition;
					return range;
				}};
		}
		auto wrap(this auto self, auto operation)
		{
			return Expression{[view = std::move(self), op = std::move(operation)](detail::Builder& out) mutable
				{
					if constexpr (std::same_as<decltype(op), ir::Frame>)
					{
						// Fixed proposals are known before layout. Flexible content
						// can always use its source without blocking for measurement.
						auto previous = out.imageProposal;
						if (op.width.minimum == op.width.maximum) out.imageProposal.width = op.width.minimum;
						if (op.height.minimum == op.height.maximum) out.imageProposal.height = op.height.minimum;
						auto child = std::move(view).bind(out);
						out.imageProposal = previous;
						return ir::block(std::move(op), std::tuple{std::move(child)});
					}
					else return ir::block(std::move(op), std::tuple{std::move(view).bind(out)});
				}};
		}
		template <ir::LandmarkName Name>
		auto inspectionID(this auto self)
		{
			return Expression{[view = std::move(self)](detail::Builder& out) mutable
				{
					auto bound = std::move(view).bind(out);
					return ir::Named<Name, decltype(bound)>{std::move(bound)};
				}};
		}
		auto frame(this auto self, FrameOptions options)
		{
			auto axis = [](std::optional<double> fixed, double min, double max)
			{
				return ir::Frame::Axis{fixed.value_or(min), fixed.value_or(max)};
			};
			return std::move(self).wrap(ir::Frame{axis(options.width, options.minWidth, options.maxWidth),
				axis(options.height, options.minHeight, options.maxHeight), options.alignment});
		}
		auto anchored(this auto self, PopoverPlacement placement, Size within, double inset = 0)
		{
			return std::move(self).wrap(ir::Anchored{placement, within, inset});
		}
		auto offset(this auto self, Point delta)
		{
			return std::move(self).wrap(ir::Offset{delta});
		}
		// Center an intrinsically sized child inside the given surface without
		// measuring its content twice or baking its extent into the parent.
		auto position(this auto self, Point center, Size within)
		{
			return std::move(self).wrap(ir::Position{center, within});
		}
		auto reveal(this auto self, double amount, VerticalAlignment edge = VerticalAlignment::top)
		{
			return std::move(self).wrap(ir::Reveal{std::clamp(amount, 0., 1.), edge}).clipped();
		}
		auto fixedSize(this auto self, ir::Ideal axes = {true, true})
		{
			return std::move(self).wrap(axes);
		}
		auto hidden(this auto self, bool hidden = true)
		{
			return std::move(self).opacity(hidden ? 0. : 1.);
		}
		auto width(this auto self, double value)
		{
			return std::move(self).frame({value, {}});
		}
		auto height(this auto self, double value)
		{
			return std::move(self).frame({{}, value});
		}
		auto padding(this auto self, EdgeInsets insets)
		{
			return std::move(self).wrap(insets);
		}
		auto padding(this auto self, Edge edge, double amount)
		{
			return std::move(self).padding(
				EdgeInsets{has(edge, Edge::top) ? amount : 0., has(edge, Edge::trailing) ? amount : 0.,
					has(edge, Edge::bottom) ? amount : 0., has(edge, Edge::leading) ? amount : 0.});
		}
		auto padding(this auto self, double all)
		{
			return std::move(self).padding({all, all, all, all});
		}
		auto background(this auto self, Color color, Background style = {})
		{
			return std::move(self).wrap(ir::Backdrop{color, style.cornerRadius, style.inset});
		}
		auto decoration(this auto self, ir::Decoration style)
		{
			return [view = std::move(self), style]<std::derived_from<Modifiers> Other>(Other other) mutable
			{
				return Invocation<Decorated, decltype(view), Other, ir::Decoration>{
					{}, {std::move(view), std::move(other), style}};
			};
		}
		auto background(this auto self, Alignment alignment = {})
		{
			return std::move(self).decoration({DecorationKind::background, alignment});
		}
		auto overlay(this auto self, Alignment alignment = {})
		{
			return std::move(self).decoration({DecorationKind::overlay, alignment});
		}
		auto mask(this auto self, Alignment alignment = {})
		{
			return std::move(self).decoration({DecorationKind::mask, alignment});
		}
		auto clipShape(this auto self, auto shape)
		{
			return std::move(self).mask()(shape.fill(Color{0xffffffff}));
		}
		auto border(this auto self, Color color, Border style = {})
		{
			return std::move(self).wrap(ir::Border{color, style.width, style.cornerRadius});
		}
		auto innerShadow(this auto self, Color color, InnerShadow style = {})
		{
			return std::move(self).wrap(ir::InnerShadow{color, style.blur, style.spread, style.cornerRadius});
		}
		auto opacity(this auto self, double alpha)
		{
			return std::move(self).wrap(ir::Opacity{alpha});
		}
		auto clipped(this auto self, Edge edges = Edge::all)
		{
			return std::move(self).wrap(ir::Clip{edges});
		}
		auto allowsHitTesting(this auto self, bool enabled)
		{
			using enum ir::HitTesting::Mode;
			return std::move(self).wrap(ir::HitTesting{enabled ? normal : passThrough});
		}
		auto disabled(this auto self, bool disabled = true)
		{
			return Expression{[child = std::move(self), disabled](Builder& out) mutable
				{
					auto index = out.cursor();
					auto enabled = !disabled && isEnabled();
					std::move(child).template environment<EnabledKey>(enabled).keyed(out, out.site(), 0);
					using Mode = ir::HitTesting::Mode;
					return ir::block(ir::HitTesting{disabled ? Mode::disabled : Mode::normal},
						std::tuple{ir::leaf(ir::Mount{index})});
				}};
		}
		auto focusSection(this auto self, FocusSection section = {})
		{
			return Expression{[child = std::move(self), section](Builder& out) mutable
				{
					auto index = out.cursor();
					std::move(child).keyed(out, out.site(), 0);
					using Mode = ir::HitTesting::Mode;
					auto mode = section.isDefault ? Mode::primarySection : Mode::section;
					return ir::block(ir::HitTesting{mode}, std::tuple{ir::leaf(ir::Mount{index})});
				}};
		}
		auto inputScope(this auto self, ir::HitTesting::Mode mode,
			[[clang::annotate("retinue", dialect::Role::retained)]] std::invocable auto action)
		{
			return Expression{[child = std::move(self), mode, fn = std::move(action)](Builder& out) mutable
				{
					auto index = out.cursor();
					std::move(child).keyed(out, out.site(), 0);
					Callbacks callbacks;
					if (mode != ir::HitTesting::Mode::normal)
						callbacks.activate = [fn = std::move(fn)](Rect) mutable
						{
							fn();
						};
					auto token = out.listen(std::move(callbacks));
					return ir::block(ir::HitTesting{mode, mode == ir::HitTesting::Mode::normal ? Action{} : token},
						std::tuple{ir::leaf(ir::Mount{index})});
				}};
		}
		// A modal cover retains the owner's footprint but never its actions.
		auto covered(this auto self, bool presented,
			[[clang::annotate("retinue", dialect::Role::retained)]] std::invocable auto onDismiss)
		{
			using enum ir::HitTesting::Mode;
			return std::move(self).inputScope(presented ? dismiss : normal, std::move(onDismiss));
		}
		template <class Key>
		auto environment(this auto self, EnvironmentValue<Key> value)
		{
			return Invocation<Provide<Key>, decltype(self), EnvironmentValue<Key>>{
				{}, {std::move(self), std::move(value)}};
		}
		auto onContextMenu(
			this auto self, [[clang::annotate("retinue", dialect::Role::retained)]] std::invocable<Rect> auto handler)
		{
			return Interactive<decltype(self)>{{}, std::move(self), Role::context, {.context = std::move(handler)}};
		}
		auto onTapGesture(
			this auto self, [[clang::annotate("retinue", dialect::Role::retained)]] std::invocable auto handler)
		{
			return Interactive<decltype(self)>{
				{}, std::move(self), Role::pointer, {.activate = [fn = std::move(handler)](Rect) mutable { fn(); }}};
		}
		auto onHover(
			this auto self, [[clang::annotate("retinue", dialect::Role::retained)]] std::invocable<bool> auto handler)
		{
			return Interactive<decltype(self)>{{}, std::move(self), Role::hover, {.hover = std::move(handler)}};
		}
		auto help(this auto self, std::string text)
		{
			return Expression{[child = std::move(self), text = std::move(text)](Builder& out) mutable
				{
					auto id = text.empty() ? out.omitListener() : out.listen(std::move(text));
					return ir::block(Handler{id, Role::anchor}, std::tuple{std::move(child).bind(out)});
				}};
		}
		template <class Key>
		auto hoverSource(this auto self, HoverState<Key> state, std::type_identity_t<Key> value, bool enabled = true)
		{
			return Expression{[child = std::move(self), state, value = std::move(value), enabled](Builder& out) mutable
				{
					Action id{};
					if (enabled)
					{
						id = out.listen(EventTable::Attachment{
							[state, value = std::move(value), s = out.scale](std::optional<HoverAnchor> hit)
							{
								if (!hit)
								{
									state.active.set({});
									return;
								}
								auto r = hit->visible;
								state.active.set(typename HoverState<Key>::Active{
									value, {r.x / s, r.y / s, r.width / s, r.height / s}, hit->action});
							}});
					}
					else out.omitListener();
					return ir::block(Handler{id, Role::anchor}, std::tuple{std::move(child).bind(out)});
				}};
		}
		auto hoverContent(this auto self, auto const& active)
		{
			return std::move(self).wrap(Handler{active.source, Role::continuation});
		}
		auto gesture(this auto self, DragGesture drag, GestureOptions options = {})
		{
			return Expression{[child = std::move(self),
								  gesture = options.isEnabled ? std::make_shared<DragGesture const>(std::move(drag)) :
								                                nullptr](Builder& out) mutable
				{
					auto action = gesture ? out.listen(Callbacks{.drag = std::move(gesture)}) : out.omitListener();
					return ir::block(Handler{action, action.command ? Role::pointer : Role::anchor},
						std::tuple{std::move(child).bind(out)});
				}};
		}
		template <class T>
		auto focused(this auto self, FocusState<T> state, std::type_identity_t<T> equals = true)
		{
			auto link = std::make_shared<FocusLink>(FocusLink{[state, equals] { return state() == equals; },
				[state, equals](bool active)
				{
					if (active) state.set(equals);
					else if (state() == equals) state.set(T{});
				}});
			return std::move(self).template environment<FocusKey>(std::move(link));
		}
		auto scrollTarget(this auto self, std::uint64_t id)
		{
			return std::move(self).wrap(ir::ScrollTarget{id});
		}
		auto blocksPointerEvents(this auto self)
		{
			return std::move(self).wrap(Handler{{}, Role::pointer});
		}
	};

	template <class Label, class Value>
	struct Tagged : Modifiers
	{
		Label label;
		Value value;
	};

	// Only styles that read interaction state need a separate update boundary.
	struct StyledButton
	{
		auto operator()(auto const& button) const
		{
			return Expression{[&button](Builder& out)
				{
					auto callbacks = button.callbacks;
					callbacks.style = &Observer::current();
					auto id = out.listen(std::move(callbacks));
					auto content = button.style.body(button.label, out.buttonState(id));
					return ir::block(Handler{id, button.role, bool(button.callbacks.context)},
						std::tuple{std::move(content).bind(out)});
				}};
		}
	};

	template <class Label, class Style>
	struct Interactive : Modifiers
	{
		Label label;
		Role role;
		Callbacks callbacks;
		[[no_unique_address]] Style style{};

		auto onContextMenu([[clang::annotate("retinue", dialect::Role::retained)]] std::invocable<Rect> auto handler) &&
		{
			callbacks.context = std::move(handler);
			return std::move(*this);
		}
		auto onHover([[clang::annotate("retinue", dialect::Role::retained)]] std::invocable<bool> auto handler) &&
		{
			callbacks.hover = std::move(handler);
			return std::move(*this);
		}
		auto buttonStyle(auto next) &&
		{
			if constexpr (requires { next.body(label, ButtonState{}); })
			{
				return Interactive<Label, decltype(next)>{
					{}, std::move(label), role, std::move(callbacks), std::move(next)};
			}
			else
			{
				auto styled = next.body(std::move(label));
				return Interactive<decltype(styled)>{{}, std::move(styled), role, std::move(callbacks)};
			}
		}
		auto bind(Builder& out) &&
		{
			if constexpr (std::same_as<Style, std::monostate>)
			{
				bool menu = bool(callbacks.context);
				auto id = out.listen(std::move(callbacks));
				return ir::block(Handler{id, role, menu}, std::tuple{std::move(label).bind(out)});
			}
			else
			{
				auto index = out.cursor();
				std::move(*this).keyed(out, out.site(), 0);
				return ir::leaf(ir::Mount{index});
			}
		}
		void keyed(Builder& b, std::size_t site, std::uint64_t key) &&
		{
			using Body = std::conditional_t<std::same_as<Style, std::monostate>, Inline, StyledButton>;
			b.mount<Body>({site, key}, std::tuple{std::move(*this)});
		}
	};

	template <class F>
	struct Expression : Modifiers
	{
		explicit Expression(F f) : build(std::move(f)) {}
		auto bind(detail::Builder& out) &&
		{
			return build(out);
		}
		void keyed(Builder& b, std::size_t site, std::uint64_t key) &&
		{
			b.mount<Inline>({site, key}, std::tuple{std::move(*this)});
		}
		F build;
	};

	// A decoration's size proposal is the measured size of the primary, not
	// the enclosing view's proposal. Give this dependency its own region.
	inline auto Decorated::operator()(auto const& primary, auto const& secondary, ir::Decoration style) const
	{
		return Expression{[&primary, &secondary, style](Builder& out)
			{
				auto mount = [&](auto child)
				{
					auto index = out.cursor();
					std::move(child).keyed(out, out.site(), 0);
					return ir::leaf(ir::Mount{index});
				};
				return ir::block(style, std::tuple{mount(primary), mount(secondary)});
			}};
	}
} // namespace retinue::ui::detail

export namespace retinue::ui
{
	class ViewTree
	{
	public:
		template <class F, class... Args>
		explicit ViewTree(std::unique_ptr<detail::Call<F, Args...>> root) : root_(std::move(root))
		{
			displayScale(1);
		}
		enum class Activation
		{
			primary,
			context
		};
		bool activate(Action action, Rect bounds = {}, Activation mode = Activation::primary) const
		{
			auto* entry = root_->events->find<detail::Callbacks>(action);
			if (!entry) return false;
			auto& callback = mode == Activation::context ? entry->context : entry->activate;
			if (!callback) return false;
			auto s = entry->scale;
			callback({bounds.x / s, bounds.y / s, bounds.width / s, bounds.height / s});
			return true;
		}
		void keyboardFocus(std::optional<Action> target) const
		{
			auto& events = *root_->events;
			if (target == events.keyboardFocus) return;
			auto previous = std::exchange(events.keyboardFocus, target);
			for (auto id : {previous, target})
			{
				if (!id) continue;
				auto* entry = events.find<detail::Callbacks>(*id);
				if (entry && entry->style) entry->style->invalidate();
			}
		}
		void pointer(std::optional<Action> target, bool pressed, std::span<Action const> regions = {},
			std::optional<HoverAnchor> anchor = {}, Time now = std::chrono::steady_clock::now()) const
		{
			auto& events = *root_->events;
			events.attach(anchor);
			// Resolve text on the owner, not in the worker layout. Reconciliation
			// also runs with a stationary pointer as rows move or are replaced.
			auto const& current = events.help();
			auto text = anchor && !pressed ? events.find<std::string>(anchor->action) : nullptr;
			if (text)
			{
				if (!current || current->anchor != *anchor || current->text != *text)
					events.help.set(detail::EventTable::Help{*anchor, *text, now});
			}
			else if (current) events.help.set({});
			if (!std::ranges::equal(events.regions, regions))
			{
				auto edge = [&](Action id, bool inside)
				{
					auto* entry = events.find<detail::Callbacks>(id);
					if (entry && entry->hover) entry->hover(inside);
				};
				for (auto it = events.regions.rbegin(); it != events.regions.rend(); ++it)
					if (!std::ranges::contains(regions, *it)) edge(*it, false);
				for (auto id : regions)
					if (!std::ranges::contains(events.regions, id)) edge(id, true);
				events.regions.assign(regions.begin(), regions.end());
			}
			if (events.hovered == target && events.pressed == pressed) return;
			auto before = std::exchange(events.hovered, target);
			events.pressed = pressed;
			auto notify = [&](Action id, bool inside)
			{
				auto* entry = events.find<detail::Callbacks>(id);
				if (!entry) return;
				if (entry->style) entry->style->invalidate();
				if (before != target && entry->hover) entry->hover(inside);
			};
			if (before && before != target) notify(*before, false);
			if (target) notify(*target, true);
		}
		struct Drag
		{
			std::shared_ptr<DragGesture const> gesture;
			DragValue value;
			double scale;
			bool changed{};
			void move(Point point)
			{
				value.location = {point.x / scale, point.y / scale};
				if (!changed && !gesture->reached(value)) return;
				changed = true;
				gesture->change(value);
			}
			void finish(std::optional<Point> release)
			{
				if (changed && release)
				{
					value.location = {release->x / scale, release->y / scale};
					gesture->finish(value);
				}
				else if (changed) gesture->finish({});
			}
		};
		[[nodiscard]] std::optional<Drag> beginDrag(Action action, Point origin, Point point) const
		{
			auto* entry = root_->events->find<detail::Callbacks>(action);
			if (!entry || !entry->drag) return {};
			auto s = entry->scale;
			Point start{point.x / s, point.y / s};
			return Drag{entry->drag, {{origin.x / s, origin.y / s}, start, start}, s};
		}
		using FocusBinding = std::shared_ptr<detail::FocusLink const>;
		[[nodiscard]] FocusBinding focusLink(Action action) const
		{
			auto& links = root_->events->focus;
			auto it = links.find(action.subject);
			return it != links.end() && it->second.action == action ? it->second.link : nullptr;
		}
		[[nodiscard]] std::optional<Action> requestedFocus(bool retry = false) const
		{
			auto& events = *root_->events;
			if (!std::exchange(events.focus_changed, false) && !retry) return {};
			for (auto& [_, item] : events.focus)
				if (item.link->selected()) return item.action;
			return {};
		}
		[[nodiscard]] Scroll* scroll(Action action) const
		{
			return root_->events->find<Scroll>(action);
		}
		[[nodiscard]] std::optional<TextInput> editor(Action action) const
		{
			if (auto* editor = root_->events->find<detail::EditorBinding>(action)) return editor->input;
			return {};
		}
		bool submit(Action action, TextInput const& input) const
		{
			auto* field = root_->events->find<detail::EditorBinding>(action);
			if (!field || field->input != input || !field->submit) return false;
			(*field->submit)();
			return true;
		}
		[[nodiscard]] bool pending() const
		{
			return root_->observer.pending;
		}
		[[nodiscard]] bool animating() const
		{
			return !root_->events->frames.empty();
		}
		[[nodiscard]] std::optional<Time> deadline() const
		{
			std::optional<Time> next;
			for (auto const& [_, wake] : root_->events->clocks)
				if (!next || wake.due < *next) next = wake.due;
			return next;
		}
		void displayScale(double scale)
		{
			auto& density = root_->observer.retain<Observable<double>>(
				&detail::environment_key<DisplayScale>, [=] { return Observable(scale); });
			density.set(scale);
		}
		[[nodiscard]] Result<ir::Snapshot> update(
			Time now = std::chrono::steady_clock::now(), bool reduced_motion = false)
		{
			auto& table = *root_->events;
			table.now = now;
			// A policy change must also wake motion readers with no pending tick.
			auto& motion = root_->observer.retain<Observable<bool>>(
				&detail::environment_key<detail::ReducedMotionKey>, [=] { return Observable(reduced_motion); });
			motion.set(reduced_motion);
			for (auto* owner : table.frames)
				if (!owner->dirty) owner->invalidate();
			for (auto& [owner, wake] : table.clocks)
				if (wake.due <= now) owner->invalidate();
			return root_->update();
		}

	private:
		std::unique_ptr<detail::Instance> root_;
	};

} // namespace retinue::ui

namespace retinue::ui::detail
{
	template <class F, class... Args>
	struct Invocation : Modifiers
	{
		std::tuple<Args...> inputs;
		auto bind(detail::Builder& builder) &&
		{
			auto index = builder.cursor();
			builder.mount<F>({builder.site(), 0}, std::move(inputs));
			return ir::leaf(ir::Mount{index});
		}
		void keyed(detail::Builder& builder, std::size_t site, std::uint64_t key) &&
		{
			builder.mount<F>({site, key}, std::move(inputs));
		}
		[[nodiscard]] ViewTree mount() &&
		{
			return ViewTree(std::make_unique<detail::Call<F, Args...>>(nullptr, std::move(inputs)));
		}
	};

	template <class F>
	struct Factory
	{
		template <class... Args>
		auto operator()(Args... args) const
		{
			return Invocation<F, Args...>{{}, {std::move(args)...}};
		}
	};

	template <class F>
		requires std::is_empty_v<F> && std::default_initializable<F>
	consteval auto factory(F)
	{
		return Factory<F>{};
	}

} // namespace retinue::ui::detail

export namespace retinue::ui
{
	// Views are short-lived values. Only their mounted identities own storage.
	struct [[clang::annotate("retinue", dialect::Role::view)]] View : detail::Modifiers
	{
		template <class T>
			requires std::same_as<T, View>
		friend constexpr bool operator==(T const&, T const&)
		{
			return true;
		}

		// A compiled view supplies this same operation out of line. Its callers
		// instantiate the mount for the inputs, never the implementation's tree.
		struct Projection
		{
			detail::Builder& builder;
			void operator()(auto content) const
			{
				builder.bind(std::move(content).bind(builder));
			}
		};
		void retinueProject(this auto const& view, Projection out)
		{
			out(view.body());
		}

		auto bind(this auto self, detail::Builder& builder)
		{
			return detail::Factory<detail::Body>{}(std::move(self)).bind(builder);
		}
		void keyed(this auto self, detail::Builder& builder, std::size_t site, std::uint64_t key)
		{
			detail::Factory<detail::Body>{}(std::move(self)).keyed(builder, site, key);
		}
		[[nodiscard]] ViewTree mount(this auto self)
		{
			return detail::Factory<detail::Body>{}(std::move(self)).mount();
		}
	};
} // namespace retinue::ui
