#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.warframe.player;
import retinue.warframe.responses;
import retinue.warframe.ui;

namespace
{
	using namespace retinue;
	using namespace warframe;
	using namespace std::chrono_literals;
	using session::Address;

	struct Fixture
	{
		static constexpr Address base = 0x100000;
		static constexpr layout::Registry registry{0x100, 0x48, 0x374};
		static constexpr layout::Resources resources{0x300, 8, 16, 0x18, 0x28, 0x34};
		static constexpr layout::Equipment fields{
			registry, resources, {24, 32, 44, 49, 50, 56, 64}, {0x30, 16, 0x40, 32, 8}, 0x810, 0x820, 0x830, 0x338};
		std::string bytes = std::string(0x10000, '\0');

		void put(unsigned offset, auto value)
		{
			REQUIRE(offset + sizeof(value) <= bytes.size());
			std::memcpy(bytes.data() + offset, &value, sizeof(value));
		}
		void ref(unsigned offset, unsigned target)
		{
			put(offset, base + target);
		}
		void table(unsigned offset, unsigned target, unsigned size)
		{
			ref(offset, target);
			put(offset + 8, size);
			put(offset + 12, size);
		}
		void type(unsigned descriptor, unsigned slot, std::string name)
		{
			REQUIRE(name.size() < 128);
			ref(resources.blocks, 0x500);
			ref(0x500, 0x5000);
			auto at = (slot + 1) * 128;
			put(descriptor + resources.leaf, at << 16);
			bytes.replace(0x5000 + at, name.size(), name);
		}
		session::Observation sample()
		{
			session::Capture capture{bytes, {{base, 0, bytes.size()}}, false};
			auto maps = std::format("{:x}-{:x} rw-p 0 0:0 0 [heap]\n", base, base + bytes.size());
			auto result = session::Observation::replay(std::move(maps), std::move(capture), {2s, 8u << 20, 0});
			REQUIRE(bool(result));
			return std::move(*result);
		}
		layout::Inventory stacks(layout::QuantityMode mode)
		{
			layout::Inventory data{
				registry, resources, 0x680, 0x90, 0x100, 0x110, 0x120, {mode, 0x4321234, 0x556680, 7, 5}};
			table(0x148, 0x200, 16);
			ref(0x208, 0x350);
			ref(0x350, 0x1000);
			ref(0x1008, 0x680);
			ref(0x1010, 0x350);
			put(0x1090, 0x1234u);
			table(0x1100, 0x2000, 16);
			table(0x1120, 0x3000, 0x58);
			type(0x4000, 0, "/Lotus/Test");
			ref(0x2000, 0x4000);
			auto v = 157u ^ data.quantity.count_mask;
			auto term = unsigned((base + 0x200c) >> 5);
			auto encoded = std::rotr(mode == layout::QuantityMode::xor_address ? v ^ term : v + term, 7);
			put(0x200c, encoded);
			put(0x2008, mode == layout::QuantityMode::xor_address ? encoded ^ data.quantity.check_mask :
						mode == layout::QuantityMode::negated     ? 0u - encoded :
																	encoded + data.quantity.check_mask);
			type(0x4100, 1, "/Lotus/Build");
			ref(0x3010, 0x4100);
			bytes[0x3000] = 5;
			bytes.replace(0x3018, 4, "2390");
			bytes[0x3027] = 11;
			bytes[0x3037] = bytes[0x3047] = bytes[0x3057] = 15;
			return data;
		}

		void pools()
		{
			table(0x148, 0x200, 16);
			put(0x200, registry.rules);
			ref(0x208, 0x350);
			ref(0x350, 0x1000);
			ref(0x1430, 0x3300);
			ref(0x3300, 0x3600);
			ref(0x3608, fields.items);
			table(0x3630, 0x3800, 12 * 16);
			put(0x338, 50.);
			ref(0x3c08, fields.variants);
			table(0x3c40, 0x6000, 9 * 32);
			type(0x9000, 12, "/Lotus/Types/Game/PowerSuits/PlayerPowerSuit");
			type(0x9100, 13, "/Lotus/Group");
			ref(0x9118, 0x9000);
			for (unsigned i = 0; i < 12; ++i)
			{
				auto item = 0x7000 + i * 128;
				auto descriptor = 0x8000 + i * 128;
				ref(0x3800 + i * 16, 0x4000 + i * 8);
				ref(0x4000 + i * 8, item);
				put(item + 24, i / 3 == 2 ? 5u : i / 3);
				ref(item + 32, descriptor);
				put(item + 44, 1u);
				put(item + 49, char(0x20));
				type(descriptor, i, "/Lotus/Item" + std::to_string(i));
				if (i >= 9)
				{
					ref(descriptor + 0x18, 0x9100);
				}
				else
				{
					ref(0x6000 + i * 32, descriptor);
					table(0x6008 + i * 32, 0x6500 + i * 8, 8);
					ref(0x6500 + i * 8, i ? descriptor : 0x8080);
				}
			}
		}
	};

	TEST_CASE("rotation seed requires one initialized primary profile and validated class methods")
	{
		Fixture f;
		layout::Account fields{f.registry, 0x6000, 0x6100, 0x6000, 0x7000, 0x38, 8, true, 0x80, 0xa0};
		f.table(0x148, 0x200, 16);
		f.ref(0x208, 0x350);
		f.ref(0x350, 0x1000);
		f.ref(0x1000, 0x4000);
		f.ref(0x4000, fields.selector);
		f.table(0x1038, 0x2000, 8);
		f.ref(0x2000, 0x380);
		f.ref(0x380, 0x3000);
		f.ref(0x3000, 0x5000);
		f.ref(0x5000, fields.getter);
		f.ref(0x5008, 0x6200);
		f.bytes.replace(0x6200, 5, "\x48\x8b\x41\x38\xc3");
		f.bytes.replace(0x3081, 3, "\xe6\xa1\x09");
		auto read = [&]
		{
			auto memory = f.sample();
			return player::account_seed(memory, f.base, fields);
		};
		auto check_seed = [&]
		{
			auto result = read();
			REQUIRE(result.has_value());
			REQUIRE(result->has_value());
			CHECK(**result == 0xe6a109u);
		};
		check_seed();
		bool absent = false;
		SUBCASE("alternate text field")
		{
			fields.packed = false;
			f.bytes[0x308f] = 15;
			f.bytes.replace(0x30a0, 8, "00e6a109");
			f.bytes[0x30af] = 7;
			check_seed();
			f.bytes[0x30a3] = 'x';
		}
		SUBCASE("empty")
		{
			f.put(0x3080, 0u);
			absent = true;
		}
		SUBCASE("non-primary")
		{
			f.ref(0x3038, 0x1000);
			absent = true;
		}
		SUBCASE("manager not registered")
		{
			f.put(0x208, Address{});
			absent = true;
		}
		SUBCASE("unreadable manager is not absence")
		{
			f.ref(0x208, 0x20000);
		}
		SUBCASE("second primary")
		{
			f.table(0x1038, 0x2000, 16);
			f.ref(0x2008, 0x388);
			f.ref(0x388, 0x3100);
			f.ref(0x3100, 0x5000);
		}
		SUBCASE("wrong getter")
		{
			f.bytes[0x6203] = 0x39;
		}
		SUBCASE("method belongs to adjacent class")
		{
			f.ref(0x4000, 0x5000);
			f.ref(0x4008, fields.selector);
			absent = true;
		}
		auto result = read();
		if (absent)
		{
			REQUIRE(result.has_value());
			CHECK_FALSE(result->has_value());
		}
		else CHECK_FALSE(result.has_value());
	}

	TEST_CASE("a stable registry with no registered movies is distinct from invalid movie candidates")
	{
		Fixture f;
		layout::Display display{};
		display.registry = 0x1000;
		display.descriptor = 0x1100;
		f.table(display.registry, 0x2000, 16);
		SUBCASE("before the first movie")
		{
			auto memory = f.sample();
			ui::Reader reader{memory, f.base, display};
			auto scan = reader.scan_registry();
			REQUIRE(scan.has_value());
			CHECK(scan->movies.empty());
			CHECK_FALSE(reader.registry().has_value());
		}
		SUBCASE("unreadable candidate")
		{
			f.ref(0x2000, 0x20000);
			f.ref(0x2008, display.descriptor);
			auto memory = f.sample();
			ui::Reader reader{memory, f.base, display};
			CHECK_FALSE(reader.scan_registry().has_value());
		}
		SUBCASE("invalid bounds")
		{
			f.table(display.registry, 0x2000, 13);
			auto memory = f.sample();
			ui::Reader reader{memory, f.base, display};
			CHECK_FALSE(reader.scan_registry().has_value());
		}
	}

	TEST_CASE("response changes depend on complete bytes, not the address alone")
	{
		Fixture f;
		responses::Reader reader(f.base, {0x100, 0x40, 8, 16});
		auto poll = [&]
		{
			auto memory = f.sample();
			return reader.poll(memory);
		};
		REQUIRE(poll() == std::nullopt);
		f.ref(0x100, 0x200);
		f.ref(0x240, 0x300);
		f.ref(0x300, 0x400);
		f.ref(0x400, 0x500);
		f.ref(0x518, 0x600);
		f.bytes.replace(0x600, 5, "first");
		auto first = poll();
		REQUIRE(bool(first));
		REQUIRE(first->has_value());
		CHECK_FALSE((*first)->indirect);
		CHECK_FALSE((*first)->inventory);
		REQUIRE(poll() == std::nullopt);
		f.ref(0x600, 0x700);
		std::string data(65536, 'a');
		data += "LastInventorySync";
		f.bytes.resize(0x700 + data.size());
		f.bytes.replace(0x700, data.size(), data);
		CHECK_FALSE(bool(poll()));
		f.bytes.push_back('\0');
		auto large = poll();
		REQUIRE(bool(large));
		REQUIRE(large->has_value());
		CHECK((*large)->indirect);
		CHECK((*large)->inventory);
		CHECK(*(*large)->bytes == data);
		CHECK(*(*first)->bytes == "first");
		REQUIRE(poll() == std::nullopt);
		f.bytes[0x700 + 65536] = '\0';
		auto shorter = poll();
		REQUIRE(bool(shorter));
		REQUIRE(shorter->has_value());
		CHECK((*shorter)->bytes->size() == 65536);
		f.bytes[0x700 + 65536] = 'L';
		auto longer = poll();
		REQUIRE(bool(longer));
		REQUIRE(longer->has_value());
		CHECK(*(*longer)->bytes == data);
		f.put(0x518, UINT64_MAX);
		CHECK_FALSE(bool(poll()));
		f.put(0x518, Address{});
		CHECK(poll() == std::nullopt);
	}

	TEST_CASE("inventory snapshots preserve stack counts and foundry identity across layouts")
	{
		using enum layout::QuantityMode;
		for (auto mode : {xor_address, subtract_address, negated})
		{
			Fixture f;
			auto bindings = f.stacks(mode);
			auto sample = f.sample();
			auto result = player::inventory(sample, f.base, bindings);
			REQUIRE(bool(result));
			auto& snapshot = *result;
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->sync == "341200000000000000000000");
			REQUIRE(snapshot->items.size() == 1);
			CHECK(snapshot->items.begin()->second == 157);
			REQUIRE(snapshot->pending.size() == 1);
			CHECK(snapshot->pending.begin()->second.completion_ms == 2390000);
			CHECK(snapshot->pending.begin()->second.recipe == "/Lotus/Build");
			f.bytes[0x2008] ^= 1;
			sample = f.sample();
			CHECK_FALSE(bool(player::inventory(sample, f.base, bindings)));
		}
	}

	TEST_CASE("a readable registry without a profile has no inventory sample")
	{
		Fixture f;
		auto data = f.stacks(layout::QuantityMode::negated);
		f.ref(0x1008, 0x700);
		auto sample = f.sample();
		auto result = player::inventory(sample, f.base, data);
		REQUIRE(bool(result));
		CHECK_FALSE(result->has_value());
	}

	TEST_CASE("unverified inventory never becomes an empty inventory")
	{
		Fixture f;
		auto data = f.stacks(layout::QuantityMode::negated);
		SUBCASE("ambiguous holder")
		{
			f.table(0x148, 0x200, 32);
			f.ref(0x218, 0x350);
		}
		SUBCASE("wrong backlink")
		{
			f.ref(0x1010, 0x200);
		}
		SUBCASE("unreadable profile candidate is not clean absence")
		{
			f.put(0x350, UINT64_MAX);
		}
		SUBCASE("unsynchronized")
		{
			f.put(0x1090, 0u);
		}
		SUBCASE("corrupt table")
		{
			f.put(0x1108, 15u);
		}
		SUBCASE("address overflow")
		{
			f.put(0x500, UINT64_MAX);
		}
		SUBCASE("invalid job string")
		{
			f.bytes[0x3027] = 28;
		}
		auto sample = f.sample();
		CHECK_FALSE(bool(player::inventory(sample, f.base, data)));
	}

	TEST_CASE("equipment pools follow game rules, family order and variant modes")
	{
		Fixture f;
		f.pools();
		auto sample = f.sample();
		auto data = player::metadata(sample, f.base, f.fields);
		REQUIRE(bool(data));
		CHECK(data->primaries.size() == 3);
		CHECK(data->secondaries.size() == 3);
		CHECK(data->melees.size() == 3);
		REQUIRE(data->suits.size() == 3);
		CHECK(data->suits.front() == "/Lotus/Item9");
		REQUIRE(data->suit_aliases.size() == 2);
		CHECK(data->suit_aliases.back().canonical == "/Lotus/Item9");
		REQUIRE(data->weapon_aliases.size() == 1);
		CHECK(data->weapon_aliases.front().canonical == "/Lotus/Item1");
	}

	TEST_CASE("catalog rejects partial or ambiguous evidence")
	{
		Fixture f;
		f.pools();
		SUBCASE("duplicate store")
		{
			f.ref(0x1438, 0x3700);
			f.ref(0x3708, f.fields.items);
			f.table(0x3730, 0x3800, 12 * 16);
		}
		SUBCASE("two equally strong variants")
		{
			f.ref(0x3d08, f.fields.variants);
			f.table(0x3d40, 0x6000, 9 * 32);
		}
		SUBCASE("expired entry leaves too few eligible weapons")
		{
			f.put(0x7040, std::int64_t{30});
		}
		SUBCASE("inheritance loop")
		{
			f.ref(0x9118, 0x9100);
		}
		auto sample = f.sample();
		CHECK_FALSE(bool(player::metadata(sample, f.base, f.fields)));
	}
} // namespace
