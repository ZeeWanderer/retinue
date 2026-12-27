module;
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <yyjson.h>
#include <zlib.h>

export module retinue.player.archive;

export namespace retinue::player::archive
{
	inline constexpr std::size_t limit = 12u << 20;
	inline constexpr std::size_t packed_limit = limit + (64u << 10);
	std::string sanitize(std::string_view);
	std::string pack(std::string_view);
	std::string unpack(std::string_view);
} // namespace retinue::player::archive

namespace retinue::player::archive
{
	namespace
	{
		using View = std::string_view;
		using Document = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
		using Owned = std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)>;

		bool credential(View key)
		{
			std::string folded;
			folded.reserve(key.size());
			for (char c : key)
			{
				if (c >= 'A' && c <= 'Z') folded += char(c + 'a' - 'A');
				else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) folded += c;
			}
			for (auto id : {"password", "passwd", "passphrase", "authorization", "credential", "accesstoken",
					 "refreshtoken", "authtoken", "logintoken", "sessiontoken", "apikey", "clientsecret", "apisecret",
					 "privatekey", "sessionid", "sessionkey", "cookie", "steamlogin", "steamticket", "nonce", "authkey",
					 "authticket", "bearer", "jwt", "oauth", "twofactor", "authcode"})
				if (folded.contains(id)) return true;
			return folded == "token" || folded == "idtoken" || folded == "secret" || folded == "auth" ||
			       folded == "session" || folded == "ticket" || folded == "signature" || folded == "authcookie" ||
			       folded == "pwd" || folded == "otp" || folded == "accesskey" || folded == "authentication";
		}

		// Only inventory documents are admitted, never request headers or login bodies.
		// Account for embedded JSON fields without treating ordinary item paths as JSON.
		bool contains_secret(View input)
		{
			if (input.find_first_of(": =\r\n") == input.npos) return false;
			std::string lower(input);
			for (auto& c : lower)
				if (c >= 'A' && c <= 'Z') c += ('a' - 'A');
			for (auto marker : {"bearer ", "authorization:", "cookie:", "-----begin private key",
					 "-----begin rsa private key", "-----begin ec private key", "-----begin openssh private key"})
				if (lower.contains(marker)) return true;
			for (auto pos = input.find('='); pos != input.npos; pos = input.find('=', pos + 1))
			{
				auto start = input.find_last_of("?&;/ \t\n", pos) + 1;
				if (credential(input.substr(start, pos - start))) return true;
			}
			return false;
		}

		bool strip(yyjson_mut_doc* doc, yyjson_mut_val* node, unsigned depth, bool& changed)
		{
			if (depth > 96) return false;
			if (yyjson_mut_is_obj(node))
			{
				auto it = yyjson_mut_obj_iter_with(node);
				while (auto* key = yyjson_mut_obj_iter_next(&it))
				{
					if (credential({yyjson_mut_get_str(key), yyjson_mut_get_len(key)}))
					{
						yyjson_mut_obj_iter_remove(&it);
						changed = true;
					}
					else if (!strip(doc, yyjson_mut_obj_iter_get_val(key), depth + 1, changed)) return false;
				}
			}
			else if (yyjson_mut_is_arr(node))
			{
				auto it = yyjson_mut_arr_iter_with(node);
				while (auto* value = yyjson_mut_arr_iter_next(&it))
					if (!strip(doc, value, depth + 1, changed)) return false;
			}
			else if (yyjson_mut_is_str(node))
			{
				View text(yyjson_mut_get_str(node), yyjson_mut_get_len(node));
				if (auto at = text.find_first_not_of(" \n\r\t");
					at != text.npos && (text[at] == '{' || text[at] == '['))
				{
					Document inner(yyjson_read(text.data(), text.size(), YYJSON_READ_BIGNUM_AS_RAW), yyjson_doc_free);
					if (inner)
					{
						Owned child(yyjson_doc_mut_copy(inner.get(), nullptr), yyjson_mut_doc_free);
						bool edited = false;
						if (!child || !strip(child.get(), yyjson_mut_doc_get_root(child.get()), depth + 1, edited))
							return false;
						if (!edited) return true;
						std::size_t size{};
						std::unique_ptr<char, decltype(&std::free)> bytes(
							yyjson_mut_write(child.get(), 0, &size), std::free);
						if (!bytes) return false;
						auto* saved = yyjson_mut_strncpy(doc, bytes.get(), size);
						changed = true;
						return saved && yyjson_mut_set_strn(node, yyjson_mut_get_str(saved), size);
					}
				}
				if (contains_secret(text))
				{
					yyjson_mut_set_null(node);
					changed = true;
				}
			}
			return true;
		}
	} // namespace

	std::string sanitize(View input)
	{
		if (input.empty() || input.size() > limit) return {};
		Document doc(yyjson_read(input.data(), input.size(), YYJSON_READ_BIGNUM_AS_RAW), yyjson_doc_free);
		if (!yyjson_is_obj(yyjson_doc_get_root(doc.get()))) return {};
		Owned copy(yyjson_doc_mut_copy(doc.get(), nullptr), yyjson_mut_doc_free);
		bool changed = false;
		if (!copy || !strip(copy.get(), yyjson_mut_doc_get_root(copy.get()), 0, changed)) return {};
		if (!changed) return std::string(input);
		std::size_t size{};
		std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_write(copy.get(), 0, &size), std::free);
		if (!bytes || size > limit) return {};
		return {bytes.get(), size};
	}

	std::string pack(View source)
	{
		if (source.empty() || source.size() > limit) return {};
		uLongf size = compressBound(source.size());
		std::string bytes(4 + size, '\0');
		for (unsigned i = 0; i < 4; ++i) bytes[i] = char((source.size() >> (i * 8)) & 255);
		if (compress2(reinterpret_cast<Bytef*>(bytes.data() + 4), &size, reinterpret_cast<Bytef const*>(source.data()),
				source.size(), Z_BEST_SPEED) != Z_OK)
			return {};
		bytes.resize(4 + size);
		return bytes;
	}

	std::string unpack(View source)
	{
		if (source.size() <= 4 || source.size() > packed_limit) return {};
		uLongf expected{};
		for (unsigned i = 0; i < 4; ++i) expected |= uLongf(std::uint8_t(source[i])) << (i * 8);
		if (!expected || expected > limit) return {};
		std::string bytes(expected, '\0');
		uLong n = source.size() - 4;
		if (uncompress2(reinterpret_cast<Bytef*>(bytes.data()), &expected,
				reinterpret_cast<Bytef const*>(source.data() + 4), &n) != Z_OK ||
			n != source.size() - 4 || bytes.size() != expected)
			return {};
		return bytes;
	}
} // namespace retinue::player::archive
