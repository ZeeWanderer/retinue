module;
#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

export module retinue.test.frames;
export import retinue.compute;
export import retinue.controls;
export import retinue.pump;

export namespace retinue::bench
{
	struct Options
	{
		std::string_view name;
		paint::Extent size;
		unsigned scale, count, buffers;
	};

	struct Frame
	{
		double total, input, update, submit, wait, finish;
		std::size_t first, pixels, repairs, layers;
		bool presented;
	};

	struct Run
	{
		unsigned workers{};
		std::size_t columns{}, items{}, visible{};
		unsigned long peak{}, resident{};
		double first{}, cpu_ms_per_sample{};
		bool ticks{};
		std::vector<Frame> frames;
	};

	struct Trace
	{
		virtual ~Trace() = default;
		virtual Status input(unsigned, ui::Time, session::Controls&, ui::Interaction&) = 0;
		virtual void publish() {}
		virtual void resize(paint::Extent) {}
		virtual Status accepted(unsigned, ui::Interaction const&, Run&) = 0;
		virtual Status finish(ui::Time, session::Controls&, ui::Interaction&)
		{
			return {};
		}
		bool ticks{};
		std::size_t first{};
	};

	// First accepted frame only. Look for a real scroll target, including when
	// a window contains a second scrollable area above its results.
	Result<ui::ScrollArea> lower_list(ui::Interaction const&);

	Result<Run> measure(Options const&, compute::Executor&, session::Controller&, ui::ViewTree&, ui::Fonts, Trace&,
		double buffer_scale = 1., unsigned rate = 120);

	int run(int argc, char** argv, char const* binary, std::span<char const* const> cases, paint::Extent,
		Result<Run> (*replay)(Options const&));
} // namespace retinue::bench
