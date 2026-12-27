module;

#include <algorithm>
#include <cstdint>

export module retinue.geometry;

export namespace retinue::paint
{

	struct Point
	{
		double x{}, y{};
		Point operator+(Point p) const
		{
			return {x + p.x, y + p.y};
		}
		bool operator==(Point const&) const = default;
	};

	struct Rect
	{
		double x{}, y{}, width{}, height{};
		bool operator==(Rect const&) const = default;
		[[nodiscard]] double right() const
		{
			return x + width;
		}
		[[nodiscard]] double bottom() const
		{
			return y + height;
		}
		[[nodiscard]] bool empty() const
		{
			return width <= 0 || height <= 0;
		}
		[[nodiscard]] bool contains(Point p) const
		{
			return x <= p.x && p.x < right() && y <= p.y && p.y < bottom();
		}
		[[nodiscard]] Rect offset(Point p) const
		{
			return {x + p.x, y + p.y, width, height};
		}
		[[nodiscard]] Rect expand(double d) const
		{
			return {x - d, y - d, width + 2 * d, height + 2 * d};
		}
		[[nodiscard]] Rect intersect(Rect r) const
		{
			auto left = std::max(x, r.x), top = std::max(y, r.y);
			return {left, top, std::max(0., std::min(right(), r.right()) - left),
				std::max(0., std::min(bottom(), r.bottom()) - top)};
		}
		[[nodiscard]] Rect enclosing(Rect r) const
		{
			if (r.empty()) return *this;
			if (empty()) return r;
			auto left = std::min(x, r.x), top = std::min(y, r.y);
			return {left, top, std::max(right(), r.right()) - left, std::max(bottom(), r.bottom()) - top};
		}
	};

	struct Color
	{
		std::uint32_t argb;
		bool operator==(Color const&) const = default;
	};

} // namespace retinue::paint
