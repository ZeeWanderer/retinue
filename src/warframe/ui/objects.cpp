module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#include <utf8_range.h>

module retinue.warframe.ui;
import retinue.warframe.controls_p;

namespace retinue::warframe::ui
{
	bool heap(Observation& memory, Address at, std::size_t bytes)
	{
		auto region = memory.mapping(at, bytes);
		return region && region->heap() && memory.available(at, bytes) == bytes;
	}

	bool matches(std::span<char const> data, Address base, layout::Tables type)
	{
		return data.size() >= 24 && load(data, 0) == base + type.primary && load(data, 16) == base + type.secondary;
	}

	namespace
	{
		std::optional<std::string> prefix(Observation& memory, Address at, std::size_t limit)
		{
			if (!heap(memory, at, 1)) return {};
			std::string buffer(memory.available(at, limit), '\0');
			if (buffer.empty() || !memory.read(at, buffer)) return {};
			return buffer;
		}

	} // namespace

	bool valid(Observation& m, Vector v, unsigned limit)
	{
		return v.used && v.used % 8 == 0 && v.capacity % 8 == 0 && v.used <= v.capacity && v.capacity <= limit * 8 &&
		       heap(m, v.start, v.used);
	}

	Status pointers(Observation& memory, Vector v, std::vector<Address>& out)
	{
		out.resize(v.used / 8);
		return memory.read(v.start, {reinterpret_cast<char*>(out.data()), v.used});
	}

	namespace
	{
		// Diagnostic strings may end mid-codepoint. A truncated label is not
		// accepted by the game-specific readers as a complete item name.
		void repair_utf8(std::string& s)
		{
			if (utf8_range_IsValid(s.data(), s.size())) return;
			std::string repaired;
			std::string_view rest(s);
			while (!rest.empty())
			{
				auto count = utf8_range_ValidPrefix(rest.data(), rest.size());
				repaired.append(rest.substr(0, count));
				rest.remove_prefix(count);
				if (rest.empty()) break;
				repaired += "\xef\xbf\xbd";
				rest.remove_prefix(1);
			}
			s = std::move(repaired);
		}
	} // namespace

	Result<std::vector<Address>> registered(Reader const& reader, Movie const& movie)
	{
		auto& m = reader.memory;
		if (movie.record < instance_offset) return fail(Errc::decode, "invalid movie address");
		auto instance = movie.record - instance_offset;
		if (!heap(m, instance + 0x88, 8)) return fail(Errc::decode, "unavailable movie root");
		auto root = m.field<Address>(instance + 0x88);
		if (!root || !heap(m, *root, 0xa8)) return fail(Errc::decode, "invalid movie root range");
		auto data = m.field<std::array<char, 0xa8>>(*root);
		if (!data || !matches(*data, reader.base, reader.layout.root) || load(*data, 0xa0) != instance)
			return fail(Errc::decode, "movie owner or class changed");
		auto range = load<Vector>(*data, 0x28);
		if (!valid(m, range, 65536)) return fail(Errc::decode, "invalid movie display registry");
		std::vector<Address> items;
		if (auto ok = pointers(m, range, items); !ok) return std::unexpected(ok.error());
		return items;
	}

	Result<std::string> name(Observation& m, std::span<char const> object, unsigned offset)
	{
		if (offset > object.size() || object.size() - offset < 16)
			return fail(Errc::decode, "missing instance name field");
		auto field = object.subspan(offset, 16);
		auto tag = static_cast<unsigned char>(field[15]);
		if (tag <= 15)
		{
			std::string_view s(field.data(), 15);
			return std::string(s.substr(0, s.find('\0')));
		}
		if (tag == 255)
		{
			auto result = prefix(m, load(field, 0), 256);
			if (result)
			{
				auto end = result->find('\0');
				if (end != result->npos)
				{
					result->resize(end);
					return std::move(*result);
				}
			}
		}
		return fail(Errc::decode, "invalid instance name");
	}

	Result<LabelSource> label_source(Display const& layout, std::span<char const> data)
	{
		if (data.size() < layout.text_size()) return fail(Errc::decode, "incomplete display text storage");
		auto field = data.subspan(layout.label);
		if (!layout.tagged) return LabelSource{load(field, 0), {}};
		auto tag = static_cast<unsigned char>(field[15]);
		if (tag == 255 && load(field, 0)) return LabelSource{load(field, 0), {}};
		if (tag > 15) return fail(Errc::decode, "invalid display text storage");
		// The final byte counts unused inline bytes and doubles as the
		// terminator for a full 15-byte string.
		std::string_view local(field.data(), 15 - tag);
		if (field[local.size()] || local.contains('\0')) return fail(Errc::decode, "invalid inline display text");
		return LabelSource{0, local};
	}

	Result<Objects> text_objects(
		Reader const& reader, Movie const& movie, Query query, unsigned text_limit, unsigned limit)
	{
		auto start = Clock::now();
		auto& m = reader.memory;
		auto& binding = reader.layout;
		if (query != Query::labels && !binding.name) return fail(Errc::decode, "instance name binding unavailable");
		if (!text_limit || text_limit > 4096 || !limit || limit > 262144)
			return fail(Errc::invalid, "invalid text limits");
		auto list = registered(reader, movie);
		if (!list) return std::unexpected(list.error());
		Objects out;
		auto& scan = out.scan;
		scan.registered = list->size();
		scan.bytes = 0xb0 + list->size() * 8;
		std::unordered_set<Address> visited;
		std::vector<Address> children;
		auto length = std::max<unsigned>(binding.text_size(), binding.name.value_or(0) + 16);
		std::vector<char> header(binding.children + sizeof(Vector));
		std::vector<char> data(length);
		unsigned total = 0;
		for (auto object : *list)
		{
			if (!object || !heap(m, object, header.size())) continue;
			if (auto ok = m.read(object, header); !ok) return std::unexpected(ok.error());
			scan.bytes += header.size();
			if (!matches(header, reader.base, binding.container)) continue;
			++scan.containers;
			auto vector = load<Vector>(header, binding.children);
			if (!valid(m, vector, 16384)) continue;
			total += vector.used / 8;
			if (total > 262144) return fail(Errc::decode, "movie child limit exceeded");
			if (auto ok = pointers(m, vector, children); !ok) return std::unexpected(ok.error());
			scan.bytes += vector.used;
			for (auto child : children)
			{
				if (!child || !visited.insert(child).second || !heap(m, child, 24)) continue;
				auto type = m.field<std::array<char, 24>>(child);
				if (!type) return std::unexpected(type.error());
				scan.bytes += type->size();
				if (!matches(*type, reader.base, binding.text)) continue;
				if (!heap(m, child, length)) return fail(Errc::decode, "missing text display object");
				if (auto ok = m.read(child, data); !ok) return std::unexpected(ok.error());
				if (!matches(data, reader.base, binding.text)) return fail(Errc::decode, "text object changed");
				++scan.text;
				scan.bytes += length;
				if (out.items.size() >= limit)
				{
					out.truncated = true;
					continue;
				}
				std::string instance;
				if (query != Query::labels)
				{
					auto id = name(m, data, *binding.name);
					if (!id && query == Query::rewards) return std::unexpected(id.error());
					if (id) instance = std::move(*id);
					if (query == Query::rewards && instance != controls::reward.back()) continue;
					repair_utf8(instance);
				}
				auto source = label_source(binding, data);
				if (!source) return std::unexpected(source.error());
				auto at = source->external;
				std::optional<std::string> value;
				bool terminated = false;
				if (auto local = source->local)
				{
					at = child + binding.label;
					value = local->substr(0, text_limit);
					terminated = local->size() < text_limit;
				}
				else if (at)
				{
					value = prefix(m, at, text_limit);
					if (value)
					{
						scan.bytes += value->size();
						auto end = value->find('\0');
						terminated = end != value->npos;
						if (terminated) value->resize(end);
					}
				}
				if (value && query == Query::objects) repair_utf8(*value);
				else if (value && terminated && !utf8_range_IsValid(value->data(), value->size()))
					return fail(Errc::decode, "invalid display text");
				if (query == Query::labels && (!value || value->empty())) continue;
				out.items.push_back({child, at, std::move(instance), std::move(value), terminated});
			}
		}
		scan.children = visited.size();
		scan.ms = elapsed(start);
		return out;
	}

	Result<Objects> Reader::objects(Movie const& movie, unsigned text_limit, unsigned limit) const
	{
		return text_objects(*this, movie, Query::objects, text_limit, limit);
	}
} // namespace retinue::warframe::ui
