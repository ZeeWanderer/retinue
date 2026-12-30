module;

#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

export module retinue.raster;
export import retinue.damage;
export import retinue.scene;
import retinue.compute;

namespace retinue::paint::detail
{

	struct Preparation;
	struct Coverage;
	using Prepared = std::shared_ptr<Coverage const>;
	struct Residency;
	using History = std::shared_ptr<Residency const>;
	struct Epoch
	{
	};
	struct Stamp
	{
		std::shared_ptr<Epoch const> epoch;
		std::uint64_t sequence{};
	};

} // namespace retinue::paint::detail

export namespace retinue::paint
{

	class Output;
	class Pass;
	class Buffer;
	[[nodiscard]] Result<std::vector<std::uint8_t>> png(Buffer const&);
	[[nodiscard]] Result<std::vector<std::uint8_t>> png(Buffer const&, Rect crop);
	[[nodiscard]] Result<std::vector<std::uint8_t>> png(Image const&);
	class Candidate;

	// The host transfers exclusive write access after compositor release. The
	// storage owner can also be a mapped pool with an alias to the selected slice.
	class Buffer
	{
	public:
		[[nodiscard]] static Result<Buffer> allocate(Extent size)
		{
			if (!valid(size, size.width)) return fail(Errc::invalid, "buffer geometry");
			std::shared_ptr<std::uint32_t[]> data(new (std::nothrow) std::uint32_t[capacity(size, size.width)]);
			if (!data) return fail(Errc::allocation, "pixel buffer");
			return Buffer(size, size.width, std::move(data));
		}
		[[nodiscard]] static Result<Buffer> map(
			Extent size, int stride, std::shared_ptr<std::uint32_t[]> backing, std::size_t words)
		{
			if (!backing || !valid(size, stride) || capacity(size, stride) > words)
				return fail(Errc::invalid, "buffer mapping");
			return Buffer(size, stride, std::move(backing));
		}
		Buffer(Buffer&&) = default;
		Buffer& operator=(Buffer&&) = default;
		[[nodiscard]] Extent size() const
		{
			return size_;
		}
		[[nodiscard]] int stride() const
		{
			return stride_;
		}
		[[nodiscard]] std::span<std::uint32_t const> pixels() const
		{
			return data_ ? std::span(data_.get(), capacity(size_, stride_)) : std::span<std::uint32_t const>{};
		}

	private:
		friend class Pass;
		friend class Output;
		Buffer(Extent size, int stride, std::shared_ptr<std::uint32_t[]> backing)
			: size_(size), stride_(stride), data_(std::move(backing))
		{
		}
		static bool valid(Extent size, int stride)
		{
			return size.width > 0 && size.height > 0 && stride >= size.width && size.width <= 65535 &&
			       size.height <= 65535;
		}
		static std::size_t capacity(Extent size, int stride)
		{
			return std::size_t(stride) * size.height;
		}
		Extent size_;
		int stride_;
		std::shared_ptr<std::uint32_t[]> data_;
		detail::Stamp contents_;
	};

	class Candidate
	{
	public:
		[[nodiscard]] Buffer const& buffer() const
		{
			return buffer_;
		}
		[[nodiscard]] Buffer release() &&
		{
			return std::move(buffer_);
		}

	private:
		friend class Pass;
		friend class Output;
		Candidate(Buffer buffer, detail::Stamp ticket, Damage changes, detail::History history,
			std::shared_ptr<detail::Preparation> preparation)
			: buffer_(std::move(buffer)), ticket_(std::move(ticket)), changes_(std::move(changes)),
			  history_(std::move(history)), preparation_(std::move(preparation))
		{
		}
		Buffer buffer_;
		detail::Stamp ticket_;
		Damage changes_;
		detail::History history_;
		std::shared_ptr<detail::Preparation> preparation_;
	};

	class Pass
	{
	public:
		[[nodiscard]] Damage const& repairs() const
		{
			return repairs_;
		}
		[[nodiscard]] compute::Product<Candidate> encode(compute::Graph&, Scene) &&;
		[[nodiscard]] Result<Candidate> render(compute::Team&, Scene const& accepted, Scene next) &&;

	private:
		friend class Output;
		Pass(Buffer buffer, detail::Stamp ticket, Damage changes, Damage repairs, double scale, detail::History history,
			detail::Prepared ready)
			: buffer_(std::move(buffer)), ticket_(std::move(ticket)), changes_(std::move(changes)),
			  repairs_(std::move(repairs)), scale_(scale), history_(std::move(history)), ready_(std::move(ready))
		{
		}
		Buffer buffer_;
		detail::Stamp ticket_;
		Damage changes_, repairs_;
		double scale_;
		detail::History history_;
		detail::Prepared ready_;
		bool stable_{};
	};

	// Only the event owner mutates the history. A pass does not borrow Output,
	// so a window may be destroyed before a worker finishes drawing for it.
	class Output
	{
	public:
		explicit Output(Extent size, double scale = 1) : size_(size), scale_(scale) {}
		Output(Output const&) = delete;
		Output& operator=(Output const&) = delete;

		[[nodiscard]] std::size_t layer_bytes() const;
		// Only an idle event owner may initiate future work, never a frame dependency.
		void prepare_optional(compute::Executor&);
		void clear_layers()
		{
			samples_.reset();
			retire();
			cleared_through_ = pending_;
		}

		void resize(Extent size, double scale)
		{
			if (size == size_ && scale == scale_) return;
			// Buffer contents depend on extent. Local raster samples depend on scale,
			// clip and placement, not on the size of an unrelated outer backing.
			if (scale != scale_) samples_.reset();
			reset_backing();
			size_ = size;
			scale_ = scale;
		}

		void revoke()
		{
			reset_backing();
			samples_.reset();
		}

		// Changes are relative to the last accepted scene, not the previous draft.
		[[nodiscard]] Result<Pass> prepare(Buffer buffer, Damage changes)
		{
			if (!buffer.data_ || buffer.size_ != size_ || !(scale_ > 0 && std::isfinite(scale_)))
				return fail(Errc::invalid, "output backing or scale");
			if (auto status = changes.status(); !status) return std::unexpected(status.error());
			if (accepted_ == 0) changes = Damage(size_);
			else changes.clip(size_);
			if (auto status = changes.status(); !status) return std::unexpected(status.error());
			auto const stamp = std::exchange(buffer.contents_, {});
			Damage repairs;
			if (stamp.epoch != epoch_ || accepted_ - stamp.sequence > history_.size())
			{
				repairs = Damage(size_);
			}
			else
			{
				repairs = changes;
				for (auto n = stamp.sequence; n < accepted_; ++n) repairs.merge(history_[n % history_.size()]);
			}
			if (auto status = repairs.status(); !status) return std::unexpected(status.error());
			return Pass{std::move(buffer), {epoch_, ++pending_}, std::move(changes), std::move(repairs), scale_,
				samples_, snapshot()};
		}

		template <class F>
			requires std::is_nothrow_invocable_r_v<bool, F&, Buffer const&, Damage const&>
		bool present(Candidate& frame, F&& commit)
		{
			if (!frame.buffer_.data_ || frame.ticket_.epoch != epoch_ || frame.ticket_.sequence != pending_)
				return false;
			auto sequence = frame.ticket_.sequence;
			frame.ticket_ = {};
			if (!commit(std::as_const(frame.buffer_), std::as_const(frame.changes_))) return false;
			history_[accepted_ % history_.size()] = std::move(frame.changes_);
			frame.buffer_.contents_ = {epoch_, ++accepted_};
			// An older graph can still present, but cannot repopulate a cleared cache.
			if (sequence > cleared_through_)
			{
				samples_ = std::move(frame.history_);
				preparation_ = std::move(frame.preparation_);
			}
			return true;
		}

	private:
		Extent size_;
		double scale_;
		std::shared_ptr<detail::Epoch const> epoch_ = std::make_shared<detail::Epoch>();
		std::uint64_t pending_{};
		std::uint64_t cleared_through_{};
		std::shared_ptr<detail::Preparation> preparation_;
		detail::Prepared snapshot();
		void retire();
		void reset_backing()
		{
			retire();
			epoch_ = std::make_shared<detail::Epoch>();
			accepted_ = 0;
		}
		std::uint64_t accepted_{};
		std::array<Damage, 4> history_;
		detail::History samples_;
	};

} // namespace retinue::paint
