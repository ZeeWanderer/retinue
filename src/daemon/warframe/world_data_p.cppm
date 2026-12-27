module;
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <yyjson.h>

export module retinue.daemon.warframe.world_data_p;

export namespace retinue::service::world_data
{
	using Json = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
	Json parse(std::string const& bytes)
	{
		return Json(yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
	}
	std::string_view text(yyjson_val* value)
	{
		if (!yyjson_is_str(value) || yyjson_get_len(value) > 512) return {};
		std::string_view s(yyjson_get_str(value), yyjson_get_len(value));
		if (std::ranges::any_of(s, [](unsigned char c) { return c < 32 || c == 127; })) return {};
		return s;
	}
	std::string_view field(yyjson_val* row, char const* key)
	{
		return text(yyjson_obj_get(row, key));
	}
	std::uint64_t timestamp(yyjson_val* row, char const* name)
	{
		auto* value = yyjson_obj_get(row, name);
		if (auto* date = yyjson_obj_get(value, "$date")) value = date;
		if (auto* number = yyjson_obj_get(value, "$numberLong")) value = number;
		std::uint64_t result{};
		if (yyjson_is_uint(value)) result = yyjson_get_uint(value);
		else
		{
			auto digits = text(value);
			if (digits.empty()) return 0;
			auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), result);
			if (error != std::errc{} || end != digits.data() + digits.size()) return 0;
		}
		return result <= 253402300799999ULL ? result : 0;
	}
} // namespace retinue::service::world_data
