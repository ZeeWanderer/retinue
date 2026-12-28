#include <cstdint>
#include <string_view>
#include <optional>
#include <doctest/doctest.h>

import retinue.image;
import retinue.warframe.serializer_p;

namespace
{
	using namespace retinue::warframe::serializer;
	using namespace std::literals;

	TEST_CASE("manifest properties have different serializer arguments")
	{
		auto read = [](std::string_view bytes, Field field)
		{
			return binding({0x1000, std::uint32_t(bytes.size()), 0x60000020, bytes}, 0x1000, field);
		};
		auto store = "\x48\x8d\x15\x10\0\0\0\x48\x8b\xcf\xff\x90\x38\x01\0\0"
					 "\x48\x8d\x53\x38\x45\x33\xc0\x48\x8b\xcf\xe8\x10\0\0\0"sv;
		auto map = "\x48\x8d\x15\x10\0\0\0\x49\x8b\xcc\xff\x90\x38\x01\0\0"
				   "\x48\x8d\x56\x20\x90\x49\x8b\xcc\xe8\x10\0\0\0"sv;
		auto a = read(store, items), b = read(map, variants);
		REQUIRE(a);
		REQUIRE(b);
		CHECK(a->offset == 0x38);
		CHECK(b->offset == 0x20);
		CHECK(a->method == 0x1010 + store.size());
		CHECK(b->method == 0x1010 + map.size());
		CHECK_FALSE(read(store, variants));
		CHECK_FALSE(read(map, items));
		auto wrong_writer = "\x48\x8d\x15\x10\0\0\0\x49\x8b\xcc\xff\x90\x38\x01\0\0"
							"\x48\x8d\x56\x20\x48\x8b\xcf\xe8\x10\0\0\0"sv;
		CHECK_FALSE(read(wrong_writer, variants));
	}
} // namespace
