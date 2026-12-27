module;

#include <algorithm>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string_view>

module retinue.warframe.layout;
import retinue.pattern;

namespace retinue::warframe::layout::detail
{
	namespace
	{
		constexpr Pattern eligibility(
			"48 8b 81 u4 f2 0f 10 0d rel 48 85 c0 74 0e 0f 57 c0 f2 48 0f 2a c0 66 0f 2f c1 77 1a "
			"48 8b 81 u4 48 85 c0 74 11 0f 57 c0 f2 48 0f 2a c0 66 0f 2f c1 73 03 32 c0 c3 "
			"0f b6 81 u4 c0 e8 05 24 01 c3");
		constexpr Pattern member("48 8d 15 rel 48 8b cb ff 90 38 01 00 00 48 8d 97 u4 48 8b cb e8 ????");
		constexpr Pattern resource("48 8d 15 rel 48 8b cb ff 90 38 01 00 00 48 8d 4f u1 48 8b d3");
		constexpr Pattern description(
			"48 8d 15 rel 48 8b cb ff 90 38 01 00 00 48 8b 03 48 8d 97 u4 48 8b cb ff 90 20 01 00 00");
		constexpr Pattern market(
			"48 8d 15 rel 48 8b cb ff 90 38 01 00 00 0f b6 87 u4 48 8d 55 ? c0 e8 05 48 8b cb 24 01");
		constexpr Pattern tint(
			"48 8d 15 rel ~48 ff 90 38 01 00 00 48 8d b7 u4 48 8b cb 0f b6 06 48 8d 55 ? d0 e8 24 01");
		constexpr Pattern codex("48 8d 15 rel 48 8b cb ff 90 38 01 00 00 0f b6 06 48 8d 55 ? 24 01 48 8b cb");
		constexpr Pattern pointer("48 8d b7 u4");
		constexpr Pattern items("48 8d 15 rel 48 8b cf ff 90 38 01 00 00 48 8d 53 u1 45 33 c0 48 8b cf e8 rel");
		constexpr Pattern mapping("48 8d 15 rel 49 8b cc ff 90 38 01 00 00 48 8d 56 u1 49 8b cc e8 rel");
		constexpr Pattern store_entry("4c 8d 05 rel 48 8b d6 48 8b cb e8 ???? 48 83 c3 u1 48 3b df 75 ?");
		constexpr Pattern count("8b 47 08 48 c1 e8 u1 48 89 44 24 ?");
		constexpr Pattern vector("48 8b 1f 8b 7f 08 48 03 fb");
		constexpr Pattern variant_entry("48 8b 03 48 8d 53 u1 48 8d 4d ? 48 89 45 ? e8 ???? "
										"48 8d 55 ? 48 8b ce e8 ???? 48 8b 06 48 8b ce ff 50 60 "
										"48 8d 4d ? e8 ???? 48 83 c3 u1 48 3b df 75 ?");

		Result<Site> property(Image const& pe, Section scope, Pattern const& pattern, Bytes name)
		{
			return match(scope, pattern, "missing equipment serializer property",
				[&](Site s)
				{
					auto label = pe.value<std::uint64_t>(s[0] + 8);
					auto at = label ? pe.relative(*label) : std::nullopt;
					return at && named(pe, *at, name);
				});
		}

		Result<Store> fields(Image const& pe, Site access)
		{
			auto category = property(pe, pe.text(), member, "mProductCategory");
			if (!category) return std::unexpected(category.error());
			auto body = pe.routine(category->start);
			auto type = property(pe, body, resource, "mTypeName");
			auto desc = property(pe, body, description, "mLocalizeDescTag");
			auto flags = property(pe, body, market, "mShowInMarket");
			auto exclusion = property(pe, body, tint, "mTintIconToTheme");
			auto start = property(pe, body, member, "mEmbargoLiftDate");
			auto expiry = property(pe, body, member, "mExpiryDate");
			auto flag_pointer = match(body, pointer, "missing StoreItem flags");
			if (!type || !desc || !flags || !exclusion || !start || !expiry || !flag_pointer ||
				!property(pe, body, codex, "mExcludeFromCodex"))
				return fail(Errc::decode, "incomplete StoreItem fields");
			Store data{(*category)[1], (*type)[1], (*desc)[1], (*flags)[1], (*exclusion)[1], (*start)[1], (*expiry)[1]};
			if (data.start != access[0] || data.expiry != access[2] || data.flags != access[3] ||
				data.exclusion != (*flag_pointer)[0])
				return fail(Errc::decode, "StoreItem accessors disagree");
			if (data.resource >= 128 ||
				!separate({{data.category, 1}, {data.resource, 8}, {data.description, 4}, {data.flags, 1},
							  {data.exclusion, 1}, {data.start, 8}, {data.expiry, 8}},
					24, 65536))
				return fail(Errc::decode, "invalid or overlapping StoreItem fields");
			return data;
		}

		Result<Manifests> manifests(Image const& pe, Rva store_type)
		{
			auto store = property(pe, pe.text(), items, "mStoreItems");
			auto variants = property(pe, pe.text(), mapping, "mWeaponVariantMap");
			if (!store || !variants) return fail(Errc::decode, "missing manifest vectors");
			auto a = pe.fragments((*store)[2]);
			auto b = pe.fragments((*variants)[2]);
			auto entry = match(a, store_entry, "missing StoreManifest entry");
			auto shift = match(a, count, "missing StoreManifest count");
			auto variant = match(b, variant_entry, "missing VariantManifest entry");
			if (!entry || !shift || !variant || !match(a, vector, "missing StoreManifest header") ||
				!match(b, vector, "missing VariantManifest header"))
				return fail(Errc::decode, "incomplete manifest serializers");
			if ((*entry)[0] != store_type || (*shift)[0] < 3 || (*shift)[0] > 6 || (*entry)[1] != 1u << (*shift)[0])
				return fail(Errc::decode, "manifest item type or stride disagreement");
			Manifests m{(*store)[1], (*entry)[1], (*variants)[1], (*variant)[1], (*variant)[0]};
			for (auto v : {m.store, m.store_stride, m.variants, m.variant_stride, m.modes})
				if (v < 8 || v >= 128 || v % 8) return fail(Errc::decode, "invalid manifest vector layout");
			if (m.modes + 16 > m.variant_stride) return fail(Errc::decode, "variant modes outside entry");
			return m;
		}
	} // namespace

	Result<Equipment> equipment(Index const& index)
	{
		if (!index.registry) return std::unexpected(index.registry.error());
		auto store = index.descriptors.get(store_manifest);
		auto variant = index.descriptors.get(variants);
		auto weapons = index.descriptors.get(weapon);
		auto item = index.descriptors.get(store_item);
		if (!store || !variant || !weapons || !item) return fail(Errc::decode, "missing equipment descriptor");
		if (store->constructor != variant->constructor || store->constructor != weapons->constructor)
			return fail(Errc::decode, "manifest constructors disagree");
		auto resources = index.resources(*store);
		if (!resources) return std::unexpected(resources.error());
		if (!index.resources(*variant) || !index.resources(*weapons))
			return fail(Errc::decode, "invalid equipment descriptor");
		auto access = match(index.pe.text(), eligibility, "missing StoreItem eligibility");
		if (!access) return std::unexpected(access.error());
		if (!index.pe.data((*access)[1], 8, true)) return fail(Errc::decode, "invalid game time");
		auto props = fields(index.pe, *access);
		if (!props) return std::unexpected(props.error());
		auto vectors = manifests(index.pe, item->address);
		if (!vectors) return std::unexpected(vectors.error());
		return Equipment{*index.registry, *resources, *props, *vectors, store->address, variant->address,
			weapons->address, (*access)[1]};
	}
} // namespace retinue::warframe::layout::detail
