module;

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <utf8_range.h>

module retinue.warframe.combat;

namespace retinue::warframe::combat
{
	namespace
	{
		using session::Observation;

		template <class T, unsigned At, std::size_t N>
		T field(std::array<char, N> const& bytes)
		{
			static_assert(At + sizeof(T) <= N);
			T out;
			std::memcpy(&out, bytes.data() + At, sizeof out);
			return out;
		}

		template <unsigned At>
		Result<std::string> text(Observation& memory, Display const& d)
		{
			auto& raw = d.bytes;
			std::string_view value(raw.data() + At, 16);
			std::array<char, 256> external;
			if (static_cast<unsigned char>(value.back()) == 255)
			{
				auto size = field<std::uint32_t, At + 8>(raw) & 0x0fffffff;
				if (size > external.size()) return fail(Errc::decode, "oversized combat label");
				auto bytes = std::span(external).first(size);
				auto ok = memory.read(field<Address, At>(raw), bytes);
				if (!ok) return std::unexpected(ok.error());
				value = {external.data(), size};
			}
			value = value.substr(0, value.find('\0'));
			if (!utf8_range_IsValid(value.data(), value.size()))
				return fail(Errc::decode, "invalid combat label encoding");
			return std::string(value);
		}

		Status decode(Observation& memory, Display& record, unsigned slot, Address at)
		{
			auto& raw = record.bytes;
			if (auto ok = memory.read(at, raw); !ok) return ok;
			auto label = text<0x170>(memory, record);
			if (!label || *label != "TargetHit" + std::to_string(slot) + ".Label")
				return fail(Errc::decode, "damage slot identity changed");
			auto amount = text<0x30>(memory, record);
			if (!amount) return std::unexpected(amount.error());
			auto& v = record.value;
			v.address = at;
			v.sequence = field<std::uint16_t, 0x16c>(raw);
			v.text = std::move(*amount);
			v.anchor = field<Address, 0x160>(raw);
			v.relative = raw[0x63] != 0;
			v.rgb = field<std::uint32_t, 0x40>(raw);
			v.tier = field<std::int32_t, 0x4c>(raw);
			v.flags = {raw[0x48], raw[0x49], raw[0x4a], raw[0x50]};
			record.remaining = field<float, 0x1c>(raw);
			record.retired = raw[0x16e] != 0;
			if (v.sequence >= modulus || !std::isfinite(record.remaining))
				return fail(Errc::decode, "invalid damage sequence or lifetime");
			return {};
		}

		struct Handles
		{
			Address data;
			std::uint32_t bytes, capacity;
			bool valid() const
			{
				return bytes == slots * sizeof(Address) && capacity >= bytes && capacity <= 128 * sizeof(Address) &&
				       capacity % 8 == 0;
			}
			bool operator==(Handles const&) const = default;
		};
		struct Owner
		{
			Address type;
			std::array<char, 32> reserved;
			Address native, flash;
			std::array<char, 0x3a8 - 0x38> unused;
			Handles handles;
		};
		static_assert(sizeof(Owner) == 0x3b8);
	} // namespace

	Result<std::optional<Snapshot>> Pool::sample(Address owner) const
	{
		auto hud = memory.field<Owner>(owner);
		if (!hud) return std::unexpected(hud.error());
		if (hud->type != base + layout.hud) return fail(Errc::decode, "HUD owner type changed");
		auto native = memory.field<Address>(hud->native);
		auto movie = memory.field<Address>(hud->flash);
		if (!native || !movie) return fail(Errc::decode, "missing HUD links");
		if (!*native || !*movie) return fail(Errc::invalid, "combat HUD is inactive");
		if (memory.field<Address>(*movie) != base + layout.flash ||
			memory.field<Address>(*native) != base + layout.native)
			return fail(Errc::decode, "combat HUD classes disagree");
		auto mode = memory.field<Address>(base + layout.mode);
		if (!mode || (*mode != 1 && *mode != 3)) return fail(Errc::decode, "modern damage display required");
		auto counter = memory.field<std::uint16_t>(*native + 0x2d8);
		auto handles = memory.field<Handles>(*native + 0xc30);
		if (!counter || *counter >= modulus || !handles || !handles->valid() || !hud->handles.valid())
			return fail(Errc::decode, "unsupported combat pool bounds or counter");

		using Entries = std::array<Address, slots>;
		auto entries = memory.field<Entries>(hud->handles.data);
		if (!entries || memory.field<Entries>(handles->data) != *entries)
			return fail(Errc::decode, "combat display pools disagree");
		Snapshot snapshot{*native, unsigned(*mode), *counter, {}};
		for (unsigned i = 0; i < slots; ++i)
		{
			auto object = memory.field<Address>((*entries)[i]);
			if (!object) return std::unexpected(object.error());
			auto ok = decode(memory, snapshot.records[i], i + 1, *object);
			if (!ok) return std::unexpected(ok.error());
		}
		if (memory.is_live())
		{
			auto after = memory.field<Owner>(owner);
			auto current = memory.field<Address>(hud->native);
			auto count = memory.field<std::uint16_t>(*native + 0x2d8);
			auto fresh = memory.field<Handles>(*native + 0xc30);
			auto display = memory.field<Address>(base + layout.mode);
			auto flash = memory.field<Address>(hud->flash);
			if (!after || !current || !count || !fresh || !display || !flash || !memory.current())
				return fail(Errc::invalid, "lost combat HUD while sampling");
			if (after->type != hud->type || after->native != hud->native || after->flash != hud->flash ||
				after->handles != hud->handles || *current != *native || *flash != *movie || *count != *counter ||
				*fresh != *handles || *display != *mode)
				return std::nullopt;
		}
		return snapshot;
	}
} // namespace retinue::warframe::combat
