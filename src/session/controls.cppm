module;

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

export module retinue.controls;
export import retinue.surface;

export namespace retinue::session
{

	struct Pointer
	{
		enum class Phase
		{
			move,
			leave,
			press,
			release,
			cancel
		};
		Phase phase;
		ui::Point position{};
		ui::PointerButton button{};
		std::uint32_t serial{};
	};

	struct Wheel
	{
		ui::Point position;
		double delta;
		bool detents;
	};

	struct Key
	{
		enum class Code
		{
			other,
			tab,
			enter,
			space,
			escape,
			backspace,
			del,
			left,
			right,
			up,
			down,
			home,
			end,
			select_all,
			copy,
			cut,
			paste,
			context_menu,
			section,
			page_up,
			page_down
		};
		Code code;
		std::uint32_t symbol;
		std::string text;
		bool pressed;
		bool shift{}, control{}, alt{}, repeat{};
		std::uint32_t serial{};
	};

	// A cursor belongs to its control. Movement neither commits the value nor
	// moves keyboard focus away from a text field offering suggestions.
	template <class Eligible = decltype([](unsigned) { return true; })>
	[[nodiscard]] std::optional<unsigned> choice_index(
		Key const& key, unsigned current, unsigned count, Eligible eligible = {}, bool edges = true)
	{
		if (!key.pressed || key.shift || key.control || key.alt || !count) return {};
		using enum Key::Code;
		bool first = edges && key.code == home;
		bool last = edges && key.code == end;
		if (!first && !last && key.code != up && key.code != down) return {};
		bool forward = first || key.code == down;
		auto index = first ? 0 : last ? count - 1 : current;
		if (index >= count) index = forward ? 0 : count - 1;
		else if (!first && !last && (forward ? index + 1 < count : index > 0)) index = forward ? index + 1 : index - 1;
		for (;;)
		{
			if (eligible(index)) return index;
			if (forward ? index + 1 >= count : !index) break;
			index = forward ? index + 1 : index - 1;
		}
		if (current < count && eligible(current)) return current;
		return {};
	}

	struct Paste
	{
		std::uint64_t ticket;
		std::string text;
	};

	struct Clipboard
	{
		virtual ~Clipboard() = default;
		virtual bool offer(std::string_view text, std::uint32_t serial) = 0;
		virtual bool read(std::uint64_t ticket) = 0;
	};

	struct Compose
	{
		std::optional<std::string> commit;
		std::string preedit;
		std::optional<std::uint32_t> cursor;
		std::uint32_t before{}, after{};
		std::optional<ui::TextInput> destination;
	};

	// Returning a temporary keyboard lease is not a loss of pointer ownership.
	struct KeyboardFocus
	{
		bool active;
		bool returned{};
	};
	using Event = std::variant<Pointer, Wheel, Key, Compose, KeyboardFocus, Paste>;

	// Only unconsumed host shortcuts and focus changes need a controller.
	struct Controller
	{
		virtual ~Controller() = default;
		virtual bool capture_keyboard() const
		{
			return false;
		}
		// Single-line editors may delegate navigation and submission to a
		// suggestion list before unhandled keys reach the enclosing scroll view.
		virtual bool editor_key(ui::TextInput const&, Key const&)
		{
			return false;
		}
		// An accepted window switch returns the editor lease, not the pointer grab.
		virtual bool window_shortcut(Key const&)
		{
			return false;
		}
		virtual void receive(Event const&, ui::Interaction const&, bool) {}

	protected:
		[[nodiscard]] bool copy_text(std::string_view text) const
		{
			return activation_.clipboard && activation_.clipboard->offer(text, activation_.serial);
		}

	private:
		friend class Controls;
		struct Activation
		{
			Clipboard* clipboard{};
			std::uint32_t serial{};
		} activation_;
	};

	class Controls
	{
	public:
		explicit Controls(Controller& controller, Clipboard* clipboard = nullptr)
			: controller_(controller), clipboard_(clipboard)
		{
		}

		void attach(ui::ViewTree* tree)
		{
			clear();
			tree_ = tree;
		}

		[[nodiscard]] std::optional<ui::TextInput> const& editor() const
		{
			return editor_;
		}
		[[nodiscard]] bool moving() const
		{
			return moving_.has_value();
		}
		[[nodiscard]] bool needs_keyboard(ui::Interaction const& input) const
		{
			return editor_ || retry_focus_ || input.keyboard_focus() || controller_.capture_keyboard();
		}
		void tick(ui::Time now)
		{
			if (!moving_) return;
			auto* scroll = tree_ ? tree_->scroll(*moving_) : nullptr;
			if (scroll) scroll->tick(now);
			if (!scroll || !scroll->moving()) moving_.reset();
		}
		// A focus request is meaningful only against the accepted geometry.
		void presented(ui::Interaction& input, ui::Time now = ui::Time::clock::now())
		{
			if (tree_)
			{
				auto action = tree_->requestedFocus(std::exchange(retry_focus_, false));
				auto& frame = input.accepted();
				bool changing = action && (!input.focus() || input.focus()->target.handler.action != *action);
				bool revealing = frame && frame->publishScroll(*tree_, changing ? action : std::nullopt);
				if (changing)
				{
					// A rebuilt link for the old button must not reselect it
					// while the destination is entering or scrolling into view.
					input.requestFocus({});
					if (!revealing) input.requestFocus(action);
					retry_focus_ = revealing || (frame && frame->effects && !input.focus());
				}
				else if (!action && focus_link_ && !focus_link_->selected())
				{
					input.requestFocus({});
				}
			}
			reconcile(input, now);
		}
		void reconcile(ui::Interaction const& input, ui::Time now = ui::Time::clock::now())
		{
			auto& focus = input.focus();
			std::optional<ui::Action> destination;
			if (focus) destination = focus->target.handler.action;
			if (tree_) tree_->keyboardFocus(input.keyboard_focus() ? destination : std::nullopt);
			auto link = tree_ && destination ? tree_->focusLink(*destination) : nullptr;
			if (destination != focused_ || link != focus_link_)
			{
				if (focus_link_ && (destination != focused_ || !link)) focus_link_->assign(false);
				focused_ = destination;
				focus_link_ = std::move(link);
				if (focus_link_) focus_link_->assign(true);
			}
			std::optional<ui::TextInput> next;
			if (tree_ && focus && focus->target.handler.role == ui::Role::editor)
				next = tree_->editor(focus->target.handler.action);
			if (next != editor_)
			{
				pending_.reset();
				if (editor_) editor_->focus(false);
				editor_ = std::move(next);
				if (editor_) editor_->focus(true);
			}
			auto& capture = input.captured().control;
			if (!capture) drop_drag();
			// A grab owns motion until release. Keep the raw pick current for
			// release, but don't start hover interactions underneath a drag.
			if (drag_ || gesture_ || (capture && capture->field))
			{
				if (tree_) tree_->pointer({}, false);
				return;
			}
			std::optional<ui::Action> hovered;
			if (auto& hit = input.hover().control) hovered = hit->target.handler.action;
			if (tree_) tree_->pointer(hovered, input.pressed(), input.hover().regions, input.hover().anchor, now);
		}

		Status deliver(ui::Interaction& input, Event const& event, ui::Time now)
		{
			std::optional<ui::Action> activation;
			std::optional<ui::Rect> menu_bounds;
			bool handled = false;
			if (auto button = std::get_if<Pointer>(&event))
			{
				if (button->phase == Pointer::Phase::press) retry_focus_ = false;
				if (button->phase == Pointer::Phase::release && button->button == ui::PointerButton::secondary &&
					input.captured().control)
					menu_bounds = input.captured().control->visible;
				activation = pointer(input, *button, now);
				handled = activation.has_value() || input.captured().control.has_value();
			}
			else if (auto axis = std::get_if<Wheel>(&event))
			{
				input.move(axis->position);
				if (auto& area = input.hover().scroll)
				{
					if (auto scroll = tree_ ? tree_->scroll(area->action) : nullptr)
					{
						if (axis->detents) scroll->wheel(axis->delta, area->maximum, now);
						else scroll->pixels(axis->delta, area->maximum);
						if (scroll->moving()) moving_ = area->action;
						handled = true;
					}
				}
			}
			else if (auto key = std::get_if<Key>(&event); key && key->pressed)
			{
				if (controller_.capture_keyboard())
				{
					controller_.receive(event, input, false);
					return {};
				}
				using enum Key::Code;
				if (key->code == section && !key->alt && !key->control && !key->repeat &&
					!(editor_ && editor_->composing()))
				{
					handled = input.nextSection(key->shift);
				}
				else if (key->code == tab && !key->alt && !key->control)
				{
					handled = input.tab(key->shift);
				}
				else if (key->code == context_menu && !key->repeat && tree_ && input.focus())
				{
					auto& target = *input.focus();
					handled = tree_->activate(
						target.target.handler.action, target.visible, ui::ViewTree::Activation::context);
				}
				else if (editor_)
				{
					auto result = edit(*key, input);
					if (!result) return std::unexpected(result.error());
					handled = *result;
					if (!handled && key->code == enter && !key->control && !key->alt && tree_ && input.focus())
						handled = key->repeat || tree_->submit(input.focus()->target.handler.action, *editor_);
					if (!handled && !editor_->composing()) handled = controller_.editor_key(*editor_, *key);
				}
				else if (auto& focus = input.focus();
					focus && !key->repeat && (key->code == enter || key->code == space) && !key->alt && !key->control)
				{
					activation = focus->target.handler.action;
					handled = true;
				}
				if (!handled && !key->control && !key->alt && !(editor_ && editor_->composing()))
					handled = scroll_key(key->code, input, now);
				if (!handled && !key->repeat && !(editor_ && editor_->composing()) && controller_.window_shortcut(*key))
				{
					input.requestFocus({});
					handled = true;
				}
			}
			else if (auto paste = std::get_if<Paste>(&event))
			{
				if (!pending_ || paste->ticket != pending_->ticket) return {};
				auto request = *pending_;
				pending_.reset();
				if (!editor_ || editor_->revision() != request.revision || editor_->composing() ||
					editor_->selection() != request.range)
					return {};
				auto line = std::string_view(paste->text);
				std::string normalized;
				if (!editor_->multiline()) line = line.substr(0, line.find_first_of("\r\n"));
				else if (line.find_first_of("\r\t") != std::string_view::npos)
				{
					normalized.reserve(line.size());
					char previous{};
					for (char ch : line)
					{
						if (ch == '\r') normalized += '\n';
						else if (ch == '\t') normalized += "    ";
						else if (ch != '\n' || previous != '\r') normalized += ch;
						previous = ch;
					}
					line = normalized;
				}
				// A malformed external offer must not end the window's event loop.
				handled = !line.empty() && editor_->commit(line).has_value();
			}
			else if (auto batch = std::get_if<Compose>(&event); batch && editor_)
			{
				if (batch->destination && batch->destination != editor_) return {};
				editor_->cancel();
				if (!editor_->secure() && (batch->before || batch->after))
				{
					auto status = editor_->erase_around(batch->before, batch->after);
					if (!status) return status;
				}
				if (batch->commit)
				{
					if (auto status = editor_->commit(*batch->commit); !status) return status;
				}
				if (auto status = editor_->preedit(batch->preedit, batch->cursor); !status) return status;
				handled = true;
			}
			else if (auto focus = std::get_if<KeyboardFocus>(&event); focus && !focus->active && !focus->returned)
			{
				retry_focus_ = false;
				input.blur();
			}
			reconcile(input, now);
			if (activation && tree_)
			{
				auto& hit = std::holds_alternative<Key>(event) ? input.focus() : input.hover().control;
				auto* pointer = std::get_if<Pointer>(&event);
				if (hit || menu_bounds)
				{
					// The selection offer must use this seat event, not the last
					// serial seen by another control or a future frame.
					auto* key = std::get_if<Key>(&event);
					auto previous = std::exchange(
						controller_.activation_, Controller::Activation{clipboard_, pointer ? pointer->serial :
																					key     ? key->serial :
																							  0u});
					tree_->activate(*activation, menu_bounds ? *menu_bounds : hit->visible,
						pointer && pointer->button == ui::PointerButton::secondary ? ui::ViewTree::Activation::context :
																					 ui::ViewTree::Activation::primary);
					controller_.activation_ = previous;
				}
			}
			controller_.receive(event, input, handled);
			return {};
		}

		void clear()
		{
			retry_focus_ = false;
			if (focus_link_) focus_link_->assign(false);
			focus_link_.reset();
			focused_.reset();
			if (editor_) editor_->focus(false);
			editor_.reset();
			pending_.reset();
			drop_drag();
			moving_.reset();
			if (tree_)
			{
				tree_->keyboardFocus({});
				tree_->pointer({}, false);
			}
		}

	private:
		bool scroll_key(Key::Code key, ui::Interaction const& input, ui::Time now)
		{
			using enum Key::Code;
			if (!tree_ || (key != page_up && key != page_down && key != up && key != down && key != home && key != end))
				return false;
			auto area = input.keyboard().scroll;
			if (!area) return false;
			auto* scroll = tree_->scroll(area->action);
			if (!scroll || scroll->dragging()) return false;
			if (key == home || key == end) scroll->set(key == home ? 0 : area->maximum);
			else
			{
				auto step = (key == up || key == down) ? 48 * area->scale : .8 * area->viewport.height;
				scroll->step(key == up || key == page_up ? -step : step, area->maximum, now);
			}
			if (scroll->moving()) moving_ = area->action;
			else if (moving_ == area->action) moving_.reset();
			return true;
		}

		void drop_drag(std::optional<ui::Point> release = {})
		{
			if (gesture_) gesture_->finish(release);
			gesture_.reset();
			if (drag_) drag_->release();
			drag_.reset();
		}

		std::optional<ui::Action> pointer(ui::Interaction& input, Pointer event, ui::Time now)
		{
			using enum Pointer::Phase;
			switch (event.phase)
			{
			case press:
			{
				if (input.captured().control) break;
				auto& hit = input.press(event.position, event.button);
				if (event.button == ui::PointerButton::primary && hit.raise.command && tree_)
					tree_->activate(hit.raise);
				reconcile(input, now);
				if (event.button == ui::PointerButton::primary && hit.control)
				{
					if (tree_ && !gesture_)
						gesture_ =
							tree_->beginDrag(hit.control->target.handler.action, hit.control->origin, event.position);
					if (hit.control->field && editor_) hit.control->place(*editor_, event.position);
					if (hit.control->target.handler.role == ui::Role::thumb && hit.scroll)
					{
						auto* scroll = tree_ ? tree_->scroll(hit.scroll->action) : nullptr;
						if (scroll && scroll->grab(*hit.scroll, event.position)) drag_ = *scroll;
					}
				}
				break;
			}
			case release:
			{
				auto action = input.release(event.position, event.button);
				if (!input.captured().control) drop_drag(event.position);
				return event.button == ui::PointerButton::middle ? std::nullopt : action;
			}
			case move:
			{
				auto& hit = input.move(event.position);
				if (drag_ && hit.scroll)
				{
					drag_->move(*hit.scroll, event.position);
				}
				else if (input.captured().control && editor_)
				{
					input.captured().control->place(*editor_, event.position, true);
				}
				else if (tree_ && gesture_ && input.captured().control)
				{
					gesture_->move(event.position);
				}
				break;
			}
			case leave:
				input.cancel();
				input.leave();
				break;
			case cancel: input.cancel(); break;
			}
			return {};
		}

		Result<bool> edit(Key const& key, ui::Interaction const& input)
		{
			using enum Key::Code;
			if (key.alt) return false;
			if (editor_->composing())
			{
				if (key.code == escape) editor_->cancel();
				return true;
			}
			if (key.control)
			{
				switch (key.code)
				{
				case select_all: editor_->select_all(); return true;
				case copy:
				case cut:
					if (editor_->secure() || !clipboard_ || key.repeat || editor_->selected().empty()) return true;
					if (clipboard_->offer(editor_->selected(), key.serial) && key.code == cut)
					{
						if (auto result = editor_->erase(); !result) return std::unexpected(result.error());
					}
					return true;
				case paste:
					if (clipboard_ && !key.repeat)
					{
						pending_.reset();
						if (clipboard_->read(++ticket_))
							pending_ = Request{ticket_, editor_->revision(), editor_->selection()};
					}
					return true;
				default: return false;
				}
			}
			switch (key.code)
			{
			case backspace:
			case del:
			{
				auto result = editor_->erase(key.code == del ? ui::Cursor::forward : ui::Cursor::back);
				if (!result) return std::unexpected(result.error());
				break;
			}
			case home: editor_->move(ui::Cursor::start, key.shift); break;
			case end: editor_->move(ui::Cursor::end, key.shift); break;
			case left: editor_->move(ui::Cursor::back, key.shift); break;
			case right: editor_->move(ui::Cursor::forward, key.shift); break;
			case up:
			case down:
			{
				auto& focus = input.focus();
				if (!editor_->multiline() || !focus || !focus->field) return false;
				editor_->move_row(*focus->field, key.code == up ? -1 : 1, key.shift);
				break;
			}
			case enter:
				if (!editor_->multiline()) return false;
				if (auto result = editor_->commit("\n"); !result) return std::unexpected(result.error());
				break;
			case tab:
			case escape: return false;
			default:
				if (key.text.empty()) return false;
				if (auto result = editor_->commit(key.text); !result) return std::unexpected(result.error());
			}
			return true;
		}

		struct Request
		{
			std::uint64_t ticket, revision;
			ui::Selection range;
		};
		ui::ViewTree* tree_{};
		Controller& controller_;
		Clipboard* clipboard_;
		std::uint64_t ticket_{};
		std::optional<Request> pending_;
		std::optional<ui::TextInput> editor_;
		std::optional<ui::Action> moving_;
		std::optional<ui::Scroll> drag_;
		std::optional<ui::ViewTree::Drag> gesture_;
		ui::ViewTree::FocusBinding focus_link_;
		std::optional<ui::Action> focused_;
		bool retry_focus_{};
	};

} // namespace retinue::session
