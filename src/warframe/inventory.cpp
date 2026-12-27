module;

#include <Zydis/Zydis.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <utility>

module retinue.warframe.layout;
import retinue.pattern;
import retinue.x64;

namespace retinue::warframe::layout::detail
{
	namespace
	{
		constexpr Pattern profiles("48 8b 99 u4 48 8b f2 8b 81 u4 48 8b f9 48 03 c3 48 3b d8 74 ? "
								   "~16 48 8b 03 48 8b 08 48 85 c9 74 ? 48 8b 01 ff 50 u1 "
								   "48 3b c6 74 ? 8b 87 u4 48 83 c3 08 48 03 87 u4 48 3b d8 75 ?");
		constexpr Pattern text_ids("0f b6 91 u4 80 fa ff 75 ? 8b 81 u4 48 a9 ff ff ff 0f b8 00 00 00 00 eb ? "
								   "33 c0 80 fa 0f 0f 95 c0 4c 8d 81 u4 48 c1 e0 u1 ba 0f 00 00 00 4c 03 c0 "
								   "4d 0f be 48 0f 49 2b d1 41 80 f9 ff 75 ? 41 8b 40 08 25 ff ff ff 0f eb ? "
								   "48 8b c2 48 83 f8 08 0f 82 ???? ~16 b9 06 00 00 00 41 80 f9 ff 75 ? "
								   "~32 48 3b c1 49 8d 50 02 48 0f 47 c1 ~32 41 b8 10 00 00 00 ~16 33 d2 e8 ????");
		constexpr Pattern packed_ids(
			"48 8b d9 48 81 c1 u4 e8 rel 84 c0 b9 u4 ba u4 0f 45 d1 b9 u4 44 0f b6 04 1a ba u4 "
			"41 c1 e0 08 84 c0 0f 45 d1 0f b6 0c 1a ba u4 44 0b c1 b9 u4 "
			"41 c1 e0 08 84 c0 0f 45 ca 0f b6 04 19 41 0b c0");
		constexpr Pattern empty_id("8b 41 08 0b 41 04 0b 01 0f 94 c0 c3");

		constexpr Pattern manager("48 8b d9 48 8b 0d rel 48 85 c9 74 ? 48 8b d3 e8 rel");
		constexpr Pattern response("4c 8b e9 ~128 4d 8b 8d u4 4d 85 c9 0f 84 ???? 4d 8b 85 u4 49 8b 85 u4 49 8b c8 "
								   "49 8b bd u4 48 ff c8 48 d1 e9 48 23 c8 49 8b c0 83 e0 01 48 8b 3c cf 48 8b 3c c7 "
								   "49 8d 41 ff 49 89 85 u4 48 85 c0 75 05 45 33 c0 eb 03 49 ff c0 "
								   "48 8b cb 4d 89 85 u4 e8 ???? 49 8d 8d u4 e8 ???? 4c 8d 67 u1");
		constexpr Pattern callback("49 8b 44 24 u1 4d 8d 44 24 u1 41 0f b6 54 24 u1 49 8d 4c 24 u1 ff 50 u1");

		constexpr Pattern stack("48 8d 96 u4 40 88 7c 24 20 45 0f b6 ce 4c 8d 05 rel 48 8b cb e8 rel");
		constexpr Pattern pending("4c 8b c6 48 8d 15 rel e8 rel");
		constexpr Pattern sync("48 8b ce e8 ???? 48 8b 06 48 8b ce ff 50 60 ~64 48 8d 15 rel");
		constexpr Pattern embedded("48 8b ce e8 rel");
		constexpr Pattern serializer("48 8b c2 45 33 c9 48 8b d1 45 33 c0 48 8b c8 e9 rel");

		struct Argument
		{
			Register owner;
			Offset field;
		};
		std::optional<Argument> argument(Section body, Rva at, Register destination)
		{
			constexpr std::array saved{ZYDIS_REGISTER_RBX, ZYDIS_REGISTER_RBP, ZYDIS_REGISTER_RSI, ZYDIS_REGISTER_RDI,
				ZYDIS_REGISTER_R12, ZYDIS_REGISTER_R13, ZYDIS_REGISTER_R14, ZYDIS_REGISTER_R15};
			for (unsigned length : {8, 7})
			{
				if (at < body.start + length) continue;
				auto code = body.window(at - length, length);
				if (!(code.bytes.starts_with("\x48\x8d") || code.bytes.starts_with("\x49\x8d"))) continue;
				std::optional<Argument> result;
				decode(code.start, code.bytes,
					[&](Instruction const& i, std::size_t)
					{
						auto offset = i.displacement(1);
						if (i.op.length == length && i.is(ZYDIS_MNEMONIC_LEA) && i.reg(0) == destination && offset &&
							*offset >= 24 && *offset < 0x100000 && std::ranges::contains(saved, i.base(1)))
							result = Argument{i.base(1), *offset};
						return false;
					});
				if (result) return result;
			}
			return {};
		}

		Result<Quantity> quantity(Image const& pe, Rva entry)
		{
			constexpr Pattern xor_test("4c 8d 53 0c ~16 41 8b 0a 49 8b d2 48 c1 fa u1 8b c2 c1 c1 u1 35 u4 3b c1");
			constexpr Pattern sub_test("4c 8d 5b 0c ~16 41 8b 03 49 8b d3 48 c1 fa u1 c1 c0 u1 2b c2 3d u4");
			constexpr Pattern xor_move("49 8b c8 41 8b 10 c1 c2 u1 48 c1 f9 u1 33 d1 48 8b c8 48 c1 f9 u1 "
									   "33 d1 49 8d 48 04 c1 ca u1 89 10 81 f2 u4 89 50 fc");
			constexpr Pattern sub_move("48 8b d0 45 8b 01 49 8b c9 48 c1 f9 u1 41 c1 c0 u1 48 c1 fa u1 "
									   "2b d1 44 03 c2 41 c1 c8 u1 44 89 00 41 8d 88 u4 89 48 fc");
			constexpr Pattern neg_move("48 8b d0 45 8b 01 49 8b c9 41 c1 c0 u1 48 c1 f9 u1 48 c1 fa u1 "
									   "2b d1 49 8d 49 04 44 03 c2 41 c1 c8 u1 44 89 00 41 f7 d8 44 89 40 fc");
			constexpr Pattern getter("8b 01 c1 c0 u1 48 c1 f9 u1 2b c1 35 u4 c3");

			auto first = pe.containing(entry);
			if (!first || first->start != entry) return fail(Errc::decode, "invalid stack helper");
			auto body = pe.text().window(entry, 0x300);
			auto a = optional(body, xor_test), b = optional(body, sub_test);
			if (!a || !b || (a->has_value() && b->has_value()))
				return fail(Errc::decode, "ambiguous inventory quantity test");
			if (!*a && !*b) return fail(Errc::decode, "missing inventory quantity test");
			auto const& test = *a ? **a : **b;
			auto shift = test[0], rotation = test[1];
			if (shift == 0 || shift >= 64 || rotation == 0 || rotation >= 32)
				return fail(Errc::decode, "invalid stack quantity fields");
			auto x = optional(body, xor_move), s = optional(body, sub_move), n = optional(body, neg_move);
			if (!x || !s || !n || unsigned(bool(*x)) + unsigned(bool(*s)) + unsigned(bool(*n)) != 1 ||
				bool(*a) != bool(*x))
				return fail(Errc::decode, "missing or conflicting quantity relocation");
			auto const& move = *x ? **x : *s ? **s : **n;
			if (move[0] != (*s ? shift : rotation) || move[1] != (*s ? rotation : shift) || move[2] != shift ||
				move[3] != rotation)
				return fail(Errc::decode, "quantity relocation and test disagree");
			if (*b)
			{
				bool confirmed = false;
				getter.each(pe.text(),
					[&](Site site)
					{
						confirmed = site[0] == rotation && site[1] == shift && site[2] == test[2];
						return !confirmed;
					});
				if (!confirmed) return fail(Errc::decode, "missing matching quantity accessor");
			}
			auto mode = *a ? QuantityMode::xor_address : *s ? QuantityMode::subtract_address : QuantityMode::negated;
			return Quantity{mode, test[2], move[4], rotation, shift};
		}
	} // namespace

	Result<Account> account(Index const& index)
	{
		if (!index.registry) return std::unexpected(index.registry.error());
		auto const& pe = index.pe;
		auto const& code = pe.text();
		auto field = [](Offset v)
		{
			return v >= 24 && v < 65536 && !(v % 8);
		};
		auto selector = unique(code, profiles, "missing profile selector");
		if (!selector) return std::unexpected(selector.error());
		auto& p = *selector;
		if (!field(p[0]) || p[1] != p[0] + 8 || p[2] >= 512 || p[2] % 8 || p[3] != p[1] || p[4] != p[0])
			return fail(Errc::decode, "inconsistent profile vector");
		auto text = optional(code, text_ids), packed = optional(code, packed_ids);
		if (!text || !packed || bool(*text) == bool(*packed))
			return fail(Errc::decode, "missing or ambiguous account getter");
		auto& site = *text ? **text : **packed;
		auto owner = pe.containing(p.start), getter = pe.containing(site.start);
		if (!owner || !getter) return fail(Errc::decode, "missing profile method bounds");
		Offset preferred, alternate;
		if (*text)
		{
			if (!field(site[2]) || site[3] < 4 || site[3] > 8) return fail(Errc::decode, "invalid identifier offsets");
			alternate = site[2];
			preferred = alternate + (1u << site[3]);
			if (site[0] != preferred + 15 || site[1] != preferred + 8 || !field(preferred))
				return fail(Errc::decode, "inconsistent identifier fields");
		}
		else
		{
			preferred = site[0];
			alternate = site[2] - 1;
			if (!empty_id.at(code, site[1]) || !separate({{preferred, 12}, {alternate, 12}}, 24, 65536, 8) ||
				site[3] != preferred + 1 || site[4] != alternate + 2 || site[5] != preferred + 2 ||
				site[6] != alternate + 3 || site[7] != preferred + 3)
				return fail(Errc::decode, "inconsistent packed identifier fields");
		}
		return Account{*index.registry, owner->start, getter->start, code.start, pe.code_end, p[0], p[2], bool(*packed),
			preferred, alternate};
	}

	Result<Http> http(Image const& pe)
	{
		auto address = match(pe.text(), manager, "missing HTTP manager");
		if (!address) return std::unexpected(address.error());
		auto handler = pe.routine((*address)[1]);
		if (!pe.data((*address)[0], 8, true) || (*address)[0] % 8 || handler.start != (*address)[1])
			return fail(Errc::decode, "invalid HTTP manager or handler");
		auto queue = match(handler, response, "missing HTTP queue");
		auto call = match(handler, callback, "missing HTTP callback");
		if (!queue) return std::unexpected(queue.error());
		if (!call) return std::unexpected(call.error());
		auto& q = *queue;
		auto& c = *call;
		Offset table = q[3];
		if (table < 32 || table >= 4096 || table % 8 || q[0] != table + 24 || q[1] != table + 16 || q[2] != table + 8 ||
			q[4] != q[0] || q[5] != q[1] || q[6] >= table || q[6] % 8)
			return fail(Errc::decode, "inconsistent HTTP queue");
		for (Offset item : {q[7], c[0], c[1], c[3], c[4]})
			if (!item || item >= 128 || item % 8) return fail(Errc::decode, "invalid HTTP field");
		if (c[0] != c[3] || c[1] + 16 > c[0] || c[2] >= c[1]) return fail(Errc::decode, "invalid HTTP body layout");
		return Http{(*address)[0], table, q[7], c[1]};
	}

	Result<Inventory> inventory(Index const& index)
	{
		if (!index.registry) return std::unexpected(index.registry.error());
		auto descriptor = index.descriptors.get(profile);
		if (!descriptor) return std::unexpected(descriptor.error());
		auto resources = index.resources(*descriptor);
		if (!resources) return std::unexpected(resources.error());
		auto& pe = index.pe;
		auto& code = pe.text();
		auto stacks = [&](Bytes name)
		{
			return match(code, stack, "missing named inventory stack", [&](Site s) { return named(pe, s[1], name); });
		};
		auto misc = stacks("MiscItems"), recipes = stacks("Recipes");
		if (!misc || !recipes || (*misc)[2] != (*recipes)[2])
			return fail(Errc::decode, "inventory stack helpers disagree");
		auto a = pe.containing(misc->start), b = pe.containing(recipes->start);
		if (!a || !b) return fail(Errc::decode, "missing stack method bounds");
		auto owner = pe.owner(*a);
		if (!owner || owner != pe.owner(*b)) return fail(Errc::decode, "inventory stacks have different owners");

		auto jobs =
			match(code, pending, "missing pending recipes", [&](Site s) { return named(pe, s[0], "PendingRecipes"); });
		if (!jobs) return std::unexpected(jobs.error());
		auto body = pe.routine(jobs->start, 1u << 20);
		auto refresh = match(body, sync, "missing inventory sync",
			[&](Site s) { return named(pe, s[0], "Processing *FULL* Inventory JSON\n"); });
		if (!refresh) return std::unexpected(refresh.error());
		auto source = argument(body, jobs->start, ZYDIS_REGISTER_RCX);
		auto sync_field = argument(body, refresh->start, ZYDIS_REGISTER_RDX);
		if (!source || !sync_field || source->owner != sync_field->owner)
			return fail(Errc::decode, "different profile objects own inventory fields");

		// A stack temporary can use this same serializer. Require the field
		// of the very object that owns pending recipes and synchronization.
		Agreement<Offset> inventory;
		embedded.each(body,
			[&](Site s)
			{
				auto helper = serializer.at(code, s[0]);
				if (!helper || (*helper)[0] != *owner) return true;
				auto member = argument(body, s.start, ZYDIS_REGISTER_RDX);
				return !member || member->owner != source->owner || inventory.add(member->field);
			});
		auto base = inventory.require("missing embedded inventory");
		if (!base) return std::unexpected(base.error());
		if ((*misc)[0] >= 0x100000 || (*recipes)[0] >= 0x100000) return fail(Errc::decode, "invalid inventory field");
		auto items = *base + (*misc)[0], known = *base + (*recipes)[0];
		if (!separate({{sync_field->field, 12}, {items, 16}, {known, 16}, {source->field, 16}}, 24, 0x100000, 4))
			return fail(Errc::decode, "overlapping profile fields");
		auto counts = quantity(pe, (*misc)[2]);
		if (!counts) return std::unexpected(counts.error());
		return Inventory{
			*index.registry, *resources, descriptor->address, sync_field->field, items, known, source->field, *counts};
	}
} // namespace retinue::warframe::layout::detail
