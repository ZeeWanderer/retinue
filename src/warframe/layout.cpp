module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

module retinue.warframe.layout;
import retinue.pattern;

namespace retinue::warframe::layout
{
	namespace detail
	{
		namespace
		{
			constexpr Pattern registration(
				"48 8d 15 rel 48 8d 4c 24 50 e8 ???? 48 8d 15 rel 48 8d 4c 24 58 8b 18 e8 ????");
			constexpr Pattern initialize("44 8b c3 8b 10 48 8d 0d rel c6 44 24 20 00 e8 rel");
			constexpr Pattern factory("c7 44 24 38 u4 48 8d 0d rel c7 44 24 30 ???? 4c 8d 0d ???? 48 89 4c 24 28");
			constexpr Pattern jump("e9 rel");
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
						initialize.each(code.window(site.end, 40 + 21),
							[&](Site init)
							{
								if (!pe.data(init[0], 0x30, true) || !code.contains(init[1])) return true;
								if (i == flash || i == hud || i == hud_status)
								{
									auto f = factory.at(code, site.end);
									if (!f || f->end != init.start || (i == flash && (*f)[0] != 16)) return true;
									auto entry = jump.at(code, (*f)[1]);
									if (!entry || !code.contains((*entry)[0])) return true;
									result.constructors[i].add((*entry)[0]);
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
			Result<Registry> registry(Image const& pe)
			{
				constexpr Pattern setting("48 8d 15 rel 48 8b c8 e8 ???? e8 rel ~12 41 b8 u4 48 8b c8 e8 rel");
				constexpr Pattern getter("48 8d 05 rel 48 83 c4 28 c3");
				constexpr Pattern vector("4c 8d b3 u4 4d 8b 16 45 8b 46 08 49 8b da 4f 8d 0c 10 49 c1 e8 04 "
										 "~192 48 8b 3e 4c 8b 74 24 ? 48 39 7b 08");
				auto site = match(pe.text(), setting, "missing game registry",
					[&](Site s) { return named(pe, s[0], "Setting gGameRules\n"); });
				if (!site) return std::unexpected(site.error());
				auto address = match(pe.text().window((*site)[1], 108), getter, "missing registry address");
				auto field = match(pe.text().window((*site)[3], 512), vector, "missing registry vector");
				if (!address) return std::unexpected(address.error());
				if (!field) return std::unexpected(field.error());
				auto offset = (*field)[0];
				if (offset < 24 || offset >= 65536 || offset % 8 || !pe.data((*address)[0], offset + 16, true))
					return fail(Errc::decode, "invalid registry vector");
				return Registry{(*address)[0], offset, (*site)[2]};
			}

			Result<Header> header(Image const& pe)
			{
				constexpr Pattern type(
					"33 d2 48 8d 05 ???? 48 89 01 48 8d 05 rel 48 89 41 u1 48 8b c1 48 89 51 u1 ff 05 rel "
					"c7 41 ? ff ff ff ff 89 51 ? 80 61 ? e0 88 51 ? c7 41 ? 01 00 00 00 c3");
				constexpr Pattern name("48 8b 41 u1 48 85 c0 74 ? 8b 00 89 02 8b 41 u1 89 42 04 48 8b c2 c3 "
									   "89 02 8b 41 u1 89 42 04 48 8b c2 c3");
				constexpr Pattern blocks("44 8b 01 48 8b da 48 8b 05 rel 41 0f b7 c8 48 03 c9 49 c1 e8 10 "
										 "48 8b 0c c8 49 03 c8 48 89 0a");
				auto h = match(pe.text(), type, "missing resource header");
				auto n = match(pe.text(), name, "missing resource name");
				auto b = match(pe.text(), blocks, "missing resource string blocks");
				if (!h) return std::unexpected(h.error());
				if (!n) return std::unexpected(n.error());
				if (!b) return std::unexpected(b.error());
				if (!pe.data((*h)[0], 16, true) || (*h)[3] != (*h)[0] + 8 || (*n)[1] != (*n)[2] ||
					!pe.data((*b)[0], 8, true) || !separate({{(*h)[1], 8}, {(*h)[2], 8}}, 8, 128))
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

	Bindings discover(image::Image const& pe)
	{
		detail::Index index{pe, detail::registry(pe), detail::registrations(pe), detail::header(pe)};
		auto movie = detail::display(index);
		return {detail::account(index), detail::http(pe), detail::inventory(index), detail::equipment(index),
			movie.transform([](auto& m) { return m.tables; }),
			movie.and_then([&](auto& m) { return detail::geometry(pe, m); })};
	}

	image::Checks compatibility(Result<Bindings> const& bindings)
	{
		image::Checks out;
		if (!bindings)
		{
			out.record("image", "Executable", {}, image::evidence(bindings), "");
			return out;
		}
		auto& b = *bindings;
		out.record("account", "Account", {}, image::evidence(b.account), "profile and identity");
		out.record("http", "HTTP inventory", {}, image::evidence(b.http), "response layout");
		out.record("inventory", "Native inventory", {}, image::evidence(b.inventory), "stacks, quantities and recipes");
		out.record("metadata", "Equipment pools", {}, image::evidence(b.equipment), "catalog bindings");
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
