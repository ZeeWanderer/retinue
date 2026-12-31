module;

#include <cmath>
#include <expected>
#include <memory>
#include <optional>
#include <utility>

export module retinue.pump;
export import retinue.surface;
export import retinue.loop;
import retinue.operation;

export namespace retinue::session
{

	struct Intent
	{
		ui::RootSnapshot tree;
		ui::Proposal proposal;
		ui::Fonts fonts;
		bool reduced_motion{};
	};

	struct Returned
	{
		paint::Buffer buffer;
		bool attached;
	};

	class Pump
	{
	public:
		[[nodiscard]] static Result<std::unique_ptr<Pump>> open(
			compute::Executor& pool, paint::Extent size, double scale = 1.)
		{
			auto pump = std::unique_ptr<Pump>(new Pump(pool, size, scale));
			if (auto ok = pump->frame_.open(); !ok) return std::unexpected(ok.error());
			return pump;
		}
		Pump(Pump const&) = delete;
		~Pump();

		[[nodiscard]] ui::Interaction& input()
		{
			return surface_.input();
		}
		[[nodiscard]] int fd() const
		{
			return frame_.fd();
		}
		[[nodiscard]] bool busy() const
		{
			return frame_.busy();
		}
		[[nodiscard]] auto layer_bytes() const
		{
			return surface_.layer_bytes();
		}
		void clear_layers()
		{
			surface_.clear_layers();
		}
		[[nodiscard]] bool wanted() const
		{
			return latest_ && (dirty_ || surface_.moving());
		}

		void request(Intent intent)
		{
			latest_ = std::move(intent);
			dirty_ = true;
		}
		[[nodiscard]] Status resize(paint::Extent size, double scale)
		{
			if (busy() || size.width <= 0 || size.height <= 0 || !(scale > 0 && std::isfinite(scale)))
				return fail(Errc::invalid, "frame resize");
			surface_.resize(size, scale);
			dirty_ = true;
			return {};
		}

		void revoke()
		{
			frame_.cancel();
			surface_.revoke();
			latest_.reset();
			dirty_ = false;
		}

		// Presentation credit and released storage are required before admission.
		[[nodiscard]] Status start(paint::Buffer buffer, ui::Time now)
		{
			if (busy() || !wanted()) return fail(Errc::invalid, "frame admission");
			compute::Graph graph;
			auto& intent = *latest_;
			auto root = surface_.draw(
				graph, std::move(buffer), intent.tree, intent.proposal, intent.fonts, {now, {}, intent.reduced_motion});
			if (!root) return std::unexpected(root.error());
			if (auto ok = frame_.start(pool_, std::move(graph), *root); !ok) return ok;
			dirty_ = false;
			return {};
		}

		// No value means not ready yet. On error the host recovers its mapped
		// slot with unknown contents, never a stamp from a failed write.
		template <class Commit>
		[[nodiscard]] Result<std::optional<Returned>> finish(Commit&& commit)
		{
			auto result = frame_.take();
			if (!result) return std::nullopt;
			auto& frame = *result;
			if (!frame) return std::unexpected(frame.error());
			bool attached = surface_.present(*frame, [&](auto const& buffer, auto const& damage) noexcept
				{ return commit(buffer, damage, *frame->layout()); });
			if (!attached && latest_) dirty_ = true;
			if (attached && !wanted()) surface_.prepare_optional(pool_);
			return Returned{std::move(*frame).release(), attached};
		}

	private:
		Pump(compute::Executor& pool, paint::Extent size, double scale) : pool_(pool), surface_(size, scale) {}
		compute::Executor& pool_;
		ui::Surface surface_;
		Operation<ui::Frame> frame_;
		std::optional<Intent> latest_;
		bool dirty_{};
	};

} // namespace retinue::session

retinue::session::Pump::~Pump() = default;
