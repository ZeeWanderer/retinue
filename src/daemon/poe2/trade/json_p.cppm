module;
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service:json_p;

namespace retinue::service::trade
{
	// Views borrow the response document.
	using Json = yyjson_val*;
	using Document = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
	Document document(std::string_view bytes)
	{
		return {yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free};
	}
	Json field(Json object, char const* key)
	{
		return yyjson_obj_get(object, key);
	}
	std::string string(Json value, std::size_t limit = 256)
	{
		if (!yyjson_is_str(value) || yyjson_get_len(value) > limit) return {};
		std::string s(yyjson_get_str(value), yyjson_get_len(value));
		return s.contains('\0') ? std::string{} : s;
	}
	std::string str(Json object, char const* key, std::size_t limit = 256)
	{
		return string(field(object, key), limit);
	}
	unsigned number(Json object, char const* key)
	{
		auto* value = field(object, key);
		return yyjson_is_uint(value) && yyjson_get_uint(value) <= UINT32_MAX ? unsigned(yyjson_get_uint(value)) : 0;
	}
	template <class F>
	bool each(Json array, F fn)
	{
		if (!yyjson_is_arr(array)) return false;
		std::size_t i, n;
		Json row;
		yyjson_arr_foreach(array, i, n, row) if (!fn(row)) return false;
		return true;
	}
	template <class F>
	bool pairs(Json object, F fn)
	{
		if (!yyjson_is_obj(object)) return false;
		std::size_t i, n;
		Json key, row;
		yyjson_obj_foreach(object, i, n, key, row) if (!fn(key, row)) return false;
		return true;
	}
} // namespace retinue::service::trade
