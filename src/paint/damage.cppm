module;

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>
#include <pixman.h>

export module retinue.damage;
import retinue.geometry;
import retinue.result;

export namespace retinue::paint
{

	struct Extent
	{
		int width, height;
		bool operator==(Extent const&) const = default;
	};

	// Device pixels, half-open. Pixman's region bands are disjoint even if multiple
	// independent invalidations affect the same translucent content.
	class Damage
	{
	public:
		Damage()
		{
			pixman_region32_init(&region_);
		}
		explicit Damage(Extent size) : Damage()
		{
			include({0, 0, double(size.width), double(size.height)});
		}
		Damage(Damage const& other) : Damage()
		{
			status_ = other.status_;
			if (status_) check(pixman_region32_copy(&region_, &other.region_));
		}
		Damage(Damage&& other) noexcept : Damage()
		{
			swap(other);
		}
		Damage& operator=(Damage other) noexcept
		{
			swap(other);
			return *this;
		}
		~Damage()
		{
			pixman_region32_fini(&region_);
		}

		void include(Rect pixels)
		{
			if (!status_ || pixels.empty()) return;
			constexpr double limit = 1 << 29;
			if (!(pixels.x >= -limit && pixels.y >= -limit && pixels.right() <= limit && pixels.bottom() <= limit))
			{
				status_ = fail(Errc::invalid, "damage coordinates");
				return;
			}
			auto x = int(std::floor(pixels.x)), y = int(std::floor(pixels.y));
			check(pixman_region32_union_rect(
				&region_, &region_, x, y, int(std::ceil(pixels.right())) - x, int(std::ceil(pixels.bottom())) - y));
		}
		void merge(Damage const& other)
		{
			if (!status_) return;
			if (!other.status_) status_ = other.status_;
			else check(pixman_region32_union(&region_, &region_, &other.region_));
		}
		void clip(Extent size)
		{
			if (status_) check(pixman_region32_intersect_rect(&region_, &region_, 0, 0, size.width, size.height));
		}
		[[nodiscard]] Status status() const
		{
			return status_;
		}
		[[nodiscard]] bool empty() const
		{
			return !pixman_region32_not_empty(&region_);
		}
		[[nodiscard]] std::span<pixman_box32_t const> boxes() const
		{
			int count;
			auto* boxes = pixman_region32_rectangles(&region_, &count);
			return {boxes, std::size_t(count)};
		}

	private:
		void swap(Damage& other) noexcept
		{
			std::swap(region_, other.region_);
			std::swap(status_, other.status_);
		}
		void check(pixman_bool_t ok)
		{
			if (!ok) status_ = fail(Errc::allocation, "damage region");
		}
		Status status_;
		pixman_region32_t region_;
	};

} // namespace retinue::paint
