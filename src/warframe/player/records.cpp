module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <utf8_range.h>

module retinue.warframe.player;

namespace retinue::warframe::player
{
	Result<std::string> game_text(Observation& m, std::span<char const> slot, unsigned limit)
	{
		if (slot.size() != 16) return fail(Errc::decode, "invalid game string field");
		unsigned tag = static_cast<unsigned char>(slot[15]);
		std::string value;
		if (tag <= 15) value.assign(slot.data(), 15 - tag);
		else if (tag == 255)
		{
			auto size = field<std::uint32_t>(slot, 8) & 0x0fffffffu;
			if (size > limit) return fail(Errc::decode, "game string too large");
			value.resize(size);
			if (auto ok = m.read(field<Address>(slot, 0), value); !ok) return std::unexpected(ok.error());
		}
		else return fail(Errc::decode, "invalid game string tag");
		if (!utf8_range_IsValid(value.data(), value.size())) return fail(Errc::decode, "invalid game string");
		return value;
	}

	Result<Table> Records::table(Address owner, Address offset, unsigned stride, unsigned limit) const
	{
		auto h = read<Range>(owner, offset);
		if (!h) return std::unexpected(h.error());
		if (!stride || h->length % stride || h->length > h->capacity || h->capacity > std::uint64_t(stride) * limit ||
			(h->length && (!h->data || h->length > UINT64_MAX - h->data || !memory.readable(h->data, h->length))))
			return fail(Errc::decode, "invalid game collection");
		Table out{owner + offset, *h, stride, std::vector<char>(h->length)};
		if (auto ok = memory.read(h->data, out.bytes); !ok) return std::unexpected(ok.error());
		return out;
	}

	Result<Table> Records::registry(layout::Registry const& r) const
	{
		return table(base, Address(r.address) + r.vector, 16, 4096);
	}

	Status Table::check(Observation& memory) const
	{
		if (!memory.is_live()) return {};
		// Counts can change in place even if the owner and vector header agree.
		std::array<char, 16384> scratch;
		for (std::size_t off = 0; off < bytes.size(); off += scratch.size())
		{
			auto block = std::span(scratch).first(std::min(scratch.size(), bytes.size() - off));
			if (auto ok = memory.read(range.data + off, block); !ok) return ok;
			if (std::memcmp(block.data(), bytes.data() + off, block.size()))
				return fail(Errc::decode, "game collection changed during observation");
		}
		auto header = memory.field<Range>(owner);
		if (!header || *header != range) return fail(Errc::decode, "game collection moved during observation");
		return {};
	}

	Result<std::string> Records::part(std::uint32_t token)
	{
		if (auto i = tokens.find(token); i != tokens.end()) return i->second;
		if (!strings)
		{
			auto start = read(base, fields.blocks);
			if (!start || !*start) return fail(Errc::decode, "resource string blocks unavailable");
			strings = *start;
		}
		auto block = read(strings, (token & 0xffffu) * 16u);
		unsigned offset = token >> 16;
		if (!block || !*block || *block > UINT64_MAX - offset)
			return fail(Errc::decode, "invalid resource string block");
		auto at = *block + offset;
		std::string text;
		std::array<char, 64> buffer;
		while (text.size() < 1024 && text.size() <= UINT64_MAX - at)
		{
			auto address = at + text.size();
			auto count = memory.available(address, std::min(buffer.size(), 1024 - text.size()));
			if (!count) break;
			auto bytes = std::span(buffer).first(count);
			if (auto ok = memory.read(address, bytes); !ok) return std::unexpected(ok.error());
			auto end = std::ranges::find(bytes, '\0');
			text.append(bytes.data(), end - bytes.begin());
			if (end == bytes.end()) continue;
			if (!utf8_range_IsValid(text.data(), text.size()))
				return fail(Errc::decode, "invalid resource name encoding");
			if (tokens.size() < 65536) tokens.emplace(token, text);
			return text;
		}
		return fail(Errc::decode, "unterminated resource name");
	}

	Result<std::string> Records::name(Address descriptor)
	{
		auto prefix = read(descriptor, fields.prefix);
		auto leaf = read<std::uint32_t>(descriptor, fields.leaf);
		if (!prefix || !leaf) return fail(Errc::decode, "invalid resource descriptor");
		auto token = *prefix ? read<std::uint32_t>(*prefix) : Result<std::uint32_t>{0u};
		if (!token) return std::unexpected(token.error());
		auto path = part(*token);
		if (!path) return std::unexpected(path.error());
		auto tail = part(*leaf);
		if (!tail) return std::unexpected(tail.error());
		path->append(*tail);
		return path;
	}

	Status Records::check() const
	{
		if (!memory.current()) return fail(Errc::invalid, "game exited during observation");
		if (strings)
		{
			auto current = read(base, fields.blocks);
			if (!current || *current != strings) return fail(Errc::decode, "resource table changed during observation");
		}
		return {};
	}
} // namespace retinue::warframe::player
