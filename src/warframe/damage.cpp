module;

#include <Zydis/Zydis.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

module retinue.warframe.layout;
import retinue.image.evidence;

namespace retinue::warframe::layout
{
	namespace
	{
		using namespace image;

		// The decoded fields belong to hud_damage_v1. Require matching producers
		// and consumers before using that schema, even if the constructors match.
		constexpr Pattern hud_table(
			"48 8b d9 e8 ???? 33 ff 48 8d 35 ???? 48 8d 05 rel 48 89 03 48 89 73 28 ff 05 ???? 48 89 73 30");
		constexpr Pattern status_table(
			"4c 8b f1 e8 ???? 45 33 ed 49 8d 9e e8 02 00 00 48 8d 05 rel b9 10 00 00 00 49 89 06");
		constexpr Pattern pool("49 8d 8e 30 0c 00 00 ba 37 00 00 00 ~80 e8 ???? 49 8b 9e 30 0c 00 00 "
							   "41 8b be 38 0c 00 00 48 03 fb 48 3b df");
		constexpr Pattern allocate("ba 01 00 00 00 b9 90 01 00 00 e8 ???? 48 8b f0 48 8d 48 60 "
								   "44 88 28 4c 89 68 04 4c 89 68 0c 4c 89 68 14 4c 89 68 1c 4c 89 68 24 "
								   "44 88 68 30 c6 40 3f 0f 44 89 68 40 c7 40 44 00 00 80 3f "
								   "66 c7 40 48 01 00 44 88 68 4a 44 89 68 4c 44 88 68 50 e8 ????");
		constexpr Pattern finish("4c 89 a6 60 01 00 00 ff 05 ???? c7 86 68 01 00 00 ff ff ff ff "
								 "66 44 89 ae 6c 01 00 00 c6 86 6e 01 00 00 01 44 88 ae 70 01 00 00 "
								 "66 c7 86 7f 01 00 00 0f 00 c6 86 8f 01 00 00 0f e8 ???? "
								 "48 89 30 c7 40 0c 01 00 00 00 c7 40 08 01 00 00 00 48 8b 0b 48 89 03 "
								 "~48 48 83 c3 08 48 3b df 0f 85 rel");
		constexpr Pattern mode("48 8b 05 rel 48 8d 55 bf 48 8b 49 28 48 ff c8 49 89 7b 18 "
							   "48 a9 fd ff ff ff 4d 89 63 20 4d 89 6b e8 41 0f 94 c5 "
							   "48 8b 09 4d 89 73 e0 4d 89 7b d8 49 89 73 10 e8 rel");
		constexpr Pattern copy(
			"49 8b 06 48 89 83 a8 03 00 00 41 8b 46 08 89 83 b0 03 00 00 41 8b 46 0c 89 83 b4 03 00 00");
		constexpr Pattern label(
			"48 8b 8b a8 03 00 00 4c 8d 05 rel 44 8b f8 "
			"48 8b 14 f9 48 8b 0a 48 8d 55 bf 89 81 68 01 00 00 48 8d 4d ff e8 ???? "
			"48 8b 8b a8 03 00 00 48 8b f0 48 b8 00 00 00 10 00 00 00 ff "
			"48 8b 14 f9 4c 8b 32 49 39 86 78 01 00 00 72 ? "
			"49 8b 8e 70 01 00 00 e8 ???? 48 b8 00 00 00 10 00 00 00 ff 0f 10 06 41 0f 11 86 70 01 00 00");
		constexpr Pattern counter("41 0f b7 85 d8 02 00 00 66 89 86 6c 01 00 00 b8 d3 4d 62 10 "
								  "41 0f b7 8d d8 02 00 00 ff c1 f7 e1 c1 ea 06 69 c2 e8 03 00 00 "
								  "2b c8 66 41 89 8d d8 02 00 00");
		constexpr Pattern flag_zero("6e 01 00 00 00");
		constexpr Pattern update("80 7d 63 00 74 ? 48 8b 85 60 01 00 00 48 8b 10 48 85 d2");

		// The cursor's reaching definition must be the pool, not merely some
		// load in a routine that also happens to reference the pool.
		Register pool_owner(Instructions prefix, Register cursor)
		{
			for (auto i = prefix.size(); i-- > 0;)
			{
				auto const& load = prefix[i];
				if (load.is(ZYDIS_MNEMONIC_RET) || load.is(ZYDIS_MNEMONIC_JMP)) return none;
				if (!load.writes(cursor)) continue;
				auto owner = load.base(1);
				if (owner == cursor || !preserved(owner) || !load.load(owner, 0x3a8, 64)) return none;
				bool length{};
				for (auto const& ins : prefix.subspan(i + 1))
				{
					if (ins.writes(owner)) return none;
					if (ins.load(owner, 0x3b0, 32)) length = true;
				}
				return length ? owner : none;
			}
			return none;
		}

		bool display_fields(Instructions code, std::size_t first, std::size_t end, Register record, Register owner)
		{
			bool text{}, color{}, tier{};
			auto valid = visit_region(code, first, end,
				[&](std::size_t at)
				{
					auto const& ins = code[at];
					if (ins.writes(record) || ins.writes(owner)) return false;
					if (ins.load(record, 0x40, 32)) color = true;
					if (at + 1 < end && ins.load(record, 0x4c, 32) && code[at + 1].is(ZYDIS_MNEMONIC_LEA) &&
						code[at + 1].field(1, record, 0x60, 64))
						tier = true;
					if (at + 4 < end && ins.is(ZYDIS_MNEMONIC_CMP) && ins.field(0, record, 0x3f, 8) &&
						(ins.immediate(1, UINT64_MAX) || ins.immediate(1, 0xff)) &&
						code[at + 1].is(ZYDIS_MNEMONIC_LEA) && code[at + 1].field(1, record, 0x30, 64) &&
						code[at + 2].load(owner, 0x30, 64) && code[at + 3].load(code[at + 2].reg(0), 0, 64) &&
						code[at + 4].load(code[at + 3].reg(0), 0, 64))
						text = true;
					return true;
				});
			return valid && text && color && tier;
		}

		bool consumes_record(Instructions code, std::size_t at)
		{
			auto const& flag = code[at];
			auto record = flag.base(0);
			if (at < 2 || at + 2 >= code.size() || !flag.is(ZYDIS_MNEMONIC_CMP) || !preserved(record) ||
				!flag.field(0, record, 0x16e, 8) || !flag.immediate(1, 0))
				return false;
			auto skip = code[at + 1].branch(ZYDIS_MNEMONIC_JNZ);
			auto const& age = code[at + 2];
			if (!skip || !age.is(ZYDIS_MNEMONIC_COMISS) || !age.field(1, record, 0x1c, 32)) return false;
			auto end = instruction_at(code, *skip);
			if (!end || *end <= at + 2) return false;

			// Some builds also guard a null record. Both guards skip this same slot.
			auto chain = at - 2;
			if (code[chain].is(ZYDIS_MNEMONIC_TEST))
			{
				if (chain < 2 || code[chain].reg(0) != record || code[chain].reg(1) != record ||
					code[chain + 1].branch(ZYDIS_MNEMONIC_JZ) != skip)
					return false;
				chain -= 2;
			}
			auto cursor = code[chain].base(1);
			auto scratch = code[chain].reg(0);
			if (!preserved(cursor) || cursor == record || cursor == scratch || !code[chain].load(cursor, 0, 64) ||
				!code[chain + 1].load(scratch, 0, 64) || code[chain + 1].reg(0) != record)
				return false;
			auto owner = pool_owner(code.first(chain), cursor);
			return owner != none && owner != record && owner != scratch &&
			       display_fields(code, at + 2, *end, record, owner);
		}

		Result<Section> routine(Image const& pe, Pattern const& anchor, Bytes absent)
		{
			auto site = unique(pe.text(), anchor, absent);
			if (!site) return std::unexpected(site.error());
			auto code = function_body(pe, site->start);
			if (!code.contains(site->start, site->end - site->start))
				return fail(Errc::decode, "invalid HUD function boundaries");
			return code;
		}

		Result<Section> constructor(Image const& pe, detail::Descriptors const& index, detail::Type type)
		{
			auto entry = index.constructors[type].require("missing HUD constructor");
			if (!entry || !index.get(type)) return fail(Errc::decode, "missing or conflicting HUD registration");
			auto code = pe.fragments(*entry);
			if (!code.size) return fail(Errc::decode, "invalid HUD constructor");
			return code;
		}
	} // namespace

	Result<Damage> damage(image::Image const& pe)
	{
		return detail::damage(pe, detail::registrations(pe));
	}

	Result<Damage> detail::damage(image::Image const& pe, Descriptors const& classes)
	{
		auto hud = constructor(pe, classes, detail::hud);
		if (!hud) return std::unexpected(hud.error());
		auto native = constructor(pe, classes, detail::hud_status);
		if (!native) return std::unexpected(native.error());
		auto flash = detail::flash_class(pe, classes);
		if (!flash) return std::unexpected(flash.error());
		auto h = unique(*hud, hud_table, "missing HUD class");
		auto n = unique(*native, status_table, "missing native HUD class");
		if (!h || !n || (*h)[0] == (*n)[0] || (*h)[0] == *flash || (*n)[0] == *flash ||
			!detail::class_table(pe, (*h)[0], 4) || !detail::class_table(pe, (*n)[0], 4) ||
			!detail::class_table(pe, *flash, 4))
			return fail(Errc::decode, "invalid HUD class tables");

		if (!unique(*native, Pattern("66 45 89 ae d8 02 00 00"), "counter") ||
			!unique(*native, Pattern("4d 89 ae 30 0c 00 00 4d 89 ae 38 0c 00 00"), "pool") ||
			!unique(*native, pool, "size"))
			return fail(Errc::decode, "unsupported HUD pool initialization");
		auto allocation = unique(*native, allocate, "missing damage slot allocation");
		auto loop = allocation ? finish.at(*native, allocation->end) : std::nullopt;
		if (!loop || (*loop)[0] != allocation->start) return fail(Errc::decode, "unsupported HUD damage record schema");

		UniqueSite hit;
		Pattern("48 8d 15 rel")
			.each(pe.text(), [&](Site s) { return !detail::named(pe, s[0], "TargetHit") || hit.add(s); });
		auto at = hit.require("missing TargetHit initializer");
		if (!at) return std::unexpected(at.error());
		auto init = function_body(pe, at->start);
		auto source = unique(init, mode, "missing damage display mode");
		if (!source) return std::unexpected(source.error());
		auto suffix = unique(init, label, "missing slot label");
		if (!suffix || !detail::named(pe, (*suffix)[0], ".Label") || !unique(init, copy, "pool") ||
			!unique(function_body(pe, (*source)[1]), Pattern("4c 8b 81 30 0c 00 00 4c 8d 4c 24 40 8b 89 38 0c 00 00"),
				"getter"))
			return fail(Errc::decode, "unsupported HUD pool copy or slot labels");

		auto writer = routine(pe, counter, "missing damage counter writer");
		if (!writer) return std::unexpected(writer.error());
		auto consumer = unique_proof<Rva>(
			pe, flag_zero, "missing damage consumer", [](Site) { return true; },
			[](Instructions code, std::size_t at) -> std::optional<Rva>
			{
				if (!consumes_record(code, at)) return {};
				return code.front().address;
			});
		if (!consumer) return std::unexpected(consumer.error());
		auto updater = routine(pe, update, "missing damage anchor updater");
		if (!updater) return std::unexpected(updater.error());
		if (!unique(*updater, Pattern("49 8b 9e 30 0c 00 00 41 8b be 38 0c 00 00"), "pool"))
			return fail(Errc::decode, "unsupported damage display consumer");
		auto w = unique(*writer, Pattern("48 8b 05 rel 4c 8b fa 48 ff c8 4c 8b e9 48 a9 fd ff ff ff"), "writer mode");
		auto u = unique(*updater,
			Pattern("48 8b 05 rel 48 89 b4 24 50 01 00 00 40 32 f6 48 ff c8 4c 89 bc 24 "
					"40 01 00 00 0f 29 b4 24 30 01 00 00 48 a9 fd ff ff ff"),
			"updater mode");
		if (!w || !u || (*w)[0] != (*source)[0] || (*u)[0] != (*source)[0] || !pe.data((*source)[0], 8, true))
			return fail(Errc::decode, "damage display mode references disagree");
		return Damage{(*h)[0], (*n)[0], *flash, (*source)[0], hud->start, native->start, init.start, (*source)[1],
			writer->start, *consumer, updater->start};
	}
} // namespace retinue::warframe::layout
