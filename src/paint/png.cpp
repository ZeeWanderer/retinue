module;

#include <cmath>
#include <cstdint>
#include <span>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster;

namespace retinue::paint
{
	namespace
	{
		Result<std::vector<std::uint8_t>> encode(BLImage const& image)
		{
			BLImageCodec codec;
			BLArray<std::uint8_t> encoded;
			auto code = codec.find_by_name("PNG");
			if (!code) code = image.write_to_data(encoded, codec);
			if (code) return fail(Errc::raster, "encode PNG", unsigned(code));
			return std::vector(encoded.data(), encoded.data() + encoded.size());
		}
	} // namespace

	Result<std::vector<std::uint8_t>> png(Image const& image)
	{
		return encode(image.native());
	}

	Result<std::vector<std::uint8_t>> png(Buffer const& buffer)
	{
		auto [width, height] = buffer.size();
		return png(buffer, {0, 0, double(width), double(height)});
	}

	Result<std::vector<std::uint8_t>> png(Buffer const& buffer, Rect crop)
	{
		auto [width, height] = buffer.size();
		if (!(crop.x >= 0 && crop.y >= 0 && crop.width > 0 && crop.height > 0 && crop.right() <= width &&
				crop.bottom() <= height))
			return fail(Errc::invalid, "PNG crop bounds");
		auto x = int(std::floor(crop.x)), y = int(std::floor(crop.y));
		auto pixels = buffer.pixels().subspan(std::size_t(y) * buffer.stride() + x);
		BLImage image;
		auto code = image.create_from_data_const(int(std::ceil(crop.right())) - x, int(std::ceil(crop.bottom())) - y,
			BL_FORMAT_PRGB32, pixels.data(), buffer.stride() * sizeof(std::uint32_t));
		if (code) return fail(Errc::raster, "map PNG source", unsigned(code));
		return encode(image);
	}
} // namespace retinue::paint
