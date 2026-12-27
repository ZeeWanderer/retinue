#include <charconv>
#include <cstdio>
#include <expected>
#include <fstream>
#include <string_view>
#include <vector>

import retinue.raster;

int main(int argc, char** argv)
{
	if (argc != 4) return 2;
	int edge{};
	std::string_view size(argv[2]);
	auto end = size.data() + size.size();
	auto [ptr, error] = std::from_chars(size.data(), end, edge);
	if (ptr != end || error != std::errc{} || edge < 1 || edge > 4096) return 2;
	auto source = retinue::paint::Asset::open(argv[1]);
	if (!source)
	{
		std::fprintf(stderr, "Cannot load artwork: %s\n", argv[1]);
		return 1;
	}
	auto image = source->rasterize(edge);
	if (!image) return 1;
	auto png = retinue::paint::png(*image);
	if (!png) return 1;
	std::ofstream output(argv[3], std::ios::binary);
	output.write(reinterpret_cast<char const*>(png->data()), std::streamsize(png->size()));
	output.close();
	return !output;
}
