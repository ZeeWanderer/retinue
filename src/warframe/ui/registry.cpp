module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <utf8_range.h>

module retinue.warframe.ui;

namespace retinue::warframe::ui
{
	Status validate(Display const& d)
	{
		if (d.name && (*d.name < 0x18 || *d.name > 0x1000 || *d.name % 8))
			return fail(Errc::invalid, "invalid display name offset");
		if (d.children < 32 || d.children > 0x1000 || d.children % 8 || d.label < d.children + 8 || d.label > 0x1000 ||
			d.label % 8 || (d.name && *d.name + 16 > d.children))
			return fail(Errc::invalid, "invalid display storage offsets");
		for (auto value : {d.registry, d.descriptor, d.vtable, d.root.primary, d.root.secondary, d.container.primary,
				 d.container.secondary, d.text.primary, d.text.secondary})
			if (value < 0x1000 || value >= 0xffffff00 || value % 8)
				return fail(Errc::invalid, "invalid recorded display bindings");
		return {};
	}

	bool movie_path(std::string_view path)
	{
		return path.size() < 512 && path.starts_with(movie_prefix) && path.ends_with(".swf") &&
		       utf8_range_IsValid(path.data(), path.size());
	}

	namespace
	{
		std::optional<Movie> decode(std::span<char const> data, Address record, Address label, std::string_view path)
		{
			auto w = load<unsigned>(data, 8), h = load<unsigned>(data, 12);
			auto x = load<float>(data, 24), y = load<float>(data, 28);
			if (w < 640 || h < 360 || w > 16384 || h > 16384 || !(x >= 0.05f && x <= 8 && y >= 0.05f && y <= 8) ||
				w != load<unsigned>(data, 32) || h != load<unsigned>(data, 36) || load(data, 96) != label)
				return {};
			return Movie{std::string(path), record, label, w, h, x, y};
		}

		std::optional<Movie> instance(Observation& m, Address control, Address type, Address table)
		{
			auto handle = m.field<std::array<Address, 2>>(control);
			if (!handle) return {};
			auto address = handle->front();
			auto object = m.field<std::array<Address, 2>>(address);
			if (!object || (*object)[0] != table || (*object)[1] != type) return {};
			auto at = address + instance_offset;
			auto bytes = m.field<std::array<char, 104>>(at);
			if (!bytes) return {};
			auto label = load(*bytes, 96);
			std::array<char, 512> text;
			auto count = m.available(label, text.size());
			if (!count || !m.read(label, std::span(text).first(count))) return {};
			std::string_view view(text.data(), count);
			auto end = view.find('\0');
			if (end == view.npos || !movie_path(view.substr(0, end))) return {};
			return decode(*bytes, at, label, view.substr(0, end));
		}
	} // namespace

	std::optional<Movie> movie(Observation& m, Address at, Address label, std::string_view path)
	{
		auto bytes = m.field<std::array<char, 104>>(at);
		if (!bytes) return {};
		return decode(*bytes, at, label, path);
	}

	Result<Registry> Reader::registry() const
	{
		auto result = scan_registry();
		if (result && result->movies.empty()) return fail(Errc::decode, "no movies in Flash registry");
		return result;
	}

	Result<Registry> Reader::scan_registry() const
	{
		auto start = Clock::now();
		struct Entry
		{
			Address control, type;
		};
		if (!base || base > UINT64_MAX - UINT32_MAX) return fail(Errc::invalid, "missing game image mapping");
		auto at = base + layout.registry;
		auto range = memory.field<Vector>(at);
		if (!range || !range->start || !range->used || range->used % sizeof(Entry) || range->capacity < range->used ||
			range->capacity > (32u << 20))
			return fail(Errc::decode, "invalid Flash registry bounds");
		std::vector<Entry> entries(range->used / sizeof(Entry));
		if (auto ok = memory.read(range->start, {reinterpret_cast<char*>(entries.data()), range->used}); !ok)
			return std::unexpected(ok.error());
		Registry result;
		result.entries = entries.size();
		std::set<Address> seen;
		for (auto entry : entries)
		{
			if (entry.type != base + layout.descriptor || !entry.control) continue;
			++result.candidates;
			if (!seen.insert(entry.control).second) continue;
			auto item = instance(memory, entry.control, entry.type, base + layout.vtable);
			if (item) result.movies.push_back(std::move(*item));
			if (result.movies.size() > 4096 || seen.size() > 65536)
				return fail(Errc::decode, "too many Flash instances");
		}
		auto after = memory.field<Vector>(at);
		if (!after || *after != *range) return fail(Errc::decode, "Flash registry changed during observation");
		if (result.candidates && result.movies.empty())
			return fail(Errc::decode, "no verified movies in Flash registry");
		std::ranges::sort(result.movies, {}, &Movie::record);
		auto duplicates = std::ranges::unique(result.movies, {}, &Movie::record);
		result.movies.erase(duplicates.begin(), duplicates.end());
		result.ms = elapsed(start);
		return result;
	}
} // namespace retinue::warframe::ui
