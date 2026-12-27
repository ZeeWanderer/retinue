module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <picosha2.h>
#include <yyjson.h>

module retinue.daemon.warframe.stats.service;
import retinue.compute;
import retinue.daemon.http;

namespace retinue::service::stats
{
	namespace
	{
		// Reviewed normal attacks only. A matching trigger alone does not establish packet semantics.
		constexpr Profile profiles[]{{"/Lotus/Powersuits/Cowgirl/Cowgirl", Family::frame},
			{"/Lotus/Powersuits/Cowgirl/MesaPrime", Family::frame},
			{"/Lotus/Powersuits/AntiMatter/Anti", Family::frame},
			{"/Lotus/Powersuits/AntiMatter/NovaPrime", Family::frame},
			{"/Lotus/Powersuits/Excalibur/Excalibur", Family::frame},
			{"/Lotus/Weapons/Tenno/Pistols/PrimeVasto/PrimeVastoPistol", Family::pistol, "SEMI", 1, {.15f, .15f, .7f}},
			{"/Lotus/Weapons/Tenno/Pistol/RevolverPistol", Family::pistol, "SEMI", 1, {.25f, .25f, .5f}},
			{"/Lotus/Weapons/Tenno/Pistols/PrimeVasto/AkPrimeVasto/AkPrimeVastoPistol", Family::pistol, "SEMI", 1,
				{.15f, .15f, .7f}, true},
			{"/Lotus/Weapons/Tenno/Rifle/Rifle", Family::rifle, "AUTO", 1, {.33f, .33f, .33999997f}},
			{"/Lotus/Weapons/Tenno/Rifle/BratonPrime", Family::rifle, "AUTO", 1, {.05f, .35f, .6f}},
			{"/Lotus/Weapons/Grineer/LongGuns/GrineerM16Homage/GrineerM16Rifle", Family::rifle, "AUTO", 1,
				{.45f, .3f, .25f}},
			{"/Lotus/Weapons/Tenno/Shotgun/QuadShotgun", Family::shotgun, "SEMI", 7, {.15f, .65f, .20000005f}},
			{"/Lotus/Weapons/Tenno/Shotgun/FullAutoShotgun", Family::shotgun, "AUTO", 8, {.55f, .15f, .29999995f}},
			{"/Lotus/Weapons/Tenno/Shotgun/PrimeBoar", Family::shotgun, "AUTO", 8, {.65f, .15f, .20000005f}}};
		using Value = yyjson_val*;
		std::string_view field(Value v, char const* key)
		{
			auto* data = yyjson_obj_get(v, key);
			if (!yyjson_is_str(data)) return {};
			return {yyjson_get_str(data), yyjson_get_len(data)};
		}
		bool number(Value v, char const* key, float& dst, bool positive = false)
		{
			auto* data = yyjson_obj_get(v, key);
			if (!yyjson_is_num(data)) return false;
			auto n = yyjson_get_num(data);
			if (!(n >= 0 && n <= 1e9)) return false;
			dst = float(n);
			return !positive || dst > 0;
		}

		bool frame(Value item, Base& out)
		{
			auto list = yyjson_arr_iter_with(yyjson_obj_get(item, "abilities"));
			for (unsigned slot = 0; slot < 4; ++slot)
			{
				auto* ability = yyjson_arr_iter_next(&list);
				if (!ability) break;
				if (field(ability, "abilityUniqueName") ==
					"/Lotus/Powersuits/AntiMatter/Abilities/MolecularPrimeAbility")
					out.molecular_prime_slot = slot;
			}
			return number(item, "health", out.health) && number(item, "shield", out.shields) &&
			       number(item, "armor", out.armor) && number(item, "power", out.energy) &&
			       number(item, "sprintSpeed", out.sprint);
		}

		bool weapon(Value item, Base& out)
		{
			auto& p = *out.profile;
			auto* channels = yyjson_obj_get(item, "damagePerShot");
			float pellets;
			if (field(item, "trigger") != p.trigger ||
				field(item, "productCategory") != (p.family == Family::pistol ? "Pistols" : "LongGuns") ||
				!number(item, "multishot", pellets, true) || pellets != float(p.pellets) ||
				!number(item, "totalDamage", out.damage, true) || std::floor(out.damage) != out.damage ||
				yyjson_arr_size(channels) < 20)
				return false;
			// PublicExport can append damage types. Only the reviewed physical channels may contribute.
			auto it = yyjson_arr_iter_with(channels);
			while (auto* entry = yyjson_arr_iter_next(&it))
			{
				auto i = it.idx - 1;
				if (!yyjson_is_num(entry)) return false;
				auto value = yyjson_get_num(entry);
				if (value < 0 ||
					(i >= 3 ? value != 0 :
							  std::abs(value - out.damage * p.physical[i]) > std::max(.00001, out.damage * .0000002)))
					return false;
			}
			return number(item, "criticalChance", out.chance) &&
			       number(item, "criticalMultiplier", out.critical, true) && number(item, "fireRate", out.rate, true) &&
			       number(item, "reloadTime", out.reload) && number(item, "procChance", out.status) &&
			       number(item, "magazineSize", out.magazine, true) && std::floor(out.magazine) == out.magazine;
		}
	} // namespace

	Profile const* profile(std::string_view path)
	{
		for (auto& p : profiles)
			if (p.definition == path) return &p;
		return nullptr;
	}

	Role category(std::string_view value)
	{
		if (value == "Suits") return Role::frame;
		if (value == "Pistols") return Role::secondary;
		if (value == "LongGuns") return Role::primary;
		if (value == "Melee") return Role::melee;
		return Role::automatic;
	}

	Result<Pin> decode(compute::Team& team, HttpResponse const& response, bool frames)
	{
		auto& bytes = response.body();
		if (response.status != 200) return fail(Errc::io, "base stats");
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
			yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
		if (!doc) return fail(Errc::decode, "stat catalog");
		auto* rows = yyjson_obj_get(yyjson_doc_get_root(doc.get()), frames ? "ExportWarframes" : "ExportWeapons");
		if (!yyjson_is_arr(rows) || !yyjson_arr_size(rows) || yyjson_arr_size(rows) > 65536)
			return fail(Errc::decode, "stat definitions");
		auto bases = std::make_shared<Bases>();
		auto it = yyjson_arr_iter_with(rows);
		while (auto* item = yyjson_arr_iter_next(&it))
		{
			if (team.cancelled()) return fail(Errc::cancelled, "stat catalog");
			auto path = field(item, "uniqueName");
			if (path.empty() || path.size() > 1024 || path.contains('\0')) continue;
			auto* p = profile(path);
			auto role = frames ? Role::frame : category(field(item, "productCategory"));
			if (role != Role::automatic)
			{
				auto name = field(item, "name");
				if (!bases->labels.try_emplace(std::string(path), name.size() <= 1024 ? std::string(name) : "", role)
						.second)
					return fail(Errc::decode, "duplicate stat definition");
			}
			if (!p || frames != (p->family == Family::frame)) continue;
			Base data;
			data.profile = p;
			if (!(frames ? frame(item, data) : weapon(item, data))) continue;
			std::size_t size{};
			std::unique_ptr<char, decltype(&std::free)> definition(yyjson_val_write(item, 0, &size), std::free);
			if (!definition) return fail(Errc::decode, "digest stat definition");
			data.digest = picosha2::hash256_hex_string(definition.get(), definition.get() + size);
			bases->values.emplace(std::string(p->definition), std::move(data));
		}
		return bases;
	}
} // namespace retinue::service::stats
