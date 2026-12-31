module;

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <wayland-client.h>
#include "shell.h"
#include "layer.h"
#include "fractional.h"
#include "viewporter.h"

module retinue.wayland;
import :seat_p;
import :clipboard_p;
import retinue.compute;

namespace retinue::wayland
{

	std::optional<Edge> ResizeBorder::hit(paint::Extent size, ui::Point position) const
	{
		auto [x, y] = position;
		if (thickness <= 0 || x < 0 || y < 0 || x >= size.width || y >= size.height) return {};
		bool l = x < thickness, r = x >= size.width - thickness;
		bool t = y < thickness, b = y >= size.height - thickness;
		if (!l && !r && !t && !b) return {};
		// Extend the diagonals along each edge, not into the client area.
		if (y < corner)
		{
			if (x < corner) return Edge::top_left;
			if (x >= size.width - corner) return Edge::top_right;
		}
		if (y >= size.height - corner)
		{
			if (x < corner) return Edge::bottom_left;
			if (x >= size.width - corner) return Edge::bottom_right;
		}
		if (l) return Edge::left;
		if (r) return Edge::right;
		return t ? Edge::top : Edge::bottom;
	}

	struct Display::Connection
	{
		wl_display* display{};
		wl_registry* registry{};
		wl_compositor* compositor{};
		wl_shm* shm{};
		xdg_wm_base* shell{};
		zwlr_layer_shell_v1* layers{};
		wp_viewporter* viewporter{};
		wp_fractional_scale_manager_v1* fractional{};
		detail::Seat seat;
		unsigned plasma_shell{};

		char const* layer_name(std::string const& name) const
		{
			// KWin scales normal windows and fades OSDs on map and unmap.
			return plasma_shell ? "utility" : name.c_str();
		}

		~Connection()
		{
			seat.shutdown();
			if (fractional) wp_fractional_scale_manager_v1_destroy(fractional);
			if (viewporter) wp_viewporter_destroy(viewporter);
			if (layers) zwlr_layer_shell_v1_destroy(layers);
			if (shell) xdg_wm_base_destroy(shell);
			if (shm) wl_shm_destroy(shm);
			if (compositor) wl_compositor_destroy(compositor);
			if (registry) wl_registry_destroy(registry);
			if (display) wl_display_disconnect(display);
		}

		static void global(void* data, wl_registry* registry, std::uint32_t id, char const* name, std::uint32_t version)
		{
			auto& link = *static_cast<Connection*>(data);
			link.seat.bind(registry, id, name, version);
			if (std::strcmp(name, "org_kde_plasma_shell") == 0) link.plasma_shell = id;
			auto bind = [&]<class T>(T*& object, wl_interface const& type, unsigned minimum = 1)
			{
				if (object || version < minimum || std::strcmp(name, type.name) != 0) return false;
				auto v = std::min(version, unsigned(type.version));
				object = static_cast<T*>(wl_registry_bind(registry, id, &type, v));
				return object != nullptr;
			};
			bind(link.compositor, wl_compositor_interface, WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION);
			bind(link.shm, wl_shm_interface);
			bind(link.layers, zwlr_layer_shell_v1_interface, 4);
			bind(link.viewporter, wp_viewporter_interface);
			bind(link.fractional, wp_fractional_scale_manager_v1_interface);
			if (bind(link.shell, xdg_wm_base_interface))
			{
				static constexpr xdg_wm_base_listener pings{
					[](void*, xdg_wm_base* shell, std::uint32_t serial) { xdg_wm_base_pong(shell, serial); }};
				xdg_wm_base_add_listener(link.shell, &pings, nullptr);
			}
		}
	};

	Result<Display> Display::connect()
	{
		auto link = std::make_shared<Connection>();
		link->display = wl_display_connect(nullptr);
		if (!link->display) return fail(Errc::io, "Wayland connect", errno);
		link->registry = wl_display_get_registry(link->display);
		if (!link->registry) return fail(Errc::io, "Wayland registry", errno);
		static constexpr wl_registry_listener listener{Connection::global, [](void* data, wl_registry*, unsigned id)
			{
				auto& link = *static_cast<Connection*>(data);
				if (link.plasma_shell == id) link.plasma_shell = 0;
				link.seat.remove(id);
			}};
		wl_registry_add_listener(link->registry, &listener, link.get());
		if (wl_display_roundtrip(link->display) < 0) return fail(Errc::io, "Wayland globals", errno);
		if (!link->compositor || !link->shm) return fail(Errc::io, "Wayland shared memory surfaces");
		link->seat.cursor_fallback(link->compositor, link->shm);
		return Display(std::move(link));
	}

	bool Display::overlays() const
	{
		return link_->layers;
	}

	Status Display::dispatch(session::Poll& poll, std::optional<ui::Time> deadline)
	{
		auto* display = link_->display;
		while (wl_display_prepare_read(display) < 0)
		{
			if (wl_display_dispatch_pending(display) < 0) return fail(Errc::io, "Wayland dispatch", errno);
			deadline = ui::Time{};
		}
		bool blocked = wl_display_flush(display) < 0;
		if (blocked && errno != EAGAIN)
		{
			auto error = errno;
			wl_display_cancel_read(display);
			return fail(Errc::io, "Wayland flush", error);
		}
		auto socket = poll.add(wl_display_get_fd(display), blocked);
		link_->seat.watch(poll, deadline);
		auto status = poll.wait(deadline);
		if (!status || !poll.readable(socket))
		{
			wl_display_cancel_read(display);
		}
		else if (wl_display_read_events(display) < 0 || wl_display_dispatch_pending(display) < 0)
		{
			return fail(Errc::io, "Wayland receive", errno);
		}
		if (status) link_->seat.advance();
		return status;
	}

	namespace
	{

		struct Slot
		{
			wl_shm_pool* pool{};
			std::size_t capacity{};
			wl_buffer* object{};
			std::shared_ptr<std::uint32_t[]> mapping;
			paint::Extent extent{};
			std::optional<paint::Buffer> backing;
			bool attached{};

			~Slot()
			{
				if (object) wl_buffer_destroy(object);
				if (pool) wl_shm_pool_destroy(pool);
			}

			Status allocate(wl_shm* shm, std::size_t length)
			{
				session::Fd fd(::memfd_create("retinue", MFD_CLOEXEC));
				if (fd.get() < 0 || ::ftruncate(fd.get(), length) < 0) return fail(Errc::io, "Wayland memfd", errno);
				auto* data = ::mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd.get(), 0);
				if (data == MAP_FAILED) return fail(Errc::io, "Wayland mapping", errno);
				auto next = std::shared_ptr<std::uint32_t[]>(
					static_cast<std::uint32_t*>(data), [length](auto* p) { ::munmap(p, length); });
				auto* fresh = wl_shm_create_pool(shm, fd.get(), int(length));
				if (!fresh) return fail(Errc::io, "Wayland pool", errno);
				if (pool) wl_shm_pool_destroy(pool);
				pool = fresh;
				capacity = length;
				mapping = std::move(next);
				return {};
			}

			Status create(wl_shm* shm, paint::Extent size)
			{
				if (attached) return fail(Errc::invalid, "resize of attached buffer");
				if (object && size == extent) return {};
				auto length = std::size_t(size.width) * size.height * 4;
				constexpr std::size_t limit = std::numeric_limits<int>::max();
				if (!length || length > limit) return fail(Errc::invalid, "Wayland extent");
				// A wl_buffer has immutable dimensions. Released storage can be
				// reused across sizes, but its previous pixel stamp cannot.
				if (length > capacity || length < capacity / 2)
				{
					auto spare = std::min<std::size_t>(length / 8, 4 * 1024 * 1024);
					if (auto ok = allocate(shm, std::min(limit, length + spare)); !ok) return ok;
				}
				if (object) wl_buffer_destroy(object);
				object =
					wl_shm_pool_create_buffer(pool, 0, size.width, size.height, size.width * 4, WL_SHM_FORMAT_ARGB8888);
				if (!object) return fail(Errc::io, "Wayland buffer", errno);
				static constexpr wl_buffer_listener release{
					[](void* data, wl_buffer*) { static_cast<Slot*>(data)->attached = false; }};
				wl_buffer_add_listener(object, &release, this);
				extent = size;
				return remap();
			}
			Status remap()
			{
				auto mapped =
					paint::Buffer::map(extent, extent.width, mapping, std::size_t(extent.width) * extent.height);
				if (!mapped) return std::unexpected(mapped.error());
				backing = std::move(*mapped);
				return {};
			}
		};

		// KWin can leave the keyboard on a mapped layer after it requests NONE.
		// End the keyboard surface's lifetime instead, keeping the visible layer
		// pointer-only. A one-pixel transparent backing never needs a raster pass.
		struct KeyboardLayer
		{
			wl_surface* surface{};
			zwlr_layer_surface_v1* layer{};
			wp_viewport* viewport{};
			Slot pixel;
			bool closed{};
			std::optional<ui::Time> enter_by;

			~KeyboardLayer()
			{
				if (viewport) wp_viewport_destroy(viewport);
				if (layer) zwlr_layer_surface_v1_destroy(layer);
				if (surface) wl_surface_destroy(surface);
			}

			Status create(wl_compositor* compositor, zwlr_layer_shell_v1* layers, wp_viewporter* viewporter,
				wl_shm* shm, char const* name)
			{
				if (auto status = pixel.create(shm, {1, 1}); !status) return status;
				surface = wl_compositor_create_surface(compositor);
				if (!surface) return fail(Errc::io, "overlay keyboard surface", errno);
				layer = zwlr_layer_shell_v1_get_layer_surface(
					layers, surface, nullptr, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, name);
				if (!layer) return fail(Errc::io, "overlay keyboard role", errno);
				if (viewporter)
				{
					viewport = wp_viewporter_get_viewport(viewporter, surface);
					if (!viewport) return fail(Errc::io, "overlay keyboard viewport", errno);
				}
				static constexpr zwlr_layer_surface_v1_listener events{
					[](void* data, zwlr_layer_surface_v1* layer, unsigned serial, unsigned w, unsigned h)
					{
						auto& self = *static_cast<KeyboardLayer*>(data);
						zwlr_layer_surface_v1_ack_configure(layer, serial);
						if (self.viewport && w && h) wp_viewport_set_destination(self.viewport, w, h);
						wl_surface_attach(self.surface, self.pixel.object, 0, 0);
						wl_surface_damage_buffer(self.surface, 0, 0, 1, 1);
						wl_surface_commit(self.surface);
						zwlr_layer_surface_v1_set_keyboard_interactivity(
							layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
						wl_surface_commit(self.surface);
					},
					[](void* data, auto*) { static_cast<KeyboardLayer*>(data)->closed = true; }};
				zwlr_layer_surface_v1_add_listener(layer, &events, this);
				auto* empty = wl_compositor_create_region(compositor);
				if (!empty) return fail(Errc::io, "overlay keyboard input region", errno);
				wl_surface_set_input_region(surface, empty);
				wl_region_destroy(empty);
				unsigned anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
				if (viewport) anchor |= ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
				zwlr_layer_surface_v1_set_anchor(layer, anchor);
				zwlr_layer_surface_v1_set_size(layer, viewport ? 0 : 1, viewport ? 0 : 1);
				zwlr_layer_surface_v1_set_exclusive_zone(layer, -1);
				wl_surface_commit(surface);
				return {};
			}
		};

	} // namespace

	struct Window::State
	{
		std::shared_ptr<Display::Connection> link;
		compute::Executor& executor;
		WindowOptions options;
		wl_surface* surface{};
		xdg_surface* desktop{};
		xdg_toplevel* toplevel{};
		zwlr_layer_surface_v1* overlay{};
		wp_viewport* viewport{};
		wp_fractional_scale_v1* fractional{};
		wl_callback* credit{};
		std::optional<unsigned> pending_serial;
		paint::Extent logical{}, suggested{}, pending{}, pixels{};
		double scale{1}, desired{1};
		bool configured{}, closed{}, hidden{}, mapped{};
		bool maximized{}, suggested_maximized{};
		bool fullscreen{}, suggested_fullscreen{};
		bool border_hover{};
		bool managed_size{};
		std::optional<KeyboardLayer> keyboard;
		std::optional<ui::Time> returning;
		std::unique_ptr<session::Pump> pump;
		std::array<std::unique_ptr<Slot>, 3> slots;
		Slot* writing{};
		std::optional<session::Intent> intent;
		std::optional<ui::ViewTree> root;
		session::Controller default_controller;
		session::Controls controls;
		detail::Inbox inbox;
		std::vector<session::Event> delivering;

		State(Display const& display, compute::Executor& executor, WindowOptions description)
			: link(display.link_), executor(executor), options(std::move(description)), logical(options.initial),
			  suggested(logical), pending(logical),
			  controls(options.controller ? *options.controller : default_controller, &link->seat.clipboard)
		{
		}

		~State()
		{
			link->seat.detach(inbox);
			controls.clear();
			if (credit) wl_callback_destroy(credit);
			if (fractional) wp_fractional_scale_v1_destroy(fractional);
			if (viewport) wp_viewport_destroy(viewport);
			if (overlay) zwlr_layer_surface_v1_destroy(overlay);
			if (toplevel) xdg_toplevel_destroy(toplevel);
			if (desktop) xdg_surface_destroy(desktop);
			if (surface) wl_surface_destroy(surface);
		}

		Status create()
		{
			surface = wl_compositor_create_surface(link->compositor);
			if (!surface) return fail(Errc::io, "Wayland surface", errno);
			static constexpr wl_surface_listener events{[](void*, wl_surface*, wl_output*) {},
				[](void*, wl_surface*, wl_output*) {},
				[](void* data, wl_surface*, int scale)
				{
					auto& window = *static_cast<State*>(data);
					if (!window.fractional && scale > 0) window.desired = scale;
				},
				[](void*, wl_surface*, unsigned) {}};
			wl_surface_add_listener(surface, &events, this);
			inbox.surface = surface;
			link->seat.attach(inbox);
			if (link->viewporter && link->fractional)
			{
				viewport = wp_viewporter_get_viewport(link->viewporter, surface);
				fractional = wp_fractional_scale_manager_v1_get_fractional_scale(link->fractional, surface);
				if (!viewport || !fractional) return fail(Errc::io, "Wayland fractional scale", errno);
				static constexpr wp_fractional_scale_v1_listener scale_event{
					[](void* data, wp_fractional_scale_v1*, unsigned value)
					{
						if (value) static_cast<State*>(data)->desired = value / 120.;
					}};
				wp_fractional_scale_v1_add_listener(fractional, &scale_event, this);
			}
			if (options.role == WindowOptions::Role::desktop)
			{
				if (!link->shell) return fail(Errc::io, "xdg shell unavailable");
				desktop = xdg_wm_base_get_xdg_surface(link->shell, surface);
				if (!desktop) return fail(Errc::io, "xdg surface", errno);
				static constexpr xdg_surface_listener configure{[](void* data, xdg_surface*, unsigned serial)
					{
						auto& window = *static_cast<State*>(data);
						window.pending_serial = serial;
						window.pending = window.suggested;
						window.maximized = window.suggested_maximized;
						window.fullscreen = window.suggested_fullscreen;
						window.configured = true;
					}};
				xdg_surface_add_listener(desktop, &configure, this);
				toplevel = xdg_surface_get_toplevel(desktop);
				if (!toplevel) return fail(Errc::io, "xdg toplevel", errno);
				static constexpr xdg_toplevel_listener listener{
					[](void* data, xdg_toplevel*, int w, int h, wl_array* states)
					{
						auto& window = *static_cast<State*>(data);
						auto& size = window.suggested;
						window.suggested_maximized = false;
						window.suggested_fullscreen = false;
						window.managed_size = false;
						auto* values = static_cast<unsigned*>(states->data);
						for (std::size_t i = 0; i < states->size / sizeof(unsigned); ++i)
						{
							auto state = values[i];
							if (state == XDG_TOPLEVEL_STATE_MAXIMIZED) window.suggested_maximized = true;
							if (state == XDG_TOPLEVEL_STATE_FULLSCREEN) window.suggested_fullscreen = true;
							if (state == XDG_TOPLEVEL_STATE_MAXIMIZED || state == XDG_TOPLEVEL_STATE_FULLSCREEN ||
								state == XDG_TOPLEVEL_STATE_RESIZING ||
								(state >= XDG_TOPLEVEL_STATE_TILED_LEFT && state <= XDG_TOPLEVEL_STATE_TILED_BOTTOM))
								window.managed_size = true;
						}
						if (w > 0) size.width = w;
						if (h > 0) size.height = h;
					},
					[](void* data, xdg_toplevel*) { static_cast<State*>(data)->closed = true; },
					[](void*, xdg_toplevel*, int, int) {}, [](void*, xdg_toplevel*, wl_array*) {}};
				xdg_toplevel_add_listener(toplevel, &listener, this);
			}
			else
			{
				if (!link->layers) return fail(Errc::io, "layer shell unavailable");
				overlay = zwlr_layer_shell_v1_get_layer_surface(link->layers, surface, nullptr,
					ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, link->layer_name(options.application));
				if (!overlay) return fail(Errc::io, "layer surface", errno);
				static constexpr zwlr_layer_surface_v1_listener listener{
					[](void* data, zwlr_layer_surface_v1*, unsigned serial, unsigned w, unsigned h)
					{
						auto& state = *static_cast<State*>(data);
						state.pending_serial = serial;
						if (w && w <= 65535) state.pending.width = int(w);
						if (h && h <= 65535) state.pending.height = int(h);
						state.configured = true;
					},
					[](void* data, zwlr_layer_surface_v1*) { static_cast<State*>(data)->closed = true; }};
				zwlr_layer_surface_v1_add_listener(overlay, &listener, this);
			}
			return initialize_role();
		}

		Status initialize_role()
		{
			if (toplevel)
			{
				xdg_toplevel_set_title(toplevel, options.title.c_str());
				xdg_toplevel_set_app_id(toplevel, options.application.c_str());
			}
			else
			{
				zwlr_layer_surface_v1_set_size(overlay, 0, 0);
				zwlr_layer_surface_v1_set_anchor(
					overlay, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
								 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
				zwlr_layer_surface_v1_set_exclusive_zone(overlay, -1);
				zwlr_layer_surface_v1_set_keyboard_interactivity(
					overlay, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
				auto* empty = wl_compositor_create_region(link->compositor);
				if (!empty) return fail(Errc::io, "overlay input region", errno);
				wl_surface_set_input_region(surface, empty);
				wl_region_destroy(empty);
			}
			wl_surface_commit(surface);
			return {};
		}

		// A frame callback grants permission, not storage. Sample and schedule
		// visual work only when the same slot could actually take the frame.
		std::optional<std::size_t> available_slot() const
		{
			if (closed || !configured || hidden || writing || credit) return {};
			for (std::size_t i = 0; i < slots.size(); ++i)
				if (!slots[i] || !slots[i]->attached) return i;
			return {};
		}

		Status resize()
		{
			if (pending_serial)
			{
				if (desktop) xdg_surface_ack_configure(desktop, *pending_serial);
				else zwlr_layer_surface_v1_ack_configure(overlay, *pending_serial);
				pending_serial.reset();
			}
			if (pump && pending == logical && desired == scale) return {};
			auto width = std::ceil(pending.width * desired);
			auto height = std::ceil(pending.height * desired);
			if (!(width > 0 && width <= 65535 && height > 0 && height <= 65535))
				return fail(Errc::invalid, "Wayland configure");
			paint::Extent target{int(width), int(height)};
			if (!pump)
			{
				auto next = session::Pump::open(executor, target, desired);
				if (!next) return std::unexpected(next.error());
				pump = std::move(*next);
			}
			else if (auto ok = pump->resize(target, desired); !ok) return ok;
			scale = desired;
			if (root) root->displayScale(scale);
			logical = pending;
			pixels = target;
			if (intent)
			{
				intent->proposal = {double(logical.width), double(logical.height)};
				pump->request(*intent);
			}
			return {};
		}

		bool request_credit()
		{
			credit = wl_surface_frame(surface);
			if (!credit) return false;
			static constexpr wl_callback_listener ready{[](void* data, wl_callback* callback, unsigned)
				{
					wl_callback_destroy(callback);
					static_cast<State*>(data)->credit = nullptr;
				}};
			wl_callback_add_listener(credit, &ready, this);
			return true;
		}

		Status sync_input(ui::Time now)
		{
			auto& input = pump->input();
			if (keyboard && keyboard->enter_by && now >= *keyboard->enter_by) keyboard->closed = true;
			if (keyboard && keyboard->closed)
			{
				input.blur();
				controls.reconcile(input, now);
			}
			if (overlay && mapped && controls.needs_keyboard(input) && !(keyboard && keyboard->closed))
			{
				if (!keyboard)
				{
					auto result = keyboard.emplace().create(link->compositor, link->layers, link->viewporter, link->shm,
						link->layer_name(options.application));
					if (!result)
					{
						keyboard.reset();
						return result;
					}
					inbox.keyboard = keyboard->surface;
					keyboard->enter_by = now + std::chrono::seconds(1);
					returning.reset();
				}
			}
			else if (keyboard)
			{
				// Voluntary return is asynchronous: KWin must unmap the layer
				// before the XWayland game can report foreground again. A real
				// keyboard leave (e.g. Alt+Tab) never gets a grace period.
				if (!keyboard->closed && !keyboard->enter_by) returning = now + std::chrono::milliseconds(100);
				else returning = now;
				if (!keyboard->closed) link->seat.return_keyboard(inbox);
				inbox.keyboard = nullptr;
				keyboard.reset();
			}
			link->seat.sync(inbox, controls.editor(), input);
			return {};
		}
		bool attach(paint::Damage const& damage, ui::Placed const& layout) noexcept
		{
			if (credit || closed || hidden || !request_credit()) return false;
			if (overlay)
			{
				auto* region = wl_compositor_create_region(link->compositor);
				if (!region)
				{
					wl_callback_destroy(std::exchange(credit, nullptr));
					return false;
				}
				for (auto rect : layout.input_regions())
				{
					int x = std::floor(rect.x), y = std::floor(rect.y);
					wl_region_add(region, x, y, int(std::ceil(rect.right())) - x, int(std::ceil(rect.bottom())) - y);
				}
				wl_surface_set_input_region(surface, region);
				wl_region_destroy(region);
			}
			if (viewport) wp_viewport_set_destination(viewport, logical.width, logical.height);
			else wl_surface_set_buffer_scale(surface, int(scale));
			wl_surface_attach(surface, writing->object, 0, 0);
			for (auto box : damage.boxes())
				wl_surface_damage_buffer(surface, box.x1, box.y1, box.x2 - box.x1, box.y2 - box.y1);
			wl_surface_commit(surface);
			writing->attached = true;
			mapped = true;
			return true;
		}

		struct Resize
		{
			unsigned edge;
			detail::Cursor cursor;
		};

		std::optional<Resize> resize_at(ui::Point position) const
		{
			if (!toplevel || !options.resize_border || maximized || fullscreen || pump->input().captured().control)
				return {};
			auto edge = options.resize_border().hit(pending, position);
			if (!edge) return {};
			using detail::Cursor;
			static constexpr std::array targets{Resize{XDG_TOPLEVEL_RESIZE_EDGE_TOP, Cursor::ns},
				Resize{XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM, Cursor::ns}, Resize{XDG_TOPLEVEL_RESIZE_EDGE_LEFT, Cursor::ew},
				Resize{XDG_TOPLEVEL_RESIZE_EDGE_RIGHT, Cursor::ew},
				Resize{XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT, Cursor::nwse},
				Resize{XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT, Cursor::nesw},
				Resize{XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT, Cursor::nesw},
				Resize{XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT, Cursor::nwse}};
			return targets[std::size_t(*edge)];
		}

		void sync_cursor(ui::Time now)
		{
			auto& seat = link->seat;
			auto position = seat.position(inbox);
			if (!position) return;
			auto target = resize_at(*position);
			seat.cursor(inbox, target ? target->cursor : detail::Cursor::arrow);
			if (border_hover == target.has_value()) return;
			border_hover = target.has_value();
			auto& input = pump->input();
			if (border_hover) input.leave();
			else input.move(*position);
			controls.reconcile(input, now);
		}

		Status deliverInput(ui::Time now)
		{
			if (closed || !configured || hidden || !pump) return {};
			if (inbox.events.empty())
			{
				// Configure and zoom can change the border under a stationary pointer.
				sync_cursor(now);
				return {};
			}
			delivering.clear();
			delivering.swap(inbox.events);
			for (auto& event : delivering)
			{
				if (auto focus = std::get_if<session::KeyboardFocus>(&event); focus && !focus->returned && keyboard)
				{
					if (focus->active) keyboard->enter_by.reset();
					else keyboard->closed = true;
				}
				if (auto pointer = std::get_if<session::Pointer>(&event))
				{
					using enum session::Pointer::Phase;
					if (overlay && pointer->phase == leave) pump->input().blur();
					if (pointer->phase == move ||
						(pointer->phase == press && pointer->button == ui::PointerButton::primary))
					{
						if (auto target = resize_at(pointer->position))
						{
							if (pointer->phase == press && link->seat.handle())
								xdg_toplevel_resize(toplevel, link->seat.handle(), pointer->serial, target->edge);
							continue;
						}
					}
					border_hover = false;
				}
				else if (std::holds_alternative<session::Wheel>(event)) border_hover = false;
				if (auto status = controls.deliver(pump->input(), event, now); !status) return status;
				if (!pump) return {};
			}
			delivering.clear();
			sync_cursor(now);
			return {};
		}

		Status advance(ui::Time now)
		{
			if (returning && now >= *returning) returning.reset();
			if (closed || !configured || hidden) return {};
			auto available = available_slot();
			if (available)
			{
				if (auto status = resize(); !status) return status;
			}
			if (auto status = deliverInput(now); !status || !pump) return status;
			if (auto result = sync_input(now); !result) return result;
			if (writing)
			{
				auto result =
					pump->finish([&](auto&, auto& damage, auto& layout) noexcept { return attach(damage, layout); });
				if (!result)
				{
					auto status = std::exchange(writing, nullptr)->remap();
					if (result.error().code == Errc::cancelled) return status;
					return std::unexpected(result.error());
				}
				if (!*result) return {};
				writing->backing = std::move((**result).buffer);
				writing = nullptr;
				controls.presented(pump->input(), now);
				if (auto sync = sync_input(now); !sync) return sync;
				return {};
			}
			if (!available) return {};
			controls.tick(now);
			if (root && (root->pending() || root->animating() || root->deadline().value_or(ui::Time::max()) <= now))
			{
				auto tree = root->update(now, options.reduced_motion);
				if (!tree) return std::unexpected(tree.error());
				if (*tree != intent->tree)
				{
					intent->tree = std::move(*tree);
					pump->request(*intent);
				}
				else if (!pump->wanted())
				{
					controls.presented(pump->input(), now);
					if (auto sync = sync_input(now); !sync) return sync;
				}
			}
			if (!pump->wanted())
			{
				if (mapped && (controls.moving() || (root && root->animating())))
				{
					if (!request_credit()) return fail(Errc::io, "scroll frame", errno);
					wl_surface_commit(surface);
				}
				return {};
			}
			auto& slot = slots[*available];
			if (!slot) slot = std::make_unique<Slot>();
			if (auto ok = slot->create(link->shm, pixels); !ok) return ok;
			auto result = pump->start(std::move(*slot->backing), now);
			slot->backing.reset();
			if (!result)
			{
				slot.reset();
				return result;
			}
			writing = slot.get();
			return {};
		}
	};

	Result<std::unique_ptr<Window>> Window::open(Display const& display, compute::Executor& pool, WindowOptions options)
	{
		auto state = std::make_unique<State>(display, pool, std::move(options));
		if (auto result = state->create(); !result) return std::unexpected(result.error());
		return std::unique_ptr<Window>(new Window(std::move(state)));
	}

	Window::Window(std::unique_ptr<State> state) : state_(std::move(state)) {}
	Window::~Window() = default;
	bool Window::closed() const
	{
		return state_->closed;
	}
	bool Window::configured() const
	{
		return state_->configured;
	}
	bool Window::drawing() const
	{
		return state_->writing;
	}
	bool Window::overlayActive(bool gameActive, ui::Time now)
	{
		auto& s = *state_;
		if (gameActive || (s.returning && now >= *s.returning)) s.returning.reset();
		return gameActive ||
		       (s.mapped && !s.hidden && !s.closed && ((s.keyboard && !s.keyboard->closed) || s.returning.has_value()));
	}
	bool Window::pendingPresentation() const
	{
		return !state_->hidden && !state_->closed && state_->configured &&
		       (state_->writing || state_->pending != state_->logical || state_->desired != state_->scale ||
				   (state_->root && (state_->root->pending() || state_->root->animating())) ||
				   (state_->pump && state_->pump->wanted()));
	}
	paint::Extent Window::extent() const
	{
		return state_->logical;
	}
	paint::Extent Window::configured_extent() const
	{
		return state_->pending;
	}
	void Window::minimum_size(paint::Extent size)
	{
		auto& s = *state_;
		if (!s.toplevel || size.width < 0 || size.height < 0) return;
		xdg_toplevel_set_min_size(s.toplevel, size.width, size.height);
		// A new hint does not request a configure. Grow a floating window once;
		// subsequent compositor sizes still take precedence.
		if (s.managed_size) return;
		s.pending.width = std::max(s.pending.width, size.width);
		s.pending.height = std::max(s.pending.height, size.height);
		s.suggested = s.pending;
	}
	double Window::scale() const
	{
		return state_->scale;
	}
	bool Window::maximized() const
	{
		return state_->maximized;
	}
	void Window::maximize(bool on)
	{
		if (!state_->toplevel) return;
		if (on) xdg_toplevel_set_maximized(state_->toplevel);
		else xdg_toplevel_unset_maximized(state_->toplevel);
	}
	void Window::minimize()
	{
		if (state_->toplevel) xdg_toplevel_set_minimized(state_->toplevel);
	}
	void Window::begin_move(session::Pointer const& press)
	{
		auto* seat = state_->link->seat.handle();
		if (seat && state_->toplevel && press.phase == session::Pointer::Phase::press)
			xdg_toplevel_move(state_->toplevel, seat, press.serial);
	}
	ui::Interaction* Window::input()
	{
		return state_->pump ? &state_->pump->input() : nullptr;
	}
	std::size_t Window::layer_bytes() const
	{
		return state_->pump ? state_->pump->layer_bytes() : 0;
	}
	void Window::clear_layers()
	{
		if (state_->pump) state_->pump->clear_layers();
	}

	Status Window::mount(ui::ViewTree root, ui::Fonts fonts)
	{
		root.displayScale(state_->scale);
		auto tree = root.update(std::chrono::steady_clock::now(), state_->options.reduced_motion);
		if (!tree) return std::unexpected(tree.error());
		if (closed()) return fail(Errc::invalid, "mount closed window");
		state_->controls.attach(nullptr);
		state_->root.emplace(std::move(root));
		state_->controls.attach(&*state_->root);
		auto size = extent();
		state_->intent.emplace(std::move(*tree), ui::Proposal{double(size.width), double(size.height)},
			std::move(fonts), state_->options.reduced_motion);
		if (state_->hidden)
		{
			state_->link->seat.attach(state_->inbox);
			if (state_->mapped)
			{
				if (auto status = state_->initialize_role(); !status) return status;
				state_->mapped = false;
			}
			state_->hidden = false;
		}
		if (state_->pump) state_->pump->request(*state_->intent);
		return {};
	}

	void Window::watch(session::Poll& poll) const
	{
		if (!state_->inbox.events.empty() && state_->configured && state_->pump && !state_->hidden)
			poll.wake_at(ui::Time{});
		if (state_->keyboard && state_->keyboard->enter_by) poll.wake_at(*state_->keyboard->enter_by);
		if (state_->returning) poll.wake_at(*state_->returning);
		if (state_->writing) (void)poll.add(state_->pump->fd());
		else if (state_->root && state_->available_slot())
		{
			if (state_->root->pending() || state_->root->animating() || (state_->pump && state_->pump->wanted()))
				poll.wake_at(ui::Time{});
			else if (auto due = state_->root->deadline()) poll.wake_at(*due);
		}
	}

	Status Window::deliverInput(ui::Time now)
	{
		return state_->deliverInput(now);
	}
	Status Window::advance(ui::Time now)
	{
		return state_->advance(now);
	}

	void Window::hide()
	{
		if (state_->hidden) return;
		state_->hidden = true;
		state_->link->seat.detach(state_->inbox);
		state_->border_hover = false;
		state_->inbox.keyboard = nullptr;
		state_->keyboard.reset();
		state_->returning.reset();
		state_->controls.attach(nullptr);
		state_->root.reset();
		state_->intent.reset();
		if (state_->pump) state_->pump->revoke();
		state_->pump.reset();
		state_->pending_serial.reset();
		state_->writing = nullptr;
		state_->slots = {};
		if (state_->credit) wl_callback_destroy(std::exchange(state_->credit, nullptr));
		if (!state_->mapped) return;
		state_->configured = false;
		wl_surface_attach(state_->surface, nullptr, 0, 0);
		wl_surface_commit(state_->surface);
	}

} // namespace retinue::wayland
