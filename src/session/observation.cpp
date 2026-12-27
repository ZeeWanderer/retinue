module;

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <expected>
#include <fcntl.h>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

module retinue.observation;

namespace retinue::session
{
	namespace
	{
		std::string_view token(std::string_view& s, char delimiter)
		{
			auto n = s.find(delimiter);
			auto value = s.substr(0, n);
			s.remove_prefix(n == s.npos ? s.size() : n + 1);
			return value;
		}

		bool hex(std::string_view s, Address& value)
		{
			auto end = s.data() + s.size();
			auto [last, error] = std::from_chars(s.data(), end, value, 16);
			return last == end && error == std::errc{};
		}
	} // namespace

	Status Observation::parse()
	{
		std::string_view all = maps_;
		while (!all.empty())
		{
			auto row = token(all, '\n');
			if (row.empty()) continue;
			Mapping region;
			if (mappings_.size() >= 262144 || !hex(token(row, '-'), region.begin) ||
				!hex(token(row, ' '), region.end) || region.end <= region.begin ||
				(!mappings_.empty() && region.begin < mappings_.back().end))
				return fail(Errc::decode, "invalid or overlapping memory mappings");
			auto next = [&]()
			{
				while (row.starts_with(' ')) row.remove_prefix(1);
				return token(row, ' ');
			};
			region.permissions = next();
			if (region.permissions.size() != 4 || next().empty() || next().empty() || next().empty())
				return fail(Errc::decode, "invalid memory mapping");
			while (row.starts_with(' ')) row.remove_prefix(1);
			region.path = row;
			mappings_.push_back(std::move(region));
		}
		if (mappings_.empty()) return fail(Errc::decode, "missing process mappings");
		return {};
	}

	Result<Observation> Observation::live(Loaded const& image, Limits limits)
	{
		std::string prefix = "/proc/" + std::to_string(image.process.pid) + "/";
		Fd maps(::open((prefix + "maps").c_str(), O_RDONLY | O_CLOEXEC));
		if (maps.get() < 0) return fail(Errc::io, "open game mappings", errno);
		std::string lines;
		std::array<char, 65536> raw;
		for (;;)
		{
			auto n = ::read(maps.get(), raw.data(), raw.size());
			if (n < 0 && errno == EINTR) continue;
			if (n < 0) return fail(Errc::io, "read game mappings", errno);
			if (!n) break;
			if (lines.size() + n > 32u << 20) return fail(Errc::invalid, "excessive game mappings");
			lines.append(raw.data(), n);
		}
		Observation out(std::move(lines));
		out.live_ = image;
		out.memory_ = Fd(::open((prefix + "mem").c_str(), O_RDONLY | O_CLOEXEC));
		if (out.memory_.get() < 0) return fail(Errc::io, "open game for read-only observation", errno);
		if (auto status = out.parse(); !status) return std::unexpected(status.error());
		if (!out.current() || !out.readable(image.base, 1))
			return fail(Errc::invalid, "game changed before observation");
		out.limits_ = limits;
		out.start_ = Clock::now();
		return out;
	}

	Result<Observation> Observation::replay(std::string maps, Capture capture, Limits limits)
	{
		Observation out(std::move(maps));
		if (auto status = out.parse(); !status) return std::unexpected(status.error());
		std::ranges::sort(capture.blocks, {}, &Block::address);
		Address end = 0;
		for (auto b : capture.blocks)
		{
			if (!b.size || b.address < end || b.offset > capture.data.size() ||
				b.size > capture.data.size() - b.offset || !out.readable(b.address, b.size))
				return fail(Errc::invalid, "invalid or overlapping capture ranges");
			end = b.address + b.size;
		}
		out.capture_ = std::move(capture);
		out.limits_ = limits;
		out.start_ = Clock::now();
		return out;
	}

	bool Observation::current() const
	{
		if (!live_) return true;
		auto now = identify(live_->process.pid);
		return now && *now == live_->process;
	}

	Mapping const* Observation::mapping(Address address, std::size_t count) const
	{
		auto p = std::ranges::upper_bound(mappings_, address, {}, &Mapping::begin);
		if (p == mappings_.begin()) return nullptr;
		--p;
		return address < p->end && count <= p->end - address ? &*p : nullptr;
	}

	bool Observation::readable(Address address, std::size_t count) const
	{
		auto first = mapping(address, 1);
		if (!first || !first->readable()) return false;
		// A recorded interval may span adjacent mappings of the same backing.
		auto current = first;
		while (count > current->end - address)
		{
			auto next = current + 1;
			if (next == mappings_.data() + mappings_.size() || next->begin != current->end ||
				next->permissions != first->permissions || next->path != first->path)
				return false;
			current = next;
		}
		return true;
	}

	std::size_t Observation::available(Address address, std::size_t limit) const
	{
		auto region = mapping(address, 1);
		if (!region || !region->readable()) return 0;
		auto count = std::min(limit, region->end - address);
		if (live_) return count;
		auto& ranges = capture_.blocks;
		auto next = std::ranges::upper_bound(ranges, address, {}, &Block::address);
		if (next == ranges.begin()) return 0;
		auto end = (next - 1)->address + (next - 1)->size;
		if (end <= address) return 0;
		while (end - address < count && next != ranges.end() && next->address == end) end += (next++)->size;
		return std::min(count, end - address);
	}

	Status Observation::replay_bytes(Address address, std::span<char> bytes) const
	{
		auto& blocks = capture_.blocks;
		auto it = std::ranges::upper_bound(blocks, address, {}, &Block::address);
		if (it == blocks.begin()) return fail(Errc::io, "missing captured field");
		--it;
		while (!bytes.empty())
		{
			if (it == blocks.end() || address < it->address || address - it->address >= it->size)
				return fail(Errc::io, "missing captured bytes");
			auto within = address - it->address;
			auto n = std::min(bytes.size(), it->size - within);
			std::memcpy(bytes.data(), capture_.data.data() + it->offset + within, n);
			address += n;
			bytes = bytes.subspan(n);
			++it;
		}
		return {};
	}

	Status Observation::retain(Address address, std::span<char const> bytes)
	{
		auto& ranges = recorded_.blocks;
		while (!bytes.empty())
		{
			auto it = recording_.upper_bound(address);
			if (it != recording_.begin())
			{
				auto block = ranges[std::prev(it)->second];
				auto offset = address - block.address;
				if (offset < block.size)
				{
					auto n = std::min(bytes.size(), block.size - offset);
					if (std::memcmp(recorded_.data.data() + block.offset + offset, bytes.data(), n))
					{
						recorded_.truncated = true;
						return fail(Errc::invalid, "observed bytes changed during recording");
					}
					address += n;
					bytes = bytes.subspan(n);
					continue;
				}
			}
			auto n = it == recording_.end() ? bytes.size() : std::min(bytes.size(), it->first - address);
			if (ranges.size() == limits_.blocks || n > (32u << 20) - recorded_.data.size())
			{
				recorded_.truncated = true;
				return fail(Errc::invalid, "capture storage limit exceeded");
			}
			recording_.emplace_hint(it, address, ranges.size());
			ranges.push_back({address, recorded_.data.size(), n});
			recorded_.data.append(bytes.data(), n);
			address += n;
			bytes = bytes.subspan(n);
		}
		return {};
	}

	Status Observation::verify_recording()
	{
		if (!limits_.blocks || recorded_.truncated || recorded_.blocks.empty())
			return fail(Errc::invalid, "no complete observation to verify");
		if (!live_) return {};
		// Revisit leaves before their owners. read() compares already retained
		// bytes in place, so no second snapshot or list of checks is needed.
		std::array<char, 16384> scratch;
		for (std::size_t i = recorded_.blocks.size(); i; --i)
		{
			auto block = recorded_.blocks[i - 1];
			for (std::size_t off = 0; off < block.size; off += scratch.size())
			{
				auto bytes = std::span(scratch).first(std::min(scratch.size(), block.size - off));
				if (auto ok = read(block.address + off, bytes); !ok) return ok;
			}
		}
		if (!current()) return fail(Errc::invalid, "game exited during observation");
		return {};
	}

	Status Observation::read(Address address, std::span<char> bytes)
	{
		if (bytes.empty()) return {};
		if (!readable(address, bytes.size())) return fail(Errc::invalid, "unmapped game field");
		if (limits_.cancel.stop_requested()) return fail(Errc::cancelled, "observation cancelled");
		if (bytes.size() > limits_.bytes - used_ || Clock::now() - start_ >= limits_.duration)
		{
			if (limits_.blocks) recorded_.truncated = true;
			return fail(Errc::cancelled, "observation budget exhausted");
		}
		used_ += bytes.size();
		if (!live_)
		{
			auto result = replay_bytes(address, bytes);
			if (!result || !limits_.blocks) return result;
			return retain(address, bytes);
		}
		if (address > INT64_MAX || bytes.size() > INT64_MAX - address)
			return fail(Errc::invalid, "invalid field range");
		auto rest = bytes;
		while (!rest.empty())
		{
			auto n = ::pread(memory_.get(), rest.data(), rest.size(), address + bytes.size() - rest.size());
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "read game field", n < 0 ? errno : 0);
			rest = rest.subspan(n);
		}
		return limits_.blocks ? retain(address, bytes) : Status{};
	}
} // namespace retinue::session
