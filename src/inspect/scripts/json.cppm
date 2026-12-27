module;

#include <cstdlib>
#include <expected>
#include <map>
#include <picosha2.h>
#include <string>
#include <string_view>
#include <yyjson.h>

export module retinue.inspect.scripts.json;
import retinue.inspect.files;
import retinue.warframe.scripts;

namespace retinue::inspect::script
{
	using namespace warframe::scripts;
	// Snapshot fingerprints use compact JSON, sorted object keys and the
	// authored mapping array order, regardless of profile file formatting.
	export yyjson_mut_val* profile_data(yyjson_mut_doc* doc, Profile const& p)
	{
		auto* data = yyjson_mut_obj(doc);
		yyjson_mut_obj_add_uint(doc, data, "boolean_bytes", 4);
		yyjson_mut_obj_add_uint(doc, data, "bytecode_version", 9);
		yyjson_mut_obj_add_strcpy(doc, data, "executable_sha256", p.executable.c_str());
		yyjson_mut_obj_add_strcpy(doc, data, "id", p.id.c_str());
		auto* mapping = yyjson_mut_obj_add_arr(doc, data, "mapping");
		for (auto raw : p.mapping_order)
		{
			auto& op = *p.instructions[raw];
			auto* entry = yyjson_mut_arr_add_obj(doc, mapping);
			yyjson_mut_obj_add_uint(doc, entry, "canonical", op.canonical);
			yyjson_mut_obj_add_bool(doc, entry, "has_aux", op.aux);
			yyjson_mut_obj_add_strn(doc, entry, "name", op.name.data(), op.name.size());
			yyjson_mut_obj_add_uint(doc, entry, "raw", raw);
		}
		yyjson_mut_obj_add_uint(doc, data, "schema", 1);
		yyjson_mut_obj_add_strcpy(doc, data, "status", p.status.c_str());
		auto* symbols = yyjson_mut_obj_add_obj(doc, data, "symbols");
		std::map<std::string, std::string_view> sorted;
		for (auto& [id, name] : p.symbols) sorted.emplace(std::to_string(id), name);
		for (auto& [id, name] : sorted)
			yyjson_mut_obj_add(
				symbols, yyjson_mut_strcpy(doc, id.c_str()), yyjson_mut_strncpy(doc, name.data(), name.size()));
		yyjson_mut_obj_add_uint(doc, data, "type_version", 3);
		return data;
	}

	export Result<std::string> fingerprint(yyjson_mut_val* data)
	{
		files::JsonText bytes(yyjson_mut_val_write(data, 0, nullptr), std::free);
		if (!bytes) return fail(Errc::decode, "serialize fingerprint");
		std::string_view s(bytes.get());
		return picosha2::hash256_hex_string(s.begin(), s.end());
	}

	// Properties and instruction reports may come from different JSON writers.
	// Sort object keys recursively before hashing while preserving array order.
	export yyjson_mut_val* ordered(yyjson_mut_doc* doc, yyjson_val* data, unsigned depth = 0)
	{
		if (!data || depth > 128) return nullptr;
		if (yyjson_is_arr(data))
		{
			auto* out = yyjson_mut_arr(doc);
			auto it = yyjson_arr_iter_with(data);
			while (auto* v = yyjson_arr_iter_next(&it))
				if (!yyjson_mut_arr_append(out, ordered(doc, v, depth + 1))) return nullptr;
			return out;
		}
		if (!yyjson_is_obj(data)) return yyjson_val_mut_copy(doc, data);
		std::map<std::string_view, yyjson_val*> entries;
		auto it = yyjson_obj_iter_with(data);
		while (auto* key = yyjson_obj_iter_next(&it))
			if (!entries.emplace(files::string(key), yyjson_obj_iter_get_val(key)).second) return nullptr;
		auto* out = yyjson_mut_obj(doc);
		for (auto& [name, value] : entries)
			if (!yyjson_mut_obj_add(
					out, yyjson_mut_strncpy(doc, name.data(), name.size()), ordered(doc, value, depth + 1)))
				return nullptr;
		return out;
	}

	export bool string_list(yyjson_val* data)
	{
		if (!yyjson_is_arr(data)) return false;
		auto it = yyjson_arr_iter_with(data);
		while (auto* v = yyjson_arr_iter_next(&it))
			if (!yyjson_is_str(v) || files::string(v).contains('\0')) return false;
		return true;
	}
} // namespace retinue::inspect::script
