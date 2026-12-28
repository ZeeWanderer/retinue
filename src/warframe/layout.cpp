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

namespace retinue::warframe::layout
{
	namespace detail
	{
		namespace
		{
			constexpr Pattern registration("48 8d 15 rel 48 8d ~12 48 8d 15 rel 48 8d");
			constexpr Pattern initialize("44 8b c3 8b 10 48 8d 0d rel c6 44 24 20 00 e8 rel");
			constexpr Pattern factory("c7 44 24 38 u4 48 8d 0d rel c7 44 24 30 ???? 4c 8d 0d ???? 48 89 4c 24 28");
			std::optional<Rva> registration_end(Section code, Site site)
			{
				std::array<Instruction, 7> ops;
				if (!sequence(code, site.start, ops)) return {};
				auto slot = ops[1].displacement(1);
				auto stack = [&](Instruction const& i, Rva offset)
				{
					return i.is(ZYDIS_MNEMONIC_LEA) && i.reg(0) == ZYDIS_REGISTER_RCX &&
					       i.field(1, ZYDIS_REGISTER_RSP, offset, 64);
				};
				if (!slot || *slot < 32 || *slot >= 4096 || *slot % 8 || !stack(ops[1], *slot) || !ops[2].call() ||
					ops[3].reference() != site[1] || !stack(ops[4], *slot + 8) ||
					!ops[5].load(ZYDIS_REGISTER_RAX, 0, 32) || ops[5].reg(0) != ZYDIS_REGISTER_EBX || !ops[6].call())
					return {};
				return ops[6].address + ops[6].op.length;
			}
		} // namespace

		Descriptors registrations(Image const& pe)
		{
			struct Label
			{
				Bytes name, parent;
			};
			constexpr Bytes game = "/Lotus/Types/Game/";
			constexpr std::array<Label, type_count> labels{{{"LotusProfileData", game}, {"StoreManifest", game},
				{"VariantManifest", "/Lotus/Types/Game/Store/"}, {"LotusWeapon", game}, {"StoreItem", game},
				{"FlashInstanceImpl", "/EE/Types/UISys/"}, {"LotusHudRedux", game}, {"LotusHudStatus", game}}};
			Descriptors result;
			auto& code = pe.text();
			registration.each(code,
				[&](Site site)
				{
					for (unsigned i = 0; i < labels.size(); ++i)
					{
						if (!named(pe, site[0], labels[i].name) || !named(pe, site[1], labels[i].parent)) continue;
						auto end = registration_end(code, site);
						if (!end) return true;
						initialize.each(code.window(*end, 40 + 21),
							[&](Site init)
							{
								if (!pe.data(init[0], 0x30, true) || !code.contains(init[1])) return true;
								if (i == flash || i == hud || i == hud_status)
								{
									auto f = factory.at(code, *end);
									if (!f || f->end != init.start || (i == flash && (*f)[0] != 16)) return true;
									std::array<Instruction, 1> thunk;
									if (!sequence(code, (*f)[1], thunk)) return true;
									auto entry = thunk[0].branch(ZYDIS_MNEMONIC_JMP);
									if (!entry || !code.contains(*entry)) return true;
									result.constructors[i].add(*entry);
								}
								return result.entries[i].add({init[0], init[1]});
							});
						break;
					}
					return true;
				});
			return result;
		}

		namespace
		{
			// The registry is a byte-counted array of 16-byte entries. The
			// search computes both its end pointer and its count from one header.
			Result<Offset> registry_vector(Section method)
			{
				Agreement<Offset> offsets;
				auto valid = decode(method.start, method.bytes,
					[&](Instruction const& ins, std::size_t)
					{
						if (!ins.is(ZYDIS_MNEMONIC_LEA) || !preserved(ins.base(1)) || !preserved(ins.reg(0)))
							return true;
						auto offset = ins.displacement(1);
						if (!offset || *offset < 24 || *offset >= 65536 || *offset % 8) return true;
						std::array<Instruction, 7> ops;
						if (!sequence(method, ins.address + ins.op.length, ops)) return true;
						auto header = ins.reg(0), data = ops[0].reg(0), count = enclosing(ops[1].reg(0));
						auto cursor = ops[2].reg(0), end = ops[3].reg(0);
						if (!ops[0].load(header, 0, 64) || !ops[1].load(header, 8, 32) || data == header ||
							count == data || !ops[2].is(ZYDIS_MNEMONIC_MOV) || ops[2].reg(1) != data ||
							!preserved(cursor) || !ops[3].is(ZYDIS_MNEMONIC_LEA) ||
							ops[3].args[1].type != ZYDIS_OPERAND_TYPE_MEMORY || end == none || end == count ||
							end == cursor || !ops[4].is(ZYDIS_MNEMONIC_SHR) || ops[4].reg(0) != count ||
							!ops[4].immediate(1, 4) || !ops[5].is(ZYDIS_MNEMONIC_TEST) || ops[5].reg(0) != count ||
							ops[5].reg(1) != count)
							return true;
						auto const& sum = ops[3].args[1].mem;
						if (sum.disp.value || sum.scale != 1 ||
							!((sum.base == data && sum.index == count) || (sum.base == count && sum.index == data)))
							return true;
						auto empty = ops[6].branch(ZYDIS_MNEMONIC_JZ);
						std::array<Instruction, 3> after;
						if (!empty || *empty <= ops[6].address || !sequence(method, *empty, after) ||
							!after[0].is(ZYDIS_MNEMONIC_CMP) || after[0].reg(0) != cursor || after[0].reg(1) != end ||
							!after[1].branch(ZYDIS_MNEMONIC_JZ) || !after[2].is(ZYDIS_MNEMONIC_CMP) ||
							!after[2].field(1, cursor, 0, 32))
							return true;
						return offsets.add(*offset);
					});
				if (!valid) return fail(Errc::decode, "invalid registry lookup method");
				return offsets.require("missing registry vector");
			}

			Result<Registry> registry(Image const& pe)
			{
				constexpr Pattern setting("48 8d 15 rel 48 8b c8 e8 ???? e8 rel ~12 41 b8 u4 48 8b c8 e8 rel");
				constexpr Pattern getter("48 8d 05 rel 48 83 c4 28 c3");
				auto site = match(pe.text(), setting, "missing game registry",
					[&](Site s) { return named(pe, s[0], "Setting gGameRules\n"); });
				if (!site) return std::unexpected(site.error());
				auto address = match(pe.text().window((*site)[1], 108), getter, "missing registry address");
				if (!address) return std::unexpected(address.error());
				auto field = registry_vector(pe.fragments((*site)[3]));
				if (!field) return std::unexpected(field.error());
				if (!pe.data((*address)[0], *field + 16, true)) return fail(Errc::decode, "invalid registry vector");
				return Registry{(*address)[0], *field, (*site)[2]};
			}

			Result<Header> header(Image const& pe)
			{
				constexpr Pattern type(
					"33 d2 48 8d 05 ???? 48 89 01 48 8d 05 rel 48 89 41 u1 48 8b c1 48 89 51 u1 ff 05 rel "
					"c7 41 ? ff ff ff ff 89 51 ? 80 61 ? e0 88 51 ? c7 41 ? 01 00 00 00 c3");
				constexpr Pattern name("48 8b 41 u1 48 85 c0 jz 8b 00 89 02");
				constexpr Pattern blocks("44 8b 01 48 8b da 48 8b 05 rel 41 0f b7 c8 48 03 c9 49 c1 e8 10 "
										 "48 8b 0c c8 49 03 c8 48 89 0a");
				auto h = match(pe.text(), type, "missing resource header");
				Agreement<std::array<Offset, 2>> parts;
				name.each(pe.text(),
					[&](Site site)
					{
						std::array<Instruction, 14> ops;
						if (!sequence(pe.text(), site.start, ops) || ops[2].branch(ZYDIS_MNEMONIC_JZ) != ops[9].address)
							return true;
						auto leaf = ops[5].displacement(1);
						if (!leaf) return true;
						for (unsigned i : {4u, 9u})
						{
							auto store = [](Instruction const& op, unsigned field)
							{
								return op.is(ZYDIS_MNEMONIC_MOV) && op.field(0, ZYDIS_REGISTER_RDX, field, 32) &&
								       op.reg(1) == ZYDIS_REGISTER_EAX;
							};
							if (!store(ops[i], 0) || !ops[i + 1].load(ZYDIS_REGISTER_RCX, *leaf, 32) ||
								ops[i + 1].reg(0) != ZYDIS_REGISTER_EAX || !store(ops[i + 2], 4) ||
								!ops[i + 3].is(ZYDIS_MNEMONIC_MOV) || ops[i + 3].reg(0) != ZYDIS_REGISTER_RAX ||
								ops[i + 3].reg(1) != ZYDIS_REGISTER_RDX || !ops[i + 4].is(ZYDIS_MNEMONIC_RET))
								return true;
						}
						return parts.add({site[0], *leaf});
					});
				auto n = parts.require("missing resource name");
				auto b = match(pe.text(), blocks, "missing resource string blocks");
				if (!h) return std::unexpected(h.error());
				if (!n) return std::unexpected(n.error());
				if (!b) return std::unexpected(b.error());
				if (!pe.data((*h)[0], 16, true) || (*h)[3] != (*h)[0] + 8 || !pe.data((*b)[0], 8, true) ||
					!separate({{(*h)[1], 8}, {(*h)[2], 8}}, 8, 128))
					return fail(Errc::decode, "resource accessors disagree");
				return Header{(*h)[2], (*h)[1], (*n)[0], (*n)[1], (*b)[0]};
			}
		} // namespace

		Result<Resources> Index::resources(Descriptor d) const
		{
			if (!header) return std::unexpected(header.error());
			constexpr Pattern fields(
				"33 d2 89 47 u1 48 8d 05 ???? 89 57 ? 48 89 57 u1 89 57 ? 48 89 77 u1 48 8b 74 24 ?");
			auto v = match(pe.routine(d.constructor), fields, "missing resource descriptor fields");
			if (!v) return std::unexpected(v.error());
			auto [leaf, prefix, parent] = std::array{(*v)[0], (*v)[1], (*v)[2]};
			if (header->prefix != prefix || header->leaf != leaf ||
				!separate({{leaf, 4}, {prefix, 8}, {parent, 8}}, 8, 128) ||
				!pe.data(d.address, std::max({parent + 8, prefix + 8, leaf + 4}), true))
				return fail(Errc::decode, "inconsistent resource constructor");
			return Resources{header->blocks, header->type, header->holder, parent, prefix, leaf};
		}
	} // namespace detail

	Result<Weapon> weapon(image::Image const& pe)
	{
		return detail::attachments({pe, Registry{}, detail::registrations(pe), detail::header(pe)});
	}

	namespace
	{
		detail::Index index_for(image::Image const& pe)
		{
			return {pe, detail::registry(pe), detail::registrations(pe), detail::header(pe)};
		}

		Bindings collector_bindings(detail::Index const& index)
		{
			auto movie = detail::display(index);
			return {detail::account(index), detail::http(index.pe), detail::inventory(index), detail::equipment(index),
				movie.transform([](auto& m) { return m.tables; }),
				movie.and_then([&](auto& m) { return detail::geometry(index.pe, m); })};
		}
	} // namespace

	Bindings discover(image::Image const& pe)
	{
		return collector_bindings(index_for(pe));
	}

	image::Checks compatibility(Result<image::Image> const& file)
	{
		image::Checks out;
		if (!file)
		{
			out.record("image", "Executable", {}, image::evidence(file), "");
			return out;
		}
		auto index = index_for(*file);
		auto b = collector_bindings(index);
		out.record("account", "Account", {}, image::evidence(b.account), "profile and identity");
		out.record("http", "HTTP inventory", {}, image::evidence(b.http), "response layout");
		out.record("inventory", "Native inventory", {}, image::evidence(b.inventory), "stacks, quantities and recipes");
		out.record("metadata", "Equipment pools", {}, image::evidence(b.equipment), "catalog bindings");
		out.record("weapon", "Weapon upgrade slots", {}, image::evidence(detail::attachments(index)),
			"weapon registration and accessor slots");
		out.record("combat", "Combat display", {}, image::evidence(detail::damage(*file, index.descriptors)),
			"HUD damage record layout");
		Status agreement;
		if (b.inventory && b.equipment && b.inventory->resources != b.equipment->resources)
			agreement = fail(Errc::decode, "inventory and equipment resource fields disagree");
		out.record("resources_layout", "Resource fields", {"inventory", "metadata"}, agreement,
			"inventory and equipment resource layout agrees");
		out.record("display", "UI display", {}, image::evidence(b.display), "movie registry and display types");
		Status names;
		if (b.display && !b.display->name) names = fail(Errc::decode, "missing instance name accessor");
		out.record("names", "UI control names", {"display"}, names, "instance name field");
		out.record("geometry", "Tooltip geometry", {"names"}, image::evidence(b.geometry), "bounds and transforms");
		return out;
	}
} // namespace retinue::warframe::layout
