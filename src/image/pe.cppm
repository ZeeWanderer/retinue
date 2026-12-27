module;

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <string_view>
#include <vector>

export module retinue.image;
export import retinue.result;

export namespace retinue::image
{
	using Rva = std::uint32_t;
	using Bytes = std::string_view;

	template <typename T>
	std::optional<T> read(Bytes bytes, std::size_t at = 0)
	{
		if (at > bytes.size() || bytes.size() - at < sizeof(T)) return {};
		T value;
		std::memcpy(&value, bytes.data() + at, sizeof(value));
		if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
		return value;
	}

	struct Section
	{
		Rva start, size;
		std::uint32_t flags;
		Bytes bytes;
		bool contains(Rva at, std::size_t n = 1) const
		{
			return at >= start && n <= size && at - start <= size - n;
		}
		bool code() const
		{
			return flags & 0x20000000;
		}
		bool readable() const
		{
			return flags & 0x40000000;
		}
		bool writable() const
		{
			return flags & 0x80000000;
		}
		Section window(Rva at, std::size_t limit) const
		{
			if (at < start || at - start >= bytes.size()) return {};
			auto region = bytes.substr(at - start, limit);
			return {at, Rva(region.size()), flags, region};
		}
	};

	struct Function
	{
		Rva start, end, unwind;
	};

	class Image
	{
		Bytes table_;
		std::size_t text_index_{};

	public:
		std::vector<Section> sections;
		std::uint64_t base{};
		Rva size{};
		Rva code_end{};

		static Result<Image> parse(Bytes raw);
		Section const& text() const
		{
			return sections[text_index_];
		}
		Section const* section(Rva at, std::size_t n = 1) const
		{
			for (auto const& s : sections)
				if (s.contains(at, n)) return &s;
			return nullptr;
		}
		bool data(Rva at, std::size_t n, bool writable = false) const
		{
			auto* s = section(at, n);
			return s && !s->code() && s->readable() && (!writable || s->writable());
		}
		Bytes tail(Rva at) const
		{
			auto* s = section(at);
			if (!s || at - s->start >= s->bytes.size()) return {};
			return s->bytes.substr(at - s->start);
		}
		Bytes slice(Rva at, std::size_t n) const
		{
			auto rest = tail(at);
			return rest.size() >= n ? rest.substr(0, n) : Bytes{};
		}
		template <typename T>
		std::optional<T> value(Rva at) const
		{
			return read<T>(tail(at));
		}

		std::optional<Rva> relative(std::uint64_t pointer) const
		{
			if (pointer < base || pointer - base >= size) return {};
			return Rva(pointer - base);
		}

		bool wide_prefix(Rva at, Bytes literal) const
		{
			auto b = tail(at);
			if (literal.size() > b.size() / 2) return false;
			for (std::size_t i = 0; i < literal.size(); ++i)
				if (b[i * 2] != literal[i] || b[i * 2 + 1]) return false;
			return true;
		}

		bool has_functions() const
		{
			return !table_.empty();
		}
		std::optional<Function> containing(Rva at) const;
		Section routine(Rva at, unsigned limit = 65536) const
		{
			auto f = containing(at);
			if (!f || f->end - f->start > limit) return {};
			return text().window(f->start, f->end - f->start);
		}
		std::optional<Rva> owner(Function function) const;
		Section fragments(Rva start, unsigned limit = 65536) const;
		Bytes function(Rva start, std::size_t limit) const
		{
			auto f = containing(start);
			if (!f || f->start != start || f->end - start > limit) return {};
			return slice(start, f->end - start);
		}
	};

	Result<Image> Image::parse(Bytes file)
	{
		auto offset = read<std::uint32_t>(file, 0x3c);
		if (!file.starts_with("MZ") || !offset || *offset > file.size())
			return fail(Errc::decode, "invalid DOS image header");
		auto header = file.substr(*offset);
		if (header.size() < 24 || !header.starts_with(Bytes("PE\0\0", 4)) || read<std::uint16_t>(header, 4) != 0x8664)
			return fail(Errc::decode, "invalid AMD64 PE image");
		auto count = *read<std::uint16_t>(header, 6);
		auto optional_size = *read<std::uint16_t>(header, 20);
		if (!count || count > 96 || optional_size < 112 || header.size() < 24u + optional_size + 40u * count ||
			read<std::uint16_t>(header, 24) != 0x20b)
			return fail(Errc::decode, "invalid PE32+ section headers");
		auto opt = header.substr(24, optional_size);
		Image result;
		result.size = *read<Rva>(opt, 56);
		result.base = *read<std::uint64_t>(opt, 24);
		auto code = *read<Rva>(opt, 20);
		auto code_size = *read<Rva>(opt, 4);
		if (code > result.size || code_size > result.size - code)
			return fail(Errc::decode, "invalid declared code range");
		result.code_end = code + code_size;
		auto directory_count = *read<Rva>(opt, 108);
		if (directory_count > (opt.size() - 112) / 8) return fail(Errc::decode, "invalid PE directories");
		bool found = false;
		result.sections.reserve(count);
		for (unsigned i = 0; i < count; ++i)
		{
			auto s = header.substr(24 + optional_size + i * 40, 40);
			auto start = *read<Rva>(s, 12);
			auto raw = *read<Rva>(s, 16);
			auto pos = *read<Rva>(s, 20);
			auto size = *read<Rva>(s, 8);
			if (!size) size = raw;
			if (!size) continue;
			if (size > result.size || start > result.size - size ||
				(raw && (raw > file.size() || pos > file.size() - raw)))
				return fail(Errc::decode, "PE section outside image");
			Section section{start, size, *read<Rva>(s, 36), raw ? file.substr(pos, std::min(size, raw)) : Bytes{}};
			for (auto const& other : result.sections)
				if (other.contains(start) || section.contains(other.start))
					return fail(Errc::decode, "overlapping PE sections");
			if (section.code() && section.contains(code) && !section.bytes.empty())
			{
				result.text_index_ = result.sections.size();
				found = true;
			}
			result.sections.push_back(section);
		}
		if (!found) return fail(Errc::decode, "missing PE code section");
		// The exception directory is optional. A broken one must not invalidate
		// independent data fields, nor may it supply any method bounds.
		if (directory_count > 3)
		{
			auto address = *read<Rva>(opt, 136);
			auto length = *read<Rva>(opt, 140);
			if (length % 12 == 0) result.table_ = result.slice(address, length);
			Rva previous{};
			for (std::size_t i = 0; i < result.table_.size(); i += 12)
			{
				auto entry = *read<Rva>(result.table_, i);
				auto end = *read<Rva>(result.table_, i + 4);
				if (entry <= previous || end <= entry || end > result.size)
				{
					result.table_ = {};
					break;
				}
				previous = end - 1;
			}
		}
		return result;
	}

	std::optional<Function> Image::containing(Rva at) const
	{
		std::size_t lo = 0, hi = table_.size() / 12;
		while (lo < hi)
		{
			auto mid = lo + (hi - lo) / 2;
			if (*read<Rva>(table_, mid * 12) <= at) lo = mid + 1;
			else hi = mid;
		}
		if (!lo) return {};
		auto p = (lo - 1) * 12;
		Function f{*read<Rva>(table_, p), *read<Rva>(table_, p + 4), *read<Rva>(table_, p + 8)};
		if (at >= f.end || !text().contains(f.start, f.end - f.start)) return {};
		return f;
	}

	// AMD64 chained unwind entries identify separated pieces of the same
	// routine. The embedded parent must agree with the table in all fields.
	std::optional<Rva> Image::owner(Function f) const
	{
		for (unsigned i = 0; i < 16; ++i)
		{
			auto header = tail(f.unwind);
			if (f.unwind % 4 || header.size() < 4 || (header[0] & 7) < 1 || (header[0] & 7) > 2) return {};
			if (!(header[0] & 0x20)) return f.start;
			if (header[0] & 0x18) return {};
			auto index = 4 + ((static_cast<unsigned char>(header[2]) + 1) & ~1u) * 2;
			if (header.size() < index + 12) return {};
			auto start = *read<Rva>(header, index);
			auto parent = containing(start);
			if (!parent || parent->start != start || parent->end != read<Rva>(header, index + 4) ||
				parent->unwind != read<Rva>(header, index + 8))
				return {};
			f = *parent;
		}
		return {};
	}

	Section Image::fragments(Rva start, unsigned limit) const
	{
		auto first = containing(start);
		if (!first || first->start != start || first->end - start > limit || owner(*first) != start) return {};
		auto end = first->end;
		while (auto next = containing(end))
		{
			if (next->start != end || next->end - start > limit || owner(*next) != start) break;
			end = next->end;
		}
		return text().window(start, end - start);
	}
} // namespace retinue::image
