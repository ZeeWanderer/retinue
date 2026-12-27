module;
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <yyjson.h>
#include <zlib.h>

module retinue.daemon.storage.store;
import retinue.daemon.files;

namespace retinue::service
{
	namespace
	{
		constexpr std::size_t max_bytes = 64u << 20;

		// Data-only subset of the Erlang external term format written by wf_build_store.
		// Text borrows the inflated bytes until the individual documents are encoded.
		struct Terms
		{
			std::string_view bytes;
			yyjson_mut_doc* doc;
			unsigned budget = 1u << 20;
			bool valid = true;

			std::string_view take(std::size_t n)
			{
				if (n > bytes.size())
				{
					valid = false;
					return {};
				}
				auto value = bytes.substr(0, n);
				bytes.remove_prefix(n);
				return value;
			}

			std::uint64_t word(unsigned width)
			{
				std::uint64_t result{};
				for (unsigned char b : take(width)) result = (result << 8) | b;
				return result;
			}

			std::string_view text(unsigned tag)
			{
				switch (tag)
				{
				case 109: return take(word(4)); // BINARY_EXT
				case 100:
				case 118: return take(word(2)); // atom
				case 115:
				case 119: return take(word(1)); // small atom
				default: valid = false; return {};
				}
			}

			// Older archives interleave goals with cache maps keyed by Erlang tuples.
			// Walk their framing only, without allocating nodes or using the goals budget.
			bool skip_cache()
			{
				std::uint64_t pending = 1;
				while (pending)
				{
					if (!valid || pending > bytes.size()) return false;
					--pending;
					auto tag = word(1);
					switch (tag)
					{
					case 97: take(1); break;
					case 98: take(4); break;
					case 70: take(8); break;
					case 110:
					case 111: take(1 + word(tag == 110 ? 1 : 4)); break;
					case 104:
					case 105: pending += word(tag == 104 ? 1 : 4); break;
					case 116: pending += 2 * word(4); break;
					case 106: break;
					case 107: take(word(2)); break;
					case 108: pending += 1 + word(4); break; // including the list tail
					default: text(tag); break;
					}
				}
				return valid;
			}

			yyjson_mut_val* archive()
			{
				if (word(1) != 116) return nullptr;
				auto count = word(4);
				if (count < 2 || count > 6) return nullptr;
				std::set<std::string_view> keys;
				yyjson_mut_val* goals = nullptr;
				std::uint64_t schema = 0;
				while (count--)
				{
					auto name = text(word(1));
					if (!valid || !keys.insert(name).second) return nullptr;
					if (name == "schema") schema = yyjson_mut_get_uint(value());
					else if (name == "goals") goals = value();
					else if (name == "catalogs" || name == "revisions" || name == "latest" || name == "results")
					{
						if (!skip_cache()) return nullptr;
					}
					else return nullptr;
				}
				return valid && bytes.empty() && schema >= 1 && schema <= 3 ? goals : nullptr;
			}

			yyjson_mut_val* value(unsigned depth = 0)
			{
				if (!valid || depth > 96 || !budget) return nullptr;
				--budget;
				auto tag = word(1);
				switch (tag)
				{
				case 97: return yyjson_mut_uint(doc, word(1));
				case 98: return yyjson_mut_sint(doc, std::bit_cast<std::int32_t>(std::uint32_t(word(4))));
				case 70:
				{
					auto number = std::bit_cast<double>(word(8));
					return std::isfinite(number) ? yyjson_mut_real(doc, number) : nullptr;
				}
				case 110:
				case 111:
				{
					auto n = word(tag == 110 ? 1 : 4), sign = word(1);
					if (n > 8 || sign > 1) return nullptr;
					std::uint64_t x{};
					for (unsigned i = 0; i < n; ++i) x |= word(1) << (8 * i);
					if (!sign) return yyjson_mut_uint(doc, x);
					if (x > (1ULL << 63)) return nullptr;
					return yyjson_mut_sint(doc, std::bit_cast<std::int64_t>(std::uint64_t(0) - x));
				}
				case 116:
				{ // MAP_EXT
					auto count = word(4);
					if (count > budget) return nullptr;
					auto* map = yyjson_mut_obj(doc);
					std::set<std::string_view> keys;
					while (count--)
					{
						auto name = text(word(1));
						if (!valid || name.empty() || name.contains('\0') || !keys.insert(name).second) return nullptr;
						auto* child = value(depth + 1);
						if (!child || !yyjson_mut_obj_add(map, yyjson_mut_strn(doc, name.data(), name.size()), child))
							return nullptr;
					}
					return map;
				}
				case 106: return yyjson_mut_arr(doc);
				case 107:
				{ // STRING_EXT is a packed list of byte-valued integers.
					auto data = take(word(2));
					if (data.size() > budget) return nullptr;
					budget -= data.size();
					auto* list = yyjson_mut_arr(doc);
					for (unsigned char b : data)
						if (!yyjson_mut_arr_add_uint(doc, list, b)) return nullptr;
					return list;
				}
				case 108:
				{
					auto count = word(4);
					if (count > budget) return nullptr;
					auto* list = yyjson_mut_arr(doc);
					while (count--)
					{
						auto* child = value(depth + 1);
						if (!child || !yyjson_mut_arr_append(list, child)) return nullptr;
					}
					return word(1) == 106 ? list : nullptr;
				}
				default:
				{
					auto s = text(tag);
					if (!valid) return nullptr;
					if (tag == 109) return yyjson_mut_strn(doc, s.data(), s.size());
					if (s == "null") return yyjson_mut_null(doc);
					if (s == "true" || s == "false") return yyjson_mut_bool(doc, s == "true");
					return nullptr;
				}
				}
			}
		};

		std::string_view field(yyjson_mut_val* object, char const* key)
		{
			auto* value = yyjson_mut_obj_get(object, key);
			if (!yyjson_mut_is_str(value)) return {};
			return {yyjson_mut_get_str(value), yyjson_mut_get_len(value)};
		}
	} // namespace

	Result<Store::Groups> Store::read_groups(std::string const& path)
	{
		auto bytes = read_regular(path, max_bytes);
		auto doc = std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)>(
			yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
		Terms input{bytes, doc.get()};
		if (!doc || input.word(1) != 131 || input.bytes.empty()) return fail(Errc::decode, "invalid build archive");
		std::string expanded;
		if (input.bytes.front() == 80)
		{
			input.take(1);
			auto size = input.word(4);
			if (!size || size > max_bytes) return fail(Errc::decode, "invalid build archive size");
			expanded.resize(size);
			uLongf written = size;
			uLong consumed = input.bytes.size();
			if (uncompress2(reinterpret_cast<Bytef*>(expanded.data()), &written,
					reinterpret_cast<Bytef const*>(input.bytes.data()), &consumed) != Z_OK ||
				written != size || consumed != input.bytes.size())
				return fail(Errc::decode, "invalid compressed builds");
			input.bytes = expanded;
		}
		auto* goals = input.archive();
		if (!yyjson_mut_is_obj(goals)) return fail(Errc::decode, "unsupported or damaged build archive");
		Groups groups;
		auto it = yyjson_mut_obj_iter_with(goals);
		while (auto* key = yyjson_mut_obj_iter_next(&it))
		{
			auto* record = yyjson_mut_obj_iter_get_val(key);
			auto id = field(record, "id");
			auto revision = yyjson_mut_get_uint(yyjson_mut_obj_get(record, "revision"));
			auto* members = yyjson_mut_obj_get(record, "members");
			if (id != std::string_view(yyjson_mut_get_str(key), yyjson_mut_get_len(key)) ||
				yyjson_mut_get_uint(yyjson_mut_obj_get(record, "schema")) != 1 || !revision || revision > INT64_MAX ||
				field(record, "name").empty() || field(record, "definition_id").empty() || !yyjson_mut_is_arr(members))
				return fail(Errc::decode, "invalid saved build group");
			auto rows = yyjson_mut_arr_iter_with(members);
			while (auto* row = yyjson_mut_arr_iter_next(&rows))
				if (field(row, "id").empty() || !yyjson_mut_is_obj(yyjson_mut_obj_get(row, "snapshot")))
					return fail(Errc::decode, "invalid saved build member");
			auto json =
				std::unique_ptr<char, decltype(&std::free)>(yyjson_mut_val_write(record, 0, nullptr), std::free);
			if (!json) return fail(Errc::decode, "encode saved build group");
			groups.emplace(id, Group{std::int64_t(revision), json.get()});
		}
		return groups;
	}
} // namespace retinue::service
