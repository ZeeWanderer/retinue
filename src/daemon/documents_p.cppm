module;
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <yyjson.h>

export module retinue.daemon.documents_p;
import retinue.daemon.query;

export namespace retinue::service::query
{
	// Raw data and sort keys are borrowed until a scan has produced the selected page.
	class Documents
	{
		std::map<yyjson_val*, std::string> fragments;
		// Indexes select one member. An unindexed array applies the same
		// remaining path to every element, unlike '*' which consumes a segment.
		template <class Value>
		static bool walk(Value* node, std::string_view path, unsigned depth, bool& repeated, auto& emit)
		{
			if (!node) return true;
			if (path.empty()) return emit(node);
			if (depth >= 192) return false;
			auto dot = path.find('.');
			auto key = path.substr(0, dot);
			auto rest = dot == path.npos ? std::string_view{} : path.substr(dot + 1);
			constexpr bool mut = std::is_same_v<Value, yyjson_mut_val>;
			auto array = [](Value* v)
			{
				if constexpr (mut) return yyjson_mut_is_arr(v);
				else return yyjson_is_arr(v);
			};
			if (array(node))
			{
				if (!key.empty() && key.front() >= '0' && key.front() <= '9')
				{
					std::size_t index{};
					auto end = key.data() + key.size();
					auto [last, error] = std::from_chars(key.data(), end, index);
					if (error != std::errc{} || last != end) return true;
					if constexpr (mut) node = yyjson_mut_arr_get(node, index);
					else node = yyjson_arr_get(node, index);
					return walk(node, rest, depth + 1, repeated, emit);
				}
				repeated = true;
				auto next = key == "*" ? rest : path;
				if constexpr (mut)
				{
					auto it = yyjson_mut_arr_iter_with(node);
					while (auto* v = yyjson_mut_arr_iter_next(&it))
						if (!walk(v, next, depth + 1, repeated, emit)) return false;
				}
				else
				{
					auto it = yyjson_arr_iter_with(node);
					while (auto* v = yyjson_arr_iter_next(&it))
						if (!walk(v, next, depth + 1, repeated, emit)) return false;
				}
				return true;
			}
			if (key == "*")
			{
				repeated = true;
				if constexpr (mut)
				{
					auto it = yyjson_mut_obj_iter_with(node);
					while (auto* k = yyjson_mut_obj_iter_next(&it))
						if (!walk(yyjson_mut_obj_iter_get_val(k), rest, depth + 1, repeated, emit)) return false;
				}
				else
				{
					auto it = yyjson_obj_iter_with(node);
					while (auto* k = yyjson_obj_iter_next(&it))
						if (!walk(yyjson_obj_iter_get_val(k), rest, depth + 1, repeated, emit)) return false;
				}
				return true;
			}
			if constexpr (mut) node = yyjson_mut_obj_getn(node, key.data(), key.size());
			else node = yyjson_obj_getn(node, key.data(), key.size());
			return walk(node, rest, depth + 1, repeated, emit);
		}

	public:
		template <class Value, class Scalar>
		static Cell select(Value* node, std::string_view path, Scalar scalar)
		{
			std::shared_ptr<Members> many;
			bool repeated = false;
			Cell single;
			auto emit = [&](Value* v)
			{
				auto item = scalar(v);
				if (!item.index()) return true;
				if (!repeated) single = item;
				else
				{
					if (!many) many = std::make_shared<Members>();
					if (many->values.size() >= 500000) return false;
					many->values.push_back(item);
				}
				return true;
			};
			if (!walk(node, path, 0, repeated, emit)) return MemberList{};
			if (many) return MemberList(std::move(many));
			return single;
		}

		Cell value(yyjson_val* v, std::string_view key)
		{
			if (auto dot = key.find('.'); dot != key.npos)
				return select(v, key.substr(dot + 1), [this](yyjson_val* item) { return scalar(item); });
			return scalar(v);
		}

	private:
		Cell scalar(yyjson_val* v)
		{
			if (!v || yyjson_is_null(v)) return {};
			if (yyjson_is_uint(v)) return std::uint64_t(yyjson_get_uint(v));
			if (yyjson_is_sint(v)) return std::int64_t(yyjson_get_sint(v));
			if (yyjson_is_real(v)) return yyjson_get_real(v);
			if (yyjson_is_bool(v)) return bool(yyjson_get_bool(v));
			if (yyjson_is_str(v)) return std::string_view(yyjson_get_str(v), yyjson_get_len(v));
			auto [it, fresh] = fragments.try_emplace(v);
			if (fresh)
			{
				std::size_t size{};
				std::unique_ptr<char, decltype(&std::free)> data(yyjson_val_write(v, 0, &size), std::free);
				if (!data) return {};
				it->second.assign(data.get(), size);
			}
			return Fragment{it->second};
		}
	};
} // namespace retinue::service::query
