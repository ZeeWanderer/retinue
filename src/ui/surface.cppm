module;

#include <expected>
#include <utility>

export module retinue.surface;
export import :input;
export import retinue.raster;
import retinue.compute;

export namespace retinue::ui
{

	class Frame
	{
	public:
		[[nodiscard]] Layout const& layout() const
		{
			return sample_.visible;
		}
		[[nodiscard]] paint::Buffer const& buffer() const
		{
			return pixels_.buffer();
		}
		[[nodiscard]] paint::Buffer release() &&
		{
			return std::move(pixels_).release();
		}

	private:
		friend class Surface;
		Frame(Presentation sample, paint::Candidate pixels, RootSnapshot root)
			: sample_(std::move(sample)), pixels_(std::move(pixels)), root_(std::move(root))
		{
		}
		Presentation sample_;
		paint::Candidate pixels_;
		RootSnapshot root_;
	};

	// The event owner has one publication point. Graphs pin their inputs and
	// backing, never the window or a live component's subscriptions.
	class Surface
	{
	public:
		explicit Surface(paint::Extent size, double scale = 1) : output_(size, scale) {}

		[[nodiscard]] Layout const& accepted() const
		{
			return input_.accepted();
		}
		[[nodiscard]] Interaction& input()
		{
			return input_;
		}
		[[nodiscard]] bool moving() const
		{
			return last_.interval.has_value();
		}
		[[nodiscard]] auto layer_bytes() const
		{
			return output_.layer_bytes();
		}
		void prepare_optional(compute::Executor& pool)
		{
			output_.prepare_optional(pool);
		}
		void clear_layers()
		{
			output_.clear_layers();
		}

		[[nodiscard]] Result<compute::Product<Frame>> draw(compute::Graph& graph, paint::Buffer buffer,
			RootSnapshot tree, Proposal proposal, Fonts fonts = {}, Transaction transaction = {})
		{
			if (!tree) return fail(Errc::invalid, "missing view root");
			auto lease = output_.prepare(std::move(buffer), {});
			if (!lease) return std::unexpected(lease.error());
			if (auto owner = tree->owner.lock()) owner->managed = true;
			auto placed = arrange(graph, tree, proposal, std::move(fonts), last_.destination);
			return graph.produce(
				[lease = std::move(*lease), previous = last_, transaction, root = std::move(tree)](
					compute::Team& team, Layout const& layout) mutable -> Result<Frame>
				{
					auto next = sample(previous, layout, transaction);
					if (!next) return std::unexpected(next.error());
					auto before = previous.visible ? previous.visible->ink : paint::Scene{};
					auto pixels = std::move(lease).render(team, before, next->visible->ink);
					if (!pixels) return std::unexpected(pixels.error());
					return Frame(std::move(*next), std::move(*pixels), std::move(root));
				},
				placed);
		}

		template <class Commit>
		[[nodiscard]] bool present(Frame& frame, Commit&& commit)
		{
			if (!output_.present(frame.pixels_, std::forward<Commit>(commit))) return false;
			if (auto owner = frame.root_->owner.lock()) owner->publish(frame.root_->publication);
			last_ = std::move(frame.sample_);
			input_.publish(last_.visible);
			return true;
		}

		void resize(paint::Extent size, double scale)
		{
			// The previous layout still describes the visible frame until present succeeds.
			output_.resize(size, scale);
		}

		void revoke()
		{
			output_.revoke();
			last_ = {};
			input_.publish({});
		}

	private:
		paint::Output output_;
		Presentation last_;
		Interaction input_;
	};

} // namespace retinue::ui
