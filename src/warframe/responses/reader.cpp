module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

module retinue.warframe.responses;

namespace retinue::warframe::responses
{
	namespace
	{
		struct Body
		{
			Address at{};
			bool indirect{};
			bool operator==(Body const&) const = default;
		};

		Result<Body> body(session::Observation& memory, Address base, layout::Http fields)
		{
			auto address = base;
			for (Address offset : {Address(fields.manager), Address(fields.table), Address{}, Address{},
					 Address(fields.item) + fields.body})
			{
				if (address > UINT64_MAX - offset) return fail(Errc::invalid, "invalid response field address");
				auto value = memory.field<Address>(address + offset);
				if (!value) return std::unexpected(value.error());
				if (!*value) return Body{};
				address = *value;
			}
			if (memory.available(address, 8) == 8)
			{
				auto target = memory.field<Address>(address);
				if (!target) return std::unexpected(target.error());
				if (memory.available(*target, 1)) return Body{*target, true};
			}
			return Body{address, false};
		}
	} // namespace

	Result<std::optional<Payload>> Reader::poll(session::Observation& memory)
	{
		auto current = body(memory, base_, layout_);
		if (!current) return std::unexpected(current.error());
		auto start = current->at;
		if (!start)
		{
			previous_ = 0;
			retained_.reset();
			return std::nullopt;
		}

		// Compare in bounded chunks. Only assemble a new string on the first
		// differing chunk, preserving the unchanged prefix from our last value.
		auto same = start == previous_ && retained_ && retained_->indirect == current->indirect;
		std::string_view before = same ? std::string_view(*retained_->bytes) : std::string_view{};
		std::string next;
		std::size_t offset{};
		while (offset < max_body)
		{
			if (offset > UINT64_MAX - start) return fail(Errc::invalid, "response exceeds address range");
			auto n = memory.available(start + offset, std::min(block_.size(), max_body - offset));
			if (!n) return fail(Errc::decode, "unavailable response bytes");
			if (auto ok = memory.read(start + offset, std::span(block_).first(n)); !ok)
				return std::unexpected(ok.error());
			std::string_view part(block_.data(), n);
			auto end = part.find('\0');
			auto bytes = part.substr(0, end);
			if (same && (before.substr(offset, n) != bytes || (end != part.npos && offset + end != before.size())))
			{
				next.assign(before.substr(0, offset));
				same = false;
			}
			if (!same) next.append(bytes);
			if (end == part.npos)
			{
				offset += n;
				continue;
			}
			if (same) return std::nullopt;
			auto check = body(memory, base_, layout_);
			if (!check) return std::unexpected(check.error());
			if (*check != *current) return fail(Errc::invalid, "response moved during observation");
			if (next.empty())
			{
				previous_ = 0;
				retained_.reset();
				return std::nullopt;
			}
			bool inventory = next.contains("LastInventorySync");
			retained_ = Payload{std::make_shared<std::string const>(std::move(next)), current->indirect, inventory};
			previous_ = start;
			return retained_;
		}
		return fail(Errc::decode, "response exceeds read limit");
	}
} // namespace retinue::warframe::responses
