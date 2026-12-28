module;

#include <Zydis/Zydis.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

module retinue.warframe.layout;
import retinue.image.evidence;

namespace retinue::warframe::layout::detail
{
	namespace
	{
		constexpr Pattern profiles("48 8b 99 u4 48 8b f2 8b 81 u4 48 8b f9 48 03 c3 48 3b d8 jz");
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

		constexpr Pattern stack("48 8d 96 u4 40 88 7c 24 20 45 0f b6 ce 4c 8d 05 rel 48 8b cb e8 rel");
		constexpr Pattern pending("4c 8b c6 48 8d 15 rel e8 rel");
		constexpr Pattern sync("48 8b ce e8 ???? 48 8b 06 48 8b ce ff 50 60 ~64 48 8d 15 rel");
		constexpr Pattern embedded("48 8b ce e8 rel");
		constexpr Pattern serializer("48 8b c2 45 33 c9 48 8b d1 45 33 c0 48 8b c8 e9 rel");

		std::optional<MemberAddress> argument(MemberArguments const& args, Register destination)
		{
			auto member = args.get(destination);
			if (!member || member->field < 24 || member->field >= 0x100000) return {};
			return member;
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
		UniqueSite selectors;
		profiles.each(code,
			[&](Site p)
			{
				if (!field(p[0]) || p[1] != p[0] + 8) return true;
				std::array<Instruction, 13> loop;
				if (!sequence(pe.routine(p.start), p.end, loop)) return true;
				constexpr auto cursor = ZYDIS_REGISTER_RBX, self = ZYDIS_REGISTER_RCX, value = ZYDIS_REGISTER_RAX;
				constexpr auto owner = ZYDIS_REGISTER_RDI;
				auto slot = loop[5].displacement(0);
				if (!loop[0].load(cursor, 0, 64) || loop[0].reg(0) != value || !loop[1].load(value, 0, 64) ||
					loop[1].reg(0) != self || !loop[2].is(ZYDIS_MNEMONIC_TEST) || loop[2].reg(0) != self ||
					loop[2].reg(1) != self || loop[3].branch(ZYDIS_MNEMONIC_JZ) != loop[8].address ||
					!loop[4].load(self, 0, 64) || loop[4].reg(0) != value || !slot || *slot >= 512 || *slot % 8 ||
					!loop[5].is(ZYDIS_MNEMONIC_CALL) || !loop[5].field(0, value, *slot, 64) ||
					!loop[6].is(ZYDIS_MNEMONIC_CMP) || loop[6].reg(0) != value ||
					loop[6].reg(1) != ZYDIS_REGISTER_RSI || !loop[7].branch(ZYDIS_MNEMONIC_JZ) ||
					!loop[8].load(owner, p[1], 32) || loop[8].reg(0) != ZYDIS_REGISTER_EAX ||
					!loop[9].is(ZYDIS_MNEMONIC_ADD) || loop[9].reg(0) != cursor || !loop[9].immediate(1, 8) ||
					!loop[10].is(ZYDIS_MNEMONIC_ADD) || !loop[10].field(1, owner, p[0], 64) ||
					loop[10].reg(0) != value || !loop[11].is(ZYDIS_MNEMONIC_CMP) || loop[11].reg(0) != cursor ||
					loop[11].reg(1) != value || loop[12].branch(ZYDIS_MNEMONIC_JNZ) != loop[0].address)
					return true;
				p.operands[2] = *slot;
				return selectors.add(p);
			});
		auto selector = selectors.require("missing profile selector");
		if (!selector) return std::unexpected(selector.error());
		auto& p = *selector;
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
		MemberArguments args;
		std::optional<MemberAddress> source, sync_field;
		std::vector<MemberAddress> candidates;
		auto valid = decode(body.start, body.bytes,
			[&](Instruction const& ins, std::size_t)
			{
				if (ins.address == jobs->start) source = argument(args, ZYDIS_REGISTER_RCX);
				if (ins.address == refresh->start) sync_field = argument(args, ZYDIS_REGISTER_RDX);
				if (ins.is(ZYDIS_MNEMONIC_MOV) && ins.reg(0) == ZYDIS_REGISTER_RCX)
				{
					auto member = argument(args, ZYDIS_REGISTER_RDX);
					auto call = embedded.at(body, ins.address);
					if (member && call)
					{
						auto helper = serializer.at(code, (*call)[0]);
						if (helper && (*helper)[0] == *owner) candidates.push_back(*member);
					}
				}
				args.observe(ins);
			});
		if (!valid || !source || !sync_field || source->object != sync_field->object)
			return fail(Errc::decode, "different profile objects own inventory fields");

		// A stack temporary can use this same serializer. Require the field
		// of the very object that owns pending recipes and synchronization.
		Agreement<Offset> inventory;
		for (auto const& member : candidates)
			if (member.object == source->object) inventory.add(member.field);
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
