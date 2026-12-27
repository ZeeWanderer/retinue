module;
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <yyjson.h>

module retinue.poe2.companion.workspace:document_p;
import retinue.result;

namespace retinue::poe2::companion::document
{
	using Value = yyjson_val;
	using Node = yyjson_mut_val;
	using Source = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
	using Buffer = std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)>;
	Source parse(std::string const& data)
	{
		return Source(yyjson_read(data.data(), data.size(), 0), yyjson_doc_free);
	}
	Value* get(Value* row, char const* key)
	{
		return yyjson_obj_get(row, key);
	}
	std::string text(Value* value)
	{
		if (!yyjson_is_str(value)) return {};
		return {yyjson_get_str(value), yyjson_get_len(value)};
	}
	std::string field(Value* row, char const* key, std::string fallback = {})
	{
		auto* value = get(row, key);
		return yyjson_is_str(value) ? text(value) : fallback;
	}
	bool flag(Value* row, char const* key, bool fallback = false)
	{
		auto* value = get(row, key);
		return yyjson_is_bool(value) ? yyjson_get_bool(value) : fallback;
	}
	std::string stringify(Value* value)
	{
		std::size_t size{};
		std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_val_write(value, 0, &size), std::free);
		return bytes ? std::string(bytes.get(), size) : std::string{};
	}
	template <class F>
	bool array(Value* list, F visit)
	{
		if (!yyjson_is_arr(list)) return false;
		auto iter = yyjson_arr_iter_with(list);
		while (auto* item = yyjson_arr_iter_next(&iter))
			if (!visit(item)) return false;
		return true;
	}
	template <class F>
	bool entries(Value* object, F visit)
	{
		if (!yyjson_is_obj(object)) return false;
		auto iter = yyjson_obj_iter_with(object);
		while (auto* key = yyjson_obj_iter_next(&iter))
			if (!visit(text(key), yyjson_obj_iter_get_val(key))) return false;
		return true;
	}
	struct Writer
	{
		Buffer buffer{yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free};
		yyjson_mut_doc* doc = buffer.get();
		Node* object(Value* row) const
		{
			return yyjson_is_obj(row) ? yyjson_val_mut_copy(doc, row) : yyjson_mut_obj(doc);
		}
		void set(Node* row, char const* key, Node* value) const
		{
			yyjson_mut_obj_put(row, yyjson_mut_str(doc, key), value);
		}
		void set(Node* row, char const* key, std::string_view value) const
		{
			set(row, key, yyjson_mut_strncpy(doc, value.data(), value.size()));
		}
		void flag(Node* row, char const* key, bool value) const
		{
			set(row, key, yyjson_mut_bool(doc, value));
		}
		Node* list(Node* row, char const* key) const
		{
			auto* list = yyjson_mut_arr(doc);
			set(row, key, list);
			return list;
		}
		Result<std::string> finish(Node* root) const
		{
			std::size_t size{};
			std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_val_write(root, 0, &size), std::free);
			if (!bytes) return fail(Errc::allocation, "encode player document");
			return std::string(bytes.get(), size);
		}
	};
} // namespace retinue::poe2::companion::document
