#include <chrono>
#include <cstdio>
#include <expected>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <wayland-client.h>

import retinue.wayland;
import retinue.compute;

using namespace std::chrono_literals;
using namespace retinue;

namespace
{
	// Withhold release notifications, not frame callbacks. KWin can still
	// present normally; the client cannot recycle any of its three slots.
	bool hold{};
	unsigned callbacks{};
	wl_buffer_listener bufferListener{};
	wl_callback_listener ready{};
	wl_buffer* held{};
	void* owner{};
} // namespace

using Listener = void (**)();
extern "C" int __real_wl_proxy_add_listener(wl_proxy*, Listener, void*);
extern "C" int __wrap_wl_proxy_add_listener(wl_proxy* proxy, Listener listener, void* data)
{
	auto type = std::string_view(wl_proxy_get_class(proxy));
	if (hold && type == "wl_buffer")
	{
		bufferListener = *reinterpret_cast<wl_buffer_listener*>(listener);
		static wl_buffer_listener delay{[](void* data, wl_buffer* buffer)
			{
				held = buffer;
				owner = data;
			}};
		listener = reinterpret_cast<Listener>(&delay);
	}
	if (hold && type == "wl_callback")
	{
		ready = *reinterpret_cast<wl_callback_listener*>(listener);
		static wl_callback_listener count{[](void* data, wl_callback* callback, unsigned time)
			{
				++callbacks;
				ready.done(data, callback, time);
			}};
		listener = reinterpret_cast<Listener>(&count);
	}
	return __real_wl_proxy_add_listener(proxy, listener, data);
}

namespace
{

	Status check_pressure(wayland::Display& display, compute::Executor& executor, bool overlay)
	{
		struct Bar : ui::View
		{
			double width;
			unsigned step;
			unsigned* samples;

			auto animatableData()
			{
				return std::tie(width);
			}
			auto body() const
			{
				++*samples;
				return ui::Rectangle{}
				    .fill({0xff113355})
				    .frame({.width = width, .height = 32})
				    .wrap(ui::Handler{{1, step}});
			}
		};
		struct Panel : ui::View
		{
			ui::Observable<unsigned> step;
			unsigned* samples;
			auto body() const
			{
				return Bar{.width = step() < 2 ? 64. : 96., .step = step(), .samples = samples}.animation(
					{10s, ui::Curve::linear}, step());
			}
		};

		ui::Observable step(0u);
		unsigned samples{};
		using Role = wayland::WindowOptions::Role;
		auto window = wayland::Window::open(display, executor,
			{overlay ? Role::overlay : Role::desktop, "retinue.check", "Retinue backpressure test", {320, 180}});
		if (!window) return std::unexpected(window.error());
		auto& host = **window;
		hold = true;
		if (auto ok = host.mount(Panel{.step = step, .samples = &samples}.mount()); !ok) return ok;
		session::Poll poll;
		auto until = ui::Time::clock::now() + 5s;
		for (unsigned i = 0; i < 3; ++i)
		{
			step.set(i);
			while (callbacks <= i)
			{
				auto now = ui::Time::clock::now();
				if (now >= until) return fail(Errc::io, "no frame credit", i);
				if (auto ok = host.advance(now); !ok) return ok;
				poll.clear();
				host.watch(poll);
				if (auto ok = display.dispatch(poll, until); !ok) return ok;
			}
		}
		while (!held)
		{
			if (ui::Time::clock::now() >= until) return fail(Errc::io, "no buffer release");
			poll.clear();
			if (auto ok = display.dispatch(poll, until); !ok) return ok;
		}
		if (!host.pendingPresentation()) return fail(Errc::invalid, "expected blocked animation");
		auto before = samples;
		for (unsigned next : {2u, 3u, 4u})
		{
			step.set(next);
			if (auto ok = host.advance(ui::Time::clock::now()); !ok) return ok;
			if (host.drawing() || samples != before || !host.pendingPresentation())
				return fail(Errc::invalid, "sampled a view without backing storage");
			poll.clear();
			host.watch(poll);
			auto deadline = ui::Time::clock::now() + 2ms;
			if (auto ok = poll.wait(deadline); !ok) return ok;
			if (ui::Time::clock::now() < deadline) return fail(Errc::invalid, "blocked window requested a redraw wake");
		}
		bufferListener.release(owner, held);
		if (auto ok = host.advance(ui::Time::clock::now()); !ok) return ok;
		if (!host.drawing() || samples != before + 1) return fail(Errc::invalid, "missed release");
		while (host.drawing())
		{
			if (ui::Time::clock::now() >= until) return fail(Errc::io, "resumed presentation timeout");
			poll.clear();
			host.watch(poll);
			if (auto ok = display.dispatch(poll, until); !ok) return ok;
			if (auto ok = host.advance(ui::Time::clock::now()); !ok) return ok;
		}
		if (host.input()->accepted()->hit({12, 12}) != ui::Action{1, 4})
			return fail(Errc::invalid, "resumed with stale intent");
		return {};
	}

	Status check(bool overlay)
	{
		auto display = wayland::Display::connect();
		if (!display) return std::unexpected(display.error());
		compute::Executor executor(3);
		session::Controller controller;
		using Role = wayland::WindowOptions::Role;
		auto window = wayland::Window::open(*display, executor,
			{overlay ? Role::overlay : Role::desktop, "retinue.check", "Retinue presentation test", {320, 180},
				&controller, true});
		if (!window) return std::unexpected(window.error());
		auto& host = **window;
		struct view : ui::View
		{
			ui::Observable<unsigned> step;
			view(ui::Observable<unsigned> step) : step(step) {}
			bool operator==(view const&) const = default;
			auto body() const
			{
				return ui::RoundedRectangle{.cornerRadius = 4}
				    .fill({0xff113355u + step() * 0x4400u})
				    .frame({.width = 64, .height = 32})
				    .wrap(ui::Handler{{ui::reducedMotion() ? 1u : 2u, step()}})
				    .padding(8);
			}
		};
		ui::Observable step(0u);
		session::Poll poll;
		auto until = session::Poll::Clock::now() + 5s;
		bool interrupted = false;
		paint::Extent latest{};
		bool accepted_intermediate{};
		for (unsigned i = 0; i < 6; ++i)
		{
			if (i == 2)
			{
				auto size = host.configured_extent();
				paint::Extent requested{size.width + 17, size.height + 9};
				host.minimum_size(requested);
				if (host.configured_extent() != (overlay ? size : requested))
					return fail(Errc::invalid, "desktop minimum size");
				host.minimum_size({1, 1});
				if (host.configured_extent() != (overlay ? size : requested))
					return fail(Errc::invalid, "lower minimum must not shrink the window");
			}
			if (i == 3)
			{
				host.hide();
				if (host.input() && host.input()->accepted()) return fail(Errc::invalid, "unmapped input");
			}
			step.set(i);
			if (i == 0 || i == 3)
			{
				if (auto status = host.mount(view(step).mount()); !status) return status;
			}
			for (;;)
			{
				auto now = session::Poll::Clock::now();
				if (host.closed() || now >= until) return fail(Errc::io, "presentation timeout", i);
				if (auto status = host.advance(now); !status) return status;
				if (i == 1 && host.drawing() && !interrupted)
				{
					host.hide();
					if (host.drawing()) return fail(Errc::invalid, "revoked writer");
					if (auto status = host.mount(view(step).mount()); !status) return status;
					interrupted = true;
				}
				if (i == 2 && !overlay && host.drawing() && !latest.width)
				{
					auto size = host.configured_extent();
					host.minimum_size({size.width + 13, size.height + 7});
					latest = {size.width + 19, size.height + 9};
					host.minimum_size(latest);
					if (!host.drawing()) return fail(Errc::invalid, "resize cancelled a writer");
				}
				if (auto* input = host.input();
					input && input->accepted() && input->accepted()->hit({12, 12}) == ui::Action{1, i})
				{
					if (i != 2 || overlay) break;
					if (host.extent() == latest && !host.drawing()) break;
					if (host.extent() != latest) accepted_intermediate = true;
				}
				poll.clear();
				host.watch(poll);
				if (auto status = display->dispatch(poll, until); !status) return status;
			}
		}
		host.hide();
		if (!overlay && !accepted_intermediate) return fail(Errc::invalid, "resize starved presentation");
		if (!interrupted) return fail(Errc::invalid, "missed interruption");
		if (host.input() && host.input()->accepted()) return fail(Errc::invalid, "hidden interaction");
		if (auto status = check_pressure(*display, executor, overlay); !status) return status;
		std::printf("Wayland %s: 6 updates at %dx%d, scale %.3f; remapped and revoked; backpressure verified\n",
			overlay ? "overlay" : "desktop", host.extent().width, host.extent().height, host.scale());
		return {};
	}

} // namespace

int main(int argc, char** argv)
{
	auto status = check(argc == 2 && std::string_view(argv[1]) == "--overlay");
	if (status) return 0;
	std::fprintf(stderr, "%s (%u)\n", status.error().operation.data(), status.error().detail);
	return 1;
}
