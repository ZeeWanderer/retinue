module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <linux/input-event-codes.h>
#include <optional>
#include <string>
#include <sys/mman.h>
#include <utility>
#include <variant>
#include <vector>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include "cursor-shape.h"
#include <xkbcommon/xkbcommon.h>
#include "text-input.h"

module retinue.wayland:seat_p;
import :clipboard_p;
import retinue.controls;
import retinue.loop;

namespace retinue::wayland::detail
{

	enum class Cursor
	{
		arrow,
		ns,
		ew,
		nwse,
		nesw
	};

	struct Inbox
	{
		wl_surface* surface{};
		wl_surface* keyboard{};
		std::vector<session::Event> events;
	};

	class Seat
	{
		using Pointer = session::Pointer;
		using Key = session::Key;
		using Clock = session::Poll::Clock;
		struct Axis
		{
			double pixels{};
			std::optional<double> steps, units;
		};
		struct Repeat
		{
			unsigned code;
			ui::Time next;
		};

		std::vector<Inbox*> targets_;
		wl_seat* seat_{};
		unsigned seat_id_{}, manager_id_{};
		wl_pointer* pointer_{};
		unsigned shapes_id_{};
		wp_cursor_shape_manager_v1* shapes_{};
		wp_cursor_shape_device_v1* cursor_{};
		wl_compositor* compositor_{};
		wl_shm* shm_{};
		wl_cursor_theme* theme_{};
		wl_surface* cursor_surface_{};
		unsigned enter_serial_{};
		std::optional<Cursor> shown_;
		wl_keyboard* keyboard_{};
		xkb_state* keys_{};
		Inbox *pointed_{}, *focused_{}, *entered_{};
		ui::Point position_{};
		Axis axis_;
		int rate_{}, delay_{};
		std::optional<Repeat> repeat_;
		zwp_text_input_manager_v3* manager_{};
		zwp_text_input_v3* ime_{};
		std::optional<ui::TextInput> editor_;
		unsigned serial_{};
		bool deferred_{};
		session::Compose batch_;
		std::optional<ui::Rect> caret_;
		ui::Selection selection_{};
		std::string surrounding_;

		static Seat& get(void* data)
		{
			return *static_cast<Seat*>(data);
		}
		Inbox* find(wl_surface* surface)
		{
			if (!surface) return nullptr;
			for (auto* item : targets_)
				if (item->surface == surface || item->keyboard == surface) return item;
			return nullptr;
		}
		void point(wl_fixed_t x, wl_fixed_t y)
		{
			position_ = {wl_fixed_to_double(x), wl_fixed_to_double(y)};
			if (pointed_) pointed_->events.emplace_back(Pointer{Pointer::Phase::move, position_});
		}
		void leave_pointer(bool cancel)
		{
			if (pointed_)
			{
				if (cancel) pointed_->events.emplace_back(Pointer{Pointer::Phase::cancel});
				pointed_->events.emplace_back(Pointer{Pointer::Phase::leave});
			}
			pointed_ = nullptr;
			shown_.reset();
			axis_ = {};
		}
		void leave_keyboard(bool returned = false)
		{
			clipboard.cancel_read();
			if (focused_) focused_->events.emplace_back(session::KeyboardFocus{false, returned});
			focused_ = nullptr;
			repeat_.reset();
		}
		void release_pointer()
		{
			leave_pointer(true);
			if (cursor_) wp_cursor_shape_device_v1_destroy(std::exchange(cursor_, nullptr));
			if (cursor_surface_) wl_surface_destroy(std::exchange(cursor_surface_, nullptr));
			if (theme_) wl_cursor_theme_destroy(std::exchange(theme_, nullptr));
			if (pointer_) wl_pointer_release(std::exchange(pointer_, nullptr));
		}
		void show_cursor(Cursor shape)
		{
			struct Icon
			{
				unsigned shape;
				char const* name;
				char const* legacy;
			};
			static constexpr std::array icons{Icon{WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT, "default", "left_ptr"},
				Icon{WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE, "ns-resize", "sb_v_double_arrow"},
				Icon{WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE, "ew-resize", "sb_h_double_arrow"},
				Icon{WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE, "nwse-resize", "bottom_right_corner"},
				Icon{WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE, "nesw-resize", "bottom_left_corner"}};
			auto& spec = icons[std::size_t(shape)];
			if (shapes_ && !cursor_) cursor_ = wp_cursor_shape_manager_v1_get_pointer(shapes_, pointer_);
			if (cursor_)
			{
				wp_cursor_shape_device_v1_set_shape(cursor_, enter_serial_, spec.shape);
				return;
			}
			if (!theme_) theme_ = wl_cursor_theme_load(nullptr, 24, shm_);
			if (!theme_) return;
			auto* icon = wl_cursor_theme_get_cursor(theme_, spec.name);
			if (!icon) icon = wl_cursor_theme_get_cursor(theme_, spec.legacy);
			if (!icon) icon = wl_cursor_theme_get_cursor(theme_, "left_ptr");
			if (!icon || !icon->image_count) return;
			auto* image = icon->images[0];
			auto* buffer = wl_cursor_image_get_buffer(image);
			if (!cursor_surface_) cursor_surface_ = wl_compositor_create_surface(compositor_);
			if (!cursor_surface_ || !buffer) return;
			wl_pointer_set_cursor(pointer_, enter_serial_, cursor_surface_, image->hotspot_x, image->hotspot_y);
			wl_surface_attach(cursor_surface_, buffer, 0, 0);
			wl_surface_damage_buffer(cursor_surface_, 0, 0, image->width, image->height);
			wl_surface_commit(cursor_surface_);
		}
		void release_keyboard()
		{
			leave_keyboard();
			if (keyboard_) wl_keyboard_release(std::exchange(keyboard_, nullptr));
			xkb_state_unref(std::exchange(keys_, nullptr));
			rate_ = 0;
		}
		void pointer_events()
		{
			static constexpr wl_pointer_listener listener{
				[](void* data, auto*, unsigned serial, wl_surface* surface, int x, int y)
				{
					auto& seat = get(data);
					seat.pointed_ = seat.find(surface);
					seat.enter_serial_ = serial;
					seat.shown_.reset();
					seat.point(x, y);
				},
				[](void* data, auto*, unsigned, wl_surface*) { get(data).leave_pointer(false); },
				[](void* data, auto*, unsigned, int x, int y) { get(data).point(x, y); },
				[](void* data, auto*, unsigned serial, unsigned, unsigned button, unsigned state)
				{
					auto& seat = get(data);
					if (!seat.pointed_) return;
					ui::PointerButton which;
					switch (button)
					{
					case BTN_LEFT: which = ui::PointerButton::primary; break;
					case BTN_RIGHT: which = ui::PointerButton::secondary; break;
					case BTN_MIDDLE: which = ui::PointerButton::middle; break;
					default: return;
					}
					auto phase = state ? Pointer::Phase::press : Pointer::Phase::release;
					seat.pointed_->events.emplace_back(Pointer{phase, seat.position_, which, serial});
				},
				[](void* data, auto*, unsigned, unsigned axis, int value)
				{
					if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) get(data).axis_.pixels += wl_fixed_to_double(value);
				},
				[](void* data, auto*)
				{
					auto& seat = get(data);
					auto axis = std::exchange(seat.axis_, {});
					auto delta = axis.units ? *axis.units / 120. : axis.steps.value_or(axis.pixels);
					if (seat.pointed_ && delta)
						seat.pointed_->events.emplace_back(
							session::Wheel{seat.position_, delta, axis.units || axis.steps});
				},
				[](void*, auto*, unsigned) {}, [](void*, auto*, unsigned, unsigned) {},
				[](void* data, auto*, unsigned axis, int steps)
				{
					auto& a = get(data).axis_;
					if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) a.steps = a.steps.value_or(0.) + steps;
				},
				[](void* data, auto*, unsigned axis, int units)
				{
					auto& a = get(data).axis_;
					if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) a.units = a.units.value_or(0.) + units;
				},
				[](void*, auto*, unsigned, unsigned) {}};
			pointer_ = wl_seat_get_pointer(seat_);
			if (pointer_) wl_pointer_add_listener(pointer_, &listener, this);
		}

		static Key::Code code(unsigned symbol, bool control)
		{
			using enum Key::Code;
			switch (symbol)
			{
			case XKB_KEY_Tab:
			case XKB_KEY_ISO_Left_Tab: return tab;
			case XKB_KEY_Menu: return context_menu;
			case XKB_KEY_F6: return section;
			case XKB_KEY_Page_Up:
			case XKB_KEY_KP_Page_Up: return page_up;
			case XKB_KEY_Page_Down:
			case XKB_KEY_KP_Page_Down: return page_down;
			case XKB_KEY_Return:
			case XKB_KEY_KP_Enter: return enter;
			case XKB_KEY_space: return space;
			case XKB_KEY_Escape: return escape;
			case XKB_KEY_BackSpace: return backspace;
			case XKB_KEY_Delete:
			case XKB_KEY_KP_Delete: return del;
			case XKB_KEY_Up:
			case XKB_KEY_KP_Up: return up;
			case XKB_KEY_Down:
			case XKB_KEY_KP_Down: return down;
			case XKB_KEY_Left:
			case XKB_KEY_KP_Left: return left;
			case XKB_KEY_Right:
			case XKB_KEY_KP_Right: return right;
			case XKB_KEY_Home:
			case XKB_KEY_KP_Home: return home;
			case XKB_KEY_End:
			case XKB_KEY_KP_End: return end;
			case XKB_KEY_a:
			case XKB_KEY_A: return control ? select_all : other;
			case XKB_KEY_c:
			case XKB_KEY_C: return control ? copy : other;
			case XKB_KEY_x:
			case XKB_KEY_X: return control ? cut : other;
			case XKB_KEY_v:
			case XKB_KEY_V: return control ? paste : other;
			default: return other;
			}
		}
		void emit(unsigned key, bool down, bool repeated, unsigned serial = 0)
		{
			auto active = [&](char const* name)
			{
				return xkb_state_mod_name_is_active(keys_, name, XKB_STATE_MODS_EFFECTIVE) > 0;
			};
			auto symbol = xkb_state_key_get_one_sym(keys_, key);
			bool control = active(XKB_MOD_NAME_CTRL);
			Key event{code(symbol, control), symbol, {}, down, active(XKB_MOD_NAME_SHIFT), control,
				active(XKB_MOD_NAME_ALT), repeated, serial};
			if (symbol == XKB_KEY_F10 && event.shift && !event.control && !event.alt)
				event.code = Key::Code::context_menu;
			if (down && !control && !event.alt && !active(XKB_MOD_NAME_LOGO))
			{
				char text[64];
				int bytes = xkb_state_key_get_utf8(keys_, key, text, sizeof(text));
				if (bytes > 0 && unsigned(bytes) < sizeof(text) && static_cast<unsigned char>(text[0]) >= 0x20 &&
					text[0] != 0x7f)
					event.text.assign(text, bytes);
			}
			focused_->events.emplace_back(std::move(event));
		}

		void keyboard_events()
		{
			static constexpr wl_keyboard_listener listener{
				[](void* data, auto*, unsigned format, int raw, unsigned size)
				{
					session::Fd fd(raw);
					auto& seat = get(data);
					seat.repeat_.reset();
					xkb_state_unref(std::exchange(seat.keys_, nullptr));
					if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !size) return;
					auto* bytes = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd.get(), 0);
					if (bytes == MAP_FAILED) return;
					auto* context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
					auto* map = context ? xkb_keymap_new_from_buffer(context, static_cast<char*>(bytes), size - 1,
											  XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS) :
					                      nullptr;
					::munmap(bytes, size);
					if (map) seat.keys_ = xkb_state_new(map);
					xkb_keymap_unref(map);
					xkb_context_unref(context);
				},
				[](void* data, auto*, unsigned, wl_surface* surface, wl_array*)
				{
					auto& seat = get(data);
					seat.focused_ = seat.find(surface);
					if (seat.focused_) seat.focused_->events.emplace_back(session::KeyboardFocus{true});
				},
				[](void* data, auto*, unsigned, wl_surface*) { get(data).leave_keyboard(); },
				[](void* data, auto*, unsigned serial, unsigned, unsigned raw, unsigned state)
				{
					auto& seat = get(data);
					if (!seat.focused_ || !seat.keys_) return;
					auto key = raw + 8;
					seat.emit(
						key, state != WL_KEYBOARD_KEY_STATE_RELEASED, state == WL_KEYBOARD_KEY_STATE_REPEATED, serial);
					if (seat.repeat_ && seat.repeat_->code == key) seat.repeat_.reset();
					if (state == WL_KEYBOARD_KEY_STATE_PRESSED && seat.rate_ > 0 &&
						xkb_keymap_key_repeats(xkb_state_get_keymap(seat.keys_), key))
						seat.repeat_ = Repeat{key, Clock::now() + std::chrono::milliseconds(seat.delay_)};
				},
				[](void* data, auto*, unsigned, unsigned pressed, unsigned latched, unsigned locked, unsigned group)
				{
					if (auto* state = get(data).keys_)
						xkb_state_update_mask(state, pressed, latched, locked, 0, 0, group);
				},
				[](void* data, auto*, int rate, int delay)
				{
					auto& seat = get(data);
					seat.rate_ = rate;
					seat.delay_ = delay;
					seat.repeat_.reset();
				}};
			keyboard_ = wl_seat_get_keyboard(seat_);
			if (keyboard_) wl_keyboard_add_listener(keyboard_, &listener, this);
		}

		void disable()
		{
			if (editor_)
			{
				zwp_text_input_v3_disable(ime_);
				zwp_text_input_v3_commit(ime_);
				++serial_;
			}
			editor_.reset();
			caret_.reset();
			deferred_ = false;
			batch_ = {};
		}
		void text_events()
		{
			if (!manager_ || !seat_ || ime_) return;
			static constexpr zwp_text_input_v3_listener listener{[](void* data, auto*, wl_surface* surface)
				{ get(data).entered_ = get(data).find(surface); },
				[](void* data, auto*, wl_surface*)
				{
					auto& seat = get(data);
					if (seat.editor_) seat.editor_->cancel();
					seat.editor_.reset();
					seat.disable();
					seat.entered_ = nullptr;
				},
				[](void* data, auto*, char const* text, int begin, int)
				{
					auto& batch = get(data).batch_;
					batch.preedit = text ? text : "";
					if (begin >= 0) batch.cursor = unsigned(begin);
					else batch.cursor.reset();
				},
				[](void* data, auto*, char const* text)
				{
					if (text) get(data).batch_.commit = text;
				},
				[](void* data, auto*, unsigned before, unsigned after)
				{
					auto& batch = get(data).batch_;
					batch.before = before;
					batch.after = after;
				},
				[](void* data, auto*, unsigned serial)
				{
					auto& seat = get(data);
					auto batch = std::exchange(seat.batch_, {});
					if (!seat.entered_ || !seat.editor_) return;
					seat.deferred_ = serial != seat.serial_;
					batch.destination = seat.editor_;
					seat.entered_->events.emplace_back(std::move(batch));
				},
				nullptr, nullptr, nullptr};
			ime_ = zwp_text_input_manager_v3_get_text_input(manager_, seat_);
			if (ime_) zwp_text_input_v3_add_listener(ime_, &listener, this);
		}
		void drop_ime()
		{
			disable();
			entered_ = nullptr;
			serial_ = 0;
			if (ime_) zwp_text_input_v3_destroy(std::exchange(ime_, nullptr));
		}

	public:
		Clipboard clipboard;
		wl_seat* handle() const
		{
			return seat_;
		}
		std::optional<ui::Point> position(Inbox const& inbox) const
		{
			if (pointed_ != &inbox) return {};
			return position_;
		}
		void cursor(Inbox const& inbox, Cursor shape)
		{
			// Queued input can outlive pointer focus. Only the latest enter
			// authorizes a cursor change, never a button or keyboard serial.
			if (pointed_ != &inbox || shown_ == shape) return;
			show_cursor(shape);
			shown_ = shape;
		}
		void cursor_fallback(wl_compositor* compositor, wl_shm* shm)
		{
			compositor_ = compositor;
			shm_ = shm;
		}

		void bind(wl_registry* registry, unsigned id, char const* name, unsigned version)
		{
			if (!seat_ && version >= 5 && std::strcmp(name, wl_seat_interface.name) == 0)
			{
				static constexpr wl_seat_listener listener{[](void* data, auto*, unsigned capabilities)
					{
						auto& seat = get(data);
						if (!(capabilities & WL_SEAT_CAPABILITY_POINTER)) seat.release_pointer();
						else if (!seat.pointer_) seat.pointer_events();
						if (!(capabilities & WL_SEAT_CAPABILITY_KEYBOARD)) seat.release_keyboard();
						else if (!seat.keyboard_) seat.keyboard_events();
					},
					[](void*, auto*, char const*) {}};
				seat_id_ = id;
				seat_ =
					static_cast<wl_seat*>(wl_registry_bind(registry, id, &wl_seat_interface, std::min(version, 10u)));
				if (seat_) wl_seat_add_listener(seat_, &listener, this);
			}
			else if (!shapes_ && std::strcmp(name, wp_cursor_shape_manager_v1_interface.name) == 0)
			{
				shown_.reset();
				shapes_id_ = id;
				shapes_ = static_cast<wp_cursor_shape_manager_v1*>(
					wl_registry_bind(registry, id, &wp_cursor_shape_manager_v1_interface, 1));
			}
			else if (!manager_ && std::strcmp(name, zwp_text_input_manager_v3_interface.name) == 0)
			{
				manager_id_ = id;
				manager_ = static_cast<zwp_text_input_manager_v3*>(
					wl_registry_bind(registry, id, &zwp_text_input_manager_v3_interface, 1));
			}
			clipboard.bind(registry, id, name, version, seat_);
			text_events();
		}
		void remove(unsigned id)
		{
			clipboard.remove(id);
			if (shapes_ && shapes_id_ == id)
			{
				shown_.reset();
				if (cursor_) wp_cursor_shape_device_v1_destroy(std::exchange(cursor_, nullptr));
				wp_cursor_shape_manager_v1_destroy(std::exchange(shapes_, nullptr));
			}
			if (seat_ && seat_id_ == id)
			{
				clipboard.release_seat();
				drop_ime();
				release_keyboard();
				release_pointer();
				wl_seat_release(std::exchange(seat_, nullptr));
			}
			if (manager_ && manager_id_ == id)
			{
				drop_ime();
				zwp_text_input_manager_v3_destroy(std::exchange(manager_, nullptr));
			}
		}
		void shutdown()
		{
			remove(seat_id_);
			remove(manager_id_);
			remove(shapes_id_);
			clipboard.shutdown();
		}
		void attach(Inbox& inbox)
		{
			targets_.push_back(&inbox);
		}
		void return_keyboard(Inbox& inbox)
		{
			// Retire the owner before destroying its layer. A later compositor
			// leave must not cancel a press on the separate visible surface.
			if (focused_ == &inbox) leave_keyboard(true);
			if (entered_ == &inbox)
			{
				disable();
				entered_ = nullptr;
			}
		}
		void detach(Inbox& inbox)
		{
			if (pointed_ == &inbox) leave_pointer(true);
			if (focused_ == &inbox) leave_keyboard();
			if (entered_ == &inbox)
			{
				disable();
				entered_ = nullptr;
			}
			inbox.events.clear();
			std::erase(targets_, &inbox);
		}
		void watch(session::Poll& poll, std::optional<ui::Time>& until) const
		{
			clipboard.watch(poll, until);
			if (repeat_ && (!until || repeat_->next < *until)) until = repeat_->next;
		}
		void advance()
		{
			if (auto paste = clipboard.advance(); paste && focused_) focused_->events.emplace_back(std::move(*paste));
			if (!repeat_) return;
			auto now = Clock::now();
			if (now < repeat_->next) return;
			emit(repeat_->code, true, true);
			repeat_->next = now + std::chrono::nanoseconds(1'000'000'000 / rate_);
		}
		void sync(Inbox& inbox, std::optional<ui::TextInput> const& edit, ui::Interaction const& input)
		{
			if (&inbox != entered_) return;
			if (edit != editor_) disable();
			if (!edit || deferred_) return;
			auto caret = input.focus()->caret();
			auto sel = edit->selection();
			if (editor_ && caret_ == caret && (edit->secure() || surrounding_ == edit->text()) && selection_ == sel)
				return;
			if (!editor_)
			{
				zwp_text_input_v3_enable(ime_);
				if (edit->secure())
				{
					zwp_text_input_v3_set_content_type(ime_,
						ZWP_TEXT_INPUT_V3_CONTENT_HINT_HIDDEN_TEXT | ZWP_TEXT_INPUT_V3_CONTENT_HINT_SENSITIVE_DATA,
						ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PASSWORD);
				}
			}
			editor_ = edit;
			caret_ = caret;
			selection_ = sel;
			if (edit->secure())
			{
				surrounding_.clear();
				sel = {};
			}
			else surrounding_ = edit->text();
			if (surrounding_.size() <= 4000)
				zwp_text_input_v3_set_surrounding_text(ime_, surrounding_.c_str(), sel.cursor, sel.anchor);
			else zwp_text_input_v3_set_surrounding_text(ime_, "", 0, 0);
			if (caret)
				zwp_text_input_v3_set_cursor_rectangle(
					ime_, int(caret->x), int(caret->y), int(std::ceil(caret->width)), int(std::ceil(caret->height)));
			zwp_text_input_v3_commit(ime_);
			++serial_;
		}
	};

} // namespace retinue::wayland::detail
