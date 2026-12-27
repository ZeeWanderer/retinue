module;

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <yyjson.h>

export module retinue.document;
import retinue.result;

export namespace retinue::json
{
	class Document
	{
		std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> owner_{
			yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free};

	public:
		yyjson_mut_doc* doc = owner_.get();
		yyjson_mut_val* root = yyjson_mut_obj(doc);

		bool put(char const* key, yyjson_mut_val* value)
		{
			return value && yyjson_mut_obj_add_val(doc, root, key, value);
		}
		bool field(char const* key, char const* value)
		{
			return yyjson_mut_obj_add_str(doc, root, key, value);
		}
		bool number(char const* key, std::uint64_t value)
		{
			return yyjson_mut_obj_add_uint(doc, root, key, value);
		}

		Result<std::string> encode() const
		{
			std::size_t count{};
			std::unique_ptr<char, decltype(&std::free)> value(yyjson_mut_val_write(root, 0, &count), std::free);
			if (!value) return fail(Errc::decode, "serialize JSON document");
			return std::string(value.get(), count);
		}
	};

	struct Object
	{
		Document& out;
		yyjson_mut_val* node;
		Object(Document& record, yyjson_mut_val* value) : out(record), node(value) {}
		yyjson_mut_doc* doc() const
		{
			return out.doc;
		}
		template <class Self>
		Self object(this Self const& self, char const* name)
		{
			return {self.out, yyjson_mut_obj_add_obj(self.doc(), self.node, name)};
		}
		yyjson_mut_val* array(char const* name) const
		{
			return yyjson_mut_obj_add_arr(doc(), node, name);
		}
		template <class Self>
		Self add(this Self const& self, yyjson_mut_val* array)
		{
			return {self.out, yyjson_mut_arr_add_obj(self.doc(), array)};
		}
		void number(char const* key, std::uint64_t n) const
		{
			yyjson_mut_obj_add_uint(doc(), node, key, n);
		}
		void text(char const* key, std::string_view value) const
		{
			yyjson_mut_obj_add_strncpy(doc(), node, key, value.data(), value.size());
		}
		void flag(char const* key, bool value) const
		{
			yyjson_mut_obj_add_bool(doc(), node, key, value);
		}
	};
} // namespace retinue::json
