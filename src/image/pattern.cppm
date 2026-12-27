module;

#include <array>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <string_view>
#include <utility>

export module retinue.pattern;
export import retinue.image;

export namespace retinue::image
{
	struct Site
	{
		Rva start{}, end{};
		std::array<Rva, 12> operands{};
		Rva operator[](unsigned index) const
		{
			return operands[index];
		}
	};

	// Fixed bytes select the candidates; captures are decoded only after a
	// match. '?' skips one byte, u1/u4 read unsigned fields, rel/rel8 resolve
	// relative operands, and jz accepts both short and near conditional jumps.
	class Pattern
	{
		enum class Kind : std::uint8_t
		{
			literal,
			skip,
			byte,
			word,
			relative,
			short_relative,
			jz,
			gap
		};
		struct Part
		{
			Kind kind;
			unsigned char pos;
			std::uint16_t count;
		};
		std::array<char, 160> data_{};
		std::array<Part, 64> parts_{};
		unsigned parts_count_{}, anchor_{}, anchor_length_{};

		static consteval unsigned nibble(char c)
		{
			if (c >= '0' && c <= '9') return c - '0';
			if (c >= 'a' && c <= 'f') return c - 'a' + 10;
			__builtin_trap();
		}

	public:
		consteval Pattern(Bytes pattern)
		{
			unsigned pos = 0, captures = 0;
			bool variable = false;
			while (!pattern.empty())
			{
				if (pattern.front() == ' ' || pattern.front() == '\n')
				{
					pattern.remove_prefix(1);
					continue;
				}
				auto n = pattern.find_first_of(" \n");
				auto token = pattern.substr(0, n);
				pattern.remove_prefix(token.size());
				Kind kind = Kind::literal;
				unsigned length = 1;
				if (token[0] == '?')
				{
					if (token.find_first_not_of('?') != token.npos) __builtin_trap();
					length = token.size();
					kind = Kind::skip;
				}
				else if (token[0] == '~')
				{
					length = 0;
					for (char c : token.substr(1))
					{
						if (c < '0' || c > '9') __builtin_trap();
						length = length * 10 + c - '0';
						if (length > 256) __builtin_trap();
					}
					variable = true;
					kind = Kind::gap;
				}
				else if (token == "u1") kind = Kind::byte;
				else if (token == "u4")
				{
					kind = Kind::word;
					length = 4;
				}
				else if (token == "rel")
				{
					kind = Kind::relative;
					length = 4;
				}
				else if (token == "rel8") kind = Kind::short_relative;
				else if (token == "jz")
				{
					kind = Kind::jz;
					length = 2;
					variable = true;
				}
				else
				{
					if (token.size() != 2) __builtin_trap();
					data_[pos] = char(nibble(token[0]) * 16 + nibble(token[1]));
				}
				if (kind == Kind::literal && parts_count_ && parts_[parts_count_ - 1].kind == kind)
					++parts_[parts_count_ - 1].count;
				else
					parts_[parts_count_++] = {
						kind, static_cast<unsigned char>(pos), static_cast<std::uint16_t>(length)};
				auto const& part = parts_[parts_count_ - 1];
				if (kind == Kind::literal && !variable && part.count > anchor_length_)
				{
					anchor_ = part.pos;
					anchor_length_ = part.count;
				}
				if (kind == Kind::gap) continue;
				if (kind != Kind::literal && kind != Kind::skip && kind != Kind::jz) ++captures;
				pos += length;
			}
			for (unsigned i = 0; i < parts_count_; ++i)
				if (parts_[i].kind == Kind::gap && (i + 1 == parts_count_ || parts_[i + 1].kind != Kind::literal))
					__builtin_trap();
			if (!anchor_length_ || pos > data_.size() || captures > Site{}.operands.size()) __builtin_trap();
		}

	private:
		std::optional<Site> suffix(Bytes input, Site result, unsigned index, unsigned field, unsigned& budget) const
		{
			for (unsigned i = index; i < parts_count_; ++i)
			{
				auto part = parts_[i];
				unsigned n = part.count;
				if (part.kind != Kind::gap && input.size() < n) return {};
				switch (part.kind)
				{
				case Kind::gap:
				{
					// A common opcode can precede several different fields.
					// Require the complete suffix, bounding all nested retries together.
					auto next = parts_[i + 1];
					auto window = input.substr(0, n + next.count);
					Bytes prefix(data_.data() + next.pos, next.count);
					for (auto at = window.find(prefix); at != Bytes::npos; at = window.find(prefix, at + 1))
					{
						if (!budget) return {};
						--budget;
						Site candidate = result;
						candidate.end += at;
						if (auto value = suffix(input.substr(at), candidate, i + 1, field, budget)) return value;
					}
					return {};
				}
				case Kind::literal:
					if (std::memcmp(input.data(), data_.data() + part.pos, n)) return {};
					break;
				case Kind::skip: break;
				case Kind::byte: result.operands[field++] = static_cast<unsigned char>(input[0]); break;
				case Kind::word: result.operands[field++] = *read<Rva>(input); break;
				case Kind::short_relative:
				case Kind::relative:
				{
					auto delta = n == 4 ? *read<std::int32_t>(input) : *read<std::int8_t>(input);
					auto target = std::int64_t(result.end) + n + delta;
					if (target < 0 || target > UINT32_MAX) return {};
					result.operands[field++] = Rva(target);
					break;
				}
				case Kind::jz:
					if (input.starts_with("\x0f\x84") && input.size() >= 6) n = 6;
					else if (input.front() != '\x74') return {};
					break;
				}
				input.remove_prefix(n);
				result.end += n;
			}
			return result;
		}

	public:
		std::optional<Site> at(Section const& section, Rva start) const
		{
			if (start < section.start || start - section.start >= section.bytes.size()) return {};
			unsigned budget = 512;
			return suffix(section.bytes.substr(start - section.start), Site{start, start}, 0, 0, budget);
		}

		// A false visitor result stops scanning without collecting all sites.
		void each(Section const& section, auto visitor) const
		{
			auto bytes = section.bytes;
			if (bytes.size() <= anchor_) return;
			auto* next = bytes.data() + anchor_;
			auto* end = bytes.data() + bytes.size();
			while (auto* match =
					   static_cast<char const*>(::memmem(next, end - next, data_.data() + anchor_, anchor_length_)))
			{
				auto address = section.start + Rva(match - bytes.data() - anchor_);
				if (auto site = at(section, address); site && !visitor(*site)) return;
				next = match + 1;
			}
		}
	};

	class UniqueSite
	{
		std::optional<Site> site_;
		bool ambiguous_{};

	public:
		bool add(Site const& site)
		{
			if (site_ && site_->start != site.start) ambiguous_ = true;
			else site_ = site;
			return !ambiguous_;
		}
		void scan(Section const& code, Pattern const& p)
		{
			p.each(code, [this](Site const& match) { return add(match); });
		}
		Result<std::optional<Site>> optional() const
		{
			if (ambiguous_) return fail(Errc::decode, "ambiguous image signature");
			return site_;
		}
		Result<Site> require(std::string_view absent) const
		{
			if (ambiguous_) return fail(Errc::decode, "ambiguous image signature");
			if (!site_) return std::unexpected(Error{Errc::decode, absent});
			return *site_;
		}
	};

	inline Result<Site> unique(Section const& code, Pattern const& p, std::string_view absent)
	{
		UniqueSite site;
		site.scan(code, p);
		return site.require(absent);
	}

	inline Result<std::optional<Site>> optional(Section const& code, Pattern const& p)
	{
		UniqueSite site;
		site.scan(code, p);
		return site.optional();
	}
} // namespace retinue::image
