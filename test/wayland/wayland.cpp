#include <chrono>
#include <cstdio>
#include <expected>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

import retinue.wayland;
import retinue.compute;

using namespace std::chrono_literals;
using namespace retinue;

namespace
{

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
		std::printf("Wayland %s: 6 updates at %dx%d, scale %.3f; remapped and revoked\n",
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
