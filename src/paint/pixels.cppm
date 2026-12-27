module;
#include <cstddef>
#include <cstdint>
#include <expected>
#include <blend2d/blend2d.h>

export module retinue.pixels;
export import retinue.raster;

export namespace retinue::paint
{
	// Borrow the source for analysis. Neither a decoder nor a mapped window
	// capture is required to store tightly packed rows.
	struct PixelRows
	{
		Extent size;
		std::uint32_t const* first;
		std::ptrdiff_t stride;
		std::uint32_t const* operator[](int y) const
		{
			return first + y * stride;
		}
	};

	inline PixelRows rows(Buffer const& source)
	{
		return {source.size(), source.pixels().data(), source.stride()};
	}
	inline Result<PixelRows> rows(Image const& source)
	{
		BLImageData data{};
		if (source.native().get_data(&data) || (data.format != BL_FORMAT_PRGB32 && data.format != BL_FORMAT_XRGB32) ||
			data.stride % 4)
			return fail(Errc::decode, "expected a color image");
		return PixelRows{
			{source.width(), source.height()}, static_cast<std::uint32_t const*>(data.pixel_data), data.stride / 4};
	}
} // namespace retinue::paint
