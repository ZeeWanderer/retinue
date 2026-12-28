#include <Zydis/Zydis.h>
#include <cstddef>
#include <optional>
#include <string_view>
#include <doctest/doctest.h>

import retinue.image.evidence;

namespace
{
	using namespace retinue::image;
	using namespace std::literals;

	TEST_CASE("object and parent identities follow full-width aliases through a call")
	{
		RegisterOrigins origins;
		auto step = [&](Instruction const& ins, std::size_t)
		{
			origins.observe(ins);
		};
		REQUIRE(decode(0x1000, "\x49\x89\xcd\x4d\x89\xc6\x31\xff\xe8\0\0\0\0"sv, step));
		CHECK(origins.get(ZYDIS_REGISTER_R13) == Origin::first);
		CHECK(origins.get(ZYDIS_REGISTER_R14) == Origin::third);
		CHECK(origins.get(ZYDIS_REGISTER_DIL) == Origin::zero);
		CHECK(origins.get(ZYDIS_REGISTER_RCX) == Origin::unknown);
		CHECK(origins.get(ZYDIS_REGISTER_R8) == Origin::unknown);
		REQUIRE(decode(0x100c, "\x4c\x89\xeb\x41\xb5\x01\x45\x89\xf4"sv, step));
		CHECK(origins.get(ZYDIS_REGISTER_RBX) == Origin::first);
		CHECK(origins.get(ZYDIS_REGISTER_R13) == Origin::unknown);
		CHECK(origins.get(ZYDIS_REGISTER_R12) == Origin::unknown);
	}

	TEST_CASE("member arguments survive independent work, not alias writes or control transfers")
	{
		auto argument = [](Bytes extra)
		{
			MemberArguments values;
			auto step = [&](Instruction const& ins, std::size_t)
			{
				values.observe(ins);
			};
			REQUIRE(decode(0x1000, "\x49\x8d\x54\x24\x28"sv, step)); // lea rdx, [r12+40]
			if (!extra.empty()) REQUIRE(decode(0x1005, extra, step));
			return values.get(ZYDIS_REGISTER_RDX);
		};
		auto member = argument("\x45\x31\xc0\x90"sv);
		REQUIRE(member);
		CHECK(member->object.reg == ZYDIS_REGISTER_R12);
		CHECK(member->field == 40);
		CHECK_FALSE(argument("\x31\xd2"sv));     // edx
		CHECK_FALSE(argument("\x41\xb4\x00"sv)); // r12b
		CHECK_FALSE(argument("\xf7\xe1"sv));     // mul ecx implicitly writes edx
		CHECK_FALSE(argument("\xe8\0\0\0\0"sv));
		CHECK_FALSE(argument("\x75\x08"sv));
		CHECK_FALSE(argument("\x4b\x8d\x54\x44\x28"sv)); // indexed address
	}

	TEST_CASE("a new value in the same saved register cannot corroborate an earlier member")
	{
		MemberArguments args;
		auto step = [&](Instruction const& ins, std::size_t)
		{
			args.observe(ins);
		};
		REQUIRE(decode(0x2000, "\x48\x8b\xd9\x48\x8d\x8b\x00\x01\x00\x00"sv, step));
		auto first = args.get(ZYDIS_REGISTER_RCX);
		REQUIRE(first);
		CHECK(first->field == 256);
		REQUIRE(decode(0x200a, "\xe8\0\0\0\0\x48\x8d\x53\x20"sv, step));
		auto second = args.get(ZYDIS_REGISTER_RDX);
		REQUIRE(second);
		CHECK(first->object == second->object);
		REQUIRE(decode(0x2013, "\x48\x8b\xd8\x48\x8d\x53\x20"sv, step));
		auto third = args.get(ZYDIS_REGISTER_RDX);
		REQUIRE(third);
		CHECK(first->object != third->object);
	}
} // namespace
