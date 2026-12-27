module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.overframe.service;
import retinue.compute;
import retinue.daemon.http;

namespace retinue::service::overframe
{
	namespace
	{
		using namespace std::literals;
		constexpr auto chunks = "/_next/static/chunks/"sv;
		constexpr auto prefix = "https://static.overframe.gg/_next/static/chunks/webpack-"sv;

		bool valid_hash(std::string_view text)
		{
			return text.size() >= 8 && text.size() <= 64 && text.find_first_not_of("0123456789abcdef") == text.npos;
		}

		std::string chunk(std::string_view script, std::string name)
		{
			auto marker = ":\"db/" + name + "\"";
			auto end = script.find(marker);
			if (end == script.npos || script.find(marker, end + marker.size()) != script.npos) return {};
			auto start = script.find_last_of("{,", end);
			if (start == script.npos) return {};
			auto id = script.substr(start + 1, end - start - 1);
			if (id.empty() || id.size() > 10 || id.find_first_not_of("0123456789") != id.npos) return {};
			auto key = std::string(id) + ":\"";
			std::string result;
			for (std::size_t at = 0; (at = script.find(key, at)) != script.npos; at += key.size())
			{
				if (!at || (script[at - 1] != '{' && script[at - 1] != ',')) continue;
				auto rest = script.substr(at + key.size());
				auto stop = rest.find('"');
				if (stop == rest.npos) return {};
				auto hash = rest.substr(0, stop);
				if (!valid_hash(hash)) continue;
				if (!result.empty()) return {};
				result = std::string(chunks) + "db/" + name + "." + std::string(hash) + ".js";
			}
			return result;
		}

		using Json = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
		Json database(HttpResponse const& response)
		{
			Json doc(nullptr, yyjson_doc_free);
			if (response.status != 200) return doc;
			constexpr auto begin = "JSON.parse('"sv;
			std::string_view source = response.body();
			auto at = source.find(begin);
			if (at == source.npos || source.find(begin, at + begin.size()) != source.npos) return doc;
			source.remove_prefix(at + begin.size());
			// Only decode the quoted JSON literal. Never evaluate a script or follow a supplied URL.
			std::string data;
			data.reserve(source.size());
			while (!source.empty())
			{
				auto offset = source.find_first_of("'\\");
				if (offset == source.npos || offset + 1 >= source.size()) return doc;
				data.append(source.substr(0, offset));
				source.remove_prefix(offset);
				if (source.starts_with("')"))
				{
					doc.reset(yyjson_read(data.data(), data.size(), 0));
					return doc;
				}
				if (source.front() != '\\') return doc;
				switch (source[1])
				{
				case '\'':
				case '"':
				case '\\':
				case '/': data.push_back(source[1]); break;
				default: return doc;
				}
				source.remove_prefix(2);
			}
			return doc;
		}

		std::string text(yyjson_val* v)
		{
			if (!yyjson_is_str(v) || yyjson_get_len(v) > 1024) return {};
			std::string s(yyjson_get_str(v), yyjson_get_len(v));
			return s.contains('\0') ? std::string{} : s;
		}
		std::string field(yyjson_val* v, char const* key)
		{
			return text(yyjson_obj_get(v, key));
		}
		bool flag(yyjson_val* v, char const* key)
		{
			auto* value = yyjson_obj_get(v, key);
			return yyjson_is_true(value) || yyjson_get_uint(value) == 1;
		}

		bool contains(yyjson_val* list, std::string_view token)
		{
			auto it = yyjson_arr_iter_with(list);
			while (auto* v = yyjson_arr_iter_next(&it))
				if (text(v) == token) return true;
			return false;
		}

		std::string layout(yyjson_val* categories, std::string& name)
		{
			if (name.starts_with("<ARCHWING> "))
			{
				name.erase(0, 11);
				return contains(categories, "melee") ? "archmelee" : "archwing";
			}
			if (contains(categories, "mech")) return "necramech";
			if (contains(categories, "pet")) return "companion";
			if (contains(categories, "sentinel-weapon")) return "companion_weapon";
			if (name == "K-Drive") return "kdrive";
			for (auto type : {"warframe", "archwing", "archgun", "archmelee", "primary", "secondary", "melee",
					 "companion", "parazon", "amp"})
				if (contains(categories, type)) return type;
			return "unknown";
		}

		std::optional<unsigned> quality(yyjson_val* value, unsigned fallback, std::array<unsigned, 5> scale)
		{
			constexpr std::array names = {"QA_NONE", "QA_LOW", "QA_MEDIUM", "QA_HIGH", "QA_VERY_HIGH"};
			if (!value) return fallback;
			if (yyjson_is_uint(value) && yyjson_get_uint(value) < scale.size()) return scale[yyjson_get_uint(value)];
			auto name = text(value);
			for (unsigned i = 0; i < names.size(); ++i)
				if (name == names[i]) return scale[i];
			return {};
		}

		std::string polarity(yyjson_val* data)
		{
			constexpr std::pair<std::string_view, std::string_view> values[]{{"AP_UNIVERSAL", "none"},
				{"AP_ATTACK", "madurai"}, {"AP_DEFENSE", "vazarin"}, {"AP_TACTIC", "naramon"}, {"AP_POWER", "zenurik"},
				{"AP_PRECEPT", "penjaga"}, {"AP_WARD", "unairu"}, {"AP_UMBRA", "umbral"}, {"AP_ANY", "omni"}};
			if (!yyjson_obj_get(data, "ArtifactPolarity")) return "none";
			auto name = field(data, "ArtifactPolarity");
			for (auto [key, value] : values)
				if (key == name) return std::string(value);
			return {};
		}

		std::optional<std::vector<std::string>> elements(yyjson_val* data)
		{
			if (yyjson_obj_get(data, "SubUpgrade") || yyjson_arr_size(yyjson_obj_get(data, "SubUpgrades")) ||
				flag(data, "ConditionalUpgrades"))
				return {};
			std::vector<std::string> values;
			auto list = yyjson_arr_iter_with(yyjson_obj_get(data, "Upgrades"));
			while (auto* entry = yyjson_arr_iter_next(&list))
			{
				auto type = field(entry, "DamageType");
				if (type == "DT_FIRE") values.emplace_back("heat");
				else if (type == "DT_FREEZE") values.emplace_back("cold");
				else if (type == "DT_ELECTRICITY") values.emplace_back("electricity");
				else if (type == "DT_POISON") values.emplace_back("toxin");
			}
			if (values.size() > 4) return {};
			return values;
		}

		template <class F>
		bool decode(compute::Team& team, HttpResponse const& bytes, F consume)
		{
			auto doc = database(bytes);
			if (!doc) return false;
			auto* root = yyjson_doc_get_root(doc.get());
			if (!yyjson_is_obj(root) || yyjson_obj_size(root) > 65536) return false;
			auto it = yyjson_obj_iter_with(root);
			while (auto* key = yyjson_obj_iter_next(&it))
			{
				if (team.cancelled()) return false;
				auto* row = yyjson_obj_iter_get_val(key);
				auto* value = yyjson_obj_get(row, "id");
				if (!value || yyjson_is_null(value)) continue;
				auto id = yyjson_get_uint(value);
				auto path = text(key);
				if (!id || id > UINT32_MAX || path.empty() || !consume(unsigned(id), path, row)) return false;
			}
			return true;
		}
	} // namespace

	Result<std::string> runtime(HttpResponse const& response)
	{
		std::string_view html = response.body();
		auto at = html.find(prefix);
		if ((response.status == 200 || response.status == 404) && at != html.npos)
		{
			auto rest = html.substr(at + prefix.size());
			auto end = rest.find(".js");
			if (end != rest.npos && valid_hash(rest.substr(0, end)))
				return std::string(chunks) + "webpack-" + std::string(rest.substr(0, end)) + ".js";
		}
		return fail(Errc::decode, "Overframe runtime");
	}

	Result<Manifest> manifest(HttpResponse const& response)
	{
		auto& bytes = response.body();
		Manifest files{chunk(bytes, "items"), chunk(bytes, "mods"), chunk(bytes, "rivens")};
		if (response.status != 200 || files.items.empty() || files.mods.empty() || files.rivens.empty())
			return fail(Errc::decode, "Overframe manifest");
		return files;
	}

	Result<EquipmentPin> equipment(compute::Team& team, Manifest const& files, Cursor cursor, HttpResponse const& bytes)
	{
		auto index = std::make_shared<Equipment>();
		index->cursor = cursor;
		index->manifest = files;
		bool valid = decode(team, bytes,
			[&](unsigned id, std::string const& path, yyjson_val* row)
			{
				auto slots = yyjson_arr_size(yyjson_obj_get(yyjson_obj_get(row, "data"), "ArtifactSlots"));
				auto name = field(row, "name");
				if (!slots || slots > 128 || name.empty() || name.starts_with('/') || name == "????") return true;
				auto type = layout(yyjson_obj_get(row, "categories"), name);
				return index->rows.emplace(id, Equipment::Row{path, name, type, unsigned(slots)}).second &&
				       index->by_definition.emplace(path, id).second;
			});
		if (!valid || index->rows.empty()) return fail(Errc::decode, "Overframe equipment");
		return index;
	}

	Result<UpgradePin> upgrades(compute::Team& team, HttpResponse const& bytes, bool rivens)
	{
		auto index = std::make_shared<Upgrades>();
		bool valid = decode(team, bytes,
			[&](unsigned id, std::string const& path, yyjson_val* row)
			{
				auto* data = yyjson_obj_get(row, "data");
				Upgrade mod;
				mod.definition = path;
				mod.name = field(row, "name");
				mod.arcane = contains(yyjson_obj_get(row, "categories"), "arcane");
				mod.rarity = field(data, "Rarity");
				mod.variant = rivens || flag(data, "IsRiven") ? "riven" :
				              flag(data, "IsGalvanized")      ? "galvanized" :
				              flag(data, "IsAmalgam")         ? "amalgam" :
				                                                "standard";
				if (mod.variant != "riven" && yyjson_is_obj(data))
				{
					mod.base = quality(yyjson_obj_get(data, "BaseDrain"), 2, {0, 2, 4, 6, 10});
					mod.limit = quality(yyjson_obj_get(data, "FusionLimit"), 5, {0, 0, 3, 5, 10});
					mod.elements = elements(data);
					mod.polarity = polarity(data);
				}
				return index->emplace(id, std::move(mod)).second;
			});
		if (!valid || index->empty()) return fail(Errc::decode, "Overframe mods");
		return index;
	}
} // namespace retinue::service::overframe
