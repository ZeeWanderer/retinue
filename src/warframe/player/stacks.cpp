module;

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

module retinue.warframe.player;

namespace retinue::warframe::player
{
	namespace
	{
		using Id = std::array<unsigned char, 12>;

		Result<Address> profile(Records& r, layout::Inventory const& layout)
		{
			auto index = r.registry(layout.registry);
			if (!index) return std::unexpected(index.error());
			Address result{};
			std::optional<Error> unreadable;
			for (unsigned i = 0; i < index->size(); ++i)
			{
				auto owner = field<Address>(index->row(i), 8);
				if (!owner) continue;
				auto object = r.read(owner);
				if (!object)
				{
					unreadable = object.error();
					continue;
				}
				if (!*object) continue;
				auto type = r.read(*object, r.fields.type);
				if (!type)
				{
					unreadable = type.error();
					continue;
				}
				if (*type != r.base + layout.profile) continue;
				auto back = r.read(*object, r.fields.holder);
				if (!back || *back != owner) return fail(Errc::decode, "invalid inventory profile backlink");
				if (result) return fail(Errc::decode, "ambiguous inventory profile");
				result = *object;
			}
			if (!result && unreadable) return std::unexpected(*unreadable);
			if (auto ok = index->check(r.memory); !ok) return std::unexpected(ok.error());
			return result;
		}

		std::string hex(Id const& id)
		{
			constexpr char digits[] = "0123456789abcdef";
			std::string out;
			out.reserve(2 * id.size());
			for (auto v : id)
			{
				out += digits[v >> 4];
				out += digits[v & 15];
			}
			return out;
		}

		Result<std::string> item(Records& r, Address descriptor)
		{
			auto name = r.name(descriptor);
			if (!name) return std::unexpected(name.error());
			if (!name->starts_with("/Lotus/")) return fail(Errc::decode, "invalid inventory type");
			return name;
		}

		Result<unsigned> quantity(layout::Quantity const& format, Address address, std::span<char const> row)
		{
			using enum layout::QuantityMode;
			auto value = field<std::uint32_t>(row, 12);
			auto reference = field<std::uint32_t>(row, 8);
			auto expected = format.mode == xor_address ? value ^ format.check_mask :
			                format.mode == negated     ? 0u - value :
			                                             value + format.check_mask;
			if (expected != reference || format.shift >= 64 || format.rotation >= 32)
				return fail(Errc::decode, "inconsistent inventory stack");
			auto aligned = std::uint32_t((address + 12) >> format.shift);
			auto rotated = std::rotl(value, format.rotation);
			auto count = (format.mode == xor_address ? rotated ^ aligned : rotated - aligned) ^ format.count_mask;
			if (count > INT32_MAX) return fail(Errc::decode, "negative stack quantity");
			return count;
		}

		Status stacks(Records& r, Table const& data, layout::Quantity const& format, Inventory::Stacks& out)
		{
			for (unsigned i = 0; i < data.size(); ++i)
			{
				auto row = data.row(i);
				auto count = quantity(format, data.range.data + i * data.stride, row);
				if (!count) return std::unexpected(count.error());
				if (!*count) continue;
				auto type = item(r, field<Address>(row, 0));
				if (!type) return std::unexpected(type.error());
				if (!out.emplace(std::move(*type), *count).second)
					return fail(Errc::decode, "duplicate inventory stack");
			}
			return {};
		}

		Status jobs(Records& r, Table const& data, Inventory& result)
		{
			for (unsigned i = 0; i < data.size(); ++i)
			{
				auto row = data.row(i);
				auto id = field<Id>(row, 0);
				if (id == Id{}) return fail(Errc::decode, "missing foundry job identity");
				auto recipe = item(r, field<Address>(row, 0x10));
				if (!recipe) return std::unexpected(recipe.error());
				auto value = game_text(r.memory, row.subspan(0x18, 16));
				if (!value) return std::unexpected(value.error());
				std::uint64_t seconds{};
				auto [end, ec] = std::from_chars(value->data(), value->data() + value->size(), seconds);
				if (ec != std::errc{} || end != value->data() + value->size() || seconds > UINT64_MAX / 1000)
					return fail(Errc::decode, "invalid foundry completion time");
				Job job{std::move(*recipe), seconds * 1000, {}, {}, {}};
				unsigned offset = 0x28;
				for (auto slot : {&job.target, &job.fingerprint, &job.ingredient})
				{
					auto s = game_text(r.memory, row.subspan(offset, 16));
					if (!s) return std::unexpected(s.error());
					*slot = std::move(*s);
					offset += 16;
				}
				if (!result.pending.emplace(hex(id), std::move(job)).second)
					return fail(Errc::decode, "duplicate foundry job");
			}
			return {};
		}
	} // namespace

	Result<std::optional<Inventory>> inventory(Observation& memory, Address base, layout::Inventory const& layout)
	{
		Records r{memory, base, layout.resources, 0, {}};
		auto owner = profile(r, layout);
		if (!owner) return std::unexpected(owner.error());
		if (!*owner) return std::nullopt;
		auto sync = r.read<Id>(*owner, layout.sync);
		if (!sync || *sync == Id{}) return fail(Errc::decode, "inventory not synchronized");
		auto misc = r.table(*owner, layout.misc, 16, 32768);
		auto recipes = r.table(*owner, layout.recipes, 16, 32768);
		auto pending = r.table(*owner, layout.pending, 0x58, 512);
		if (!misc || !recipes || !pending) return fail(Errc::decode, "inventory collection unavailable");
		Inventory result;
		result.sync = hex(*sync);
		if (auto ok = stacks(r, *misc, layout.quantity, result.items); !ok) return std::unexpected(ok.error());
		if (auto ok = stacks(r, *recipes, layout.quantity, result.recipes); !ok) return std::unexpected(ok.error());
		if (auto ok = jobs(r, *pending, result); !ok) return std::unexpected(ok.error());
		for (auto data : {&*misc, &*recipes, &*pending})
			if (auto ok = data->check(memory); !ok) return std::unexpected(ok.error());
		if (memory.is_live() && (profile(r, layout) != *owner || r.read<Id>(*owner, layout.sync) != *sync))
			return fail(Errc::decode, "inventory changed during observation");
		if (auto ok = r.check(); !ok) return std::unexpected(ok.error());
		return result;
	}
} // namespace retinue::warframe::player
