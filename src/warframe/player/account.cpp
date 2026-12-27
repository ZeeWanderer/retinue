module;

#include <Zydis/Zydis.h>
#include <array>
#include <charconv>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

module retinue.warframe.player;
import retinue.x64;

namespace retinue::warframe::player
{
	namespace
	{
		struct Profiles
		{
			Records records;
			layout::Account const& layout;

			bool code(Address at) const
			{
				return at >= records.base && at - records.base >= layout.begin && at - records.base < layout.end;
			}

			// Never search through a separator into an adjacent method table.
			Result<Address> method(Address instance, image::Rva method) const
			{
				auto table = records.read(instance);
				if (!table || !*table) return fail(Errc::decode, "missing profile class");
				auto entries = records.read<std::array<Address, 64>>(*table);
				if (!entries) return std::unexpected(entries.error());
				for (auto at : *entries)
				{
					if (!code(at)) break;
					if (at - records.base == method) return *table;
				}
				return 0;
			}

			Result<unsigned> identity(Address table) const
			{
				auto get = records.read(table, layout.slot);
				if (!get || !code(*get)) return fail(Errc::decode, "invalid profile identity method");
				auto bytes = records.read<std::array<char, 16>>(*get);
				if (!bytes) return std::unexpected(bytes.error());
				std::optional<unsigned> offset;
				bool returned = false;
				auto valid = image::decode(*get - records.base, {bytes->data(), bytes->size()},
					[&](image::Instruction const& op, std::size_t)
					{
						if (offset)
						{
							returned = op.is(ZYDIS_MNEMONIC_RET) && op.op.opcode == 0xc3;
							return false;
						}
						if (!op.is(ZYDIS_MNEMONIC_MOV) || op.reg(0) != ZYDIS_REGISTER_RAX ||
							op.base(1) != ZYDIS_REGISTER_RCX || (op.op.attributes & ZYDIS_ATTRIB_HAS_SEGMENT))
							return false;
						offset = op.displacement(1);
						return offset.has_value();
					});
				if (!valid || !returned || !offset || *offset < 24 || *offset >= 65536 || *offset % 8)
					return fail(Errc::decode, "unsupported profile identity method");
				return *offset;
			}

			Result<std::optional<std::uint32_t>> seed(Address profile, unsigned offset) const
			{
				if (layout.packed)
				{
					using Identifier = std::array<unsigned char, 12>;
					auto id = records.read<Identifier>(profile, offset);
					if (!id) return std::unexpected(id.error());
					if (*id == Identifier{}) return std::nullopt;
					return ((*id)[1] << 16) | ((*id)[2] << 8) | (*id)[3];
				}
				using Slot = std::array<char, 16>;
				auto field = records.read<Slot>(profile, offset);
				if (!field) return std::unexpected(field.error());
				auto id = game_text(records.memory, *field, 256);
				if (!id) return std::unexpected(id.error());
				if (records.read<Slot>(profile, offset) != *field)
					return fail(Errc::invalid, "profile changed during read");
				if (id->empty()) return std::nullopt;
				if (id->size() < 8) return fail(Errc::decode, "short profile identifier");
				std::uint32_t seed{};
				auto [end, error] = std::from_chars(id->data() + 2, id->data() + 8, seed, 16);
				if (error != std::errc{} || end != id->data() + 8)
					return fail(Errc::decode, "invalid profile identifier");
				return seed;
			}
		};
	} // namespace

	Result<std::optional<std::uint32_t>> account_seed(Observation& memory, Address base, layout::Account const& layout)
	{
		Profiles reader{{memory, base, {}, 0, {}}, layout};
		auto& r = reader.records;
		auto registry = r.registry(layout.registry);
		if (!registry) return std::unexpected(registry.error());
		Address manager{}, owner{};
		std::optional<Error> unreadable;
		for (unsigned i = 0; i < registry->size(); ++i)
		{
			auto holder = field<Address>(registry->row(i), 8);
			if (!holder) continue;
			auto candidate = r.read(holder);
			if (!candidate)
			{
				unreadable = candidate.error();
				continue;
			}
			if (!*candidate) continue;
			auto table = reader.method(*candidate, layout.selector);
			if (!table)
			{
				unreadable = table.error();
				continue;
			}
			if (!*table) continue;
			if (manager) return fail(Errc::decode, "ambiguous profile manager");
			manager = *candidate;
			owner = holder;
		}
		if (!manager)
		{
			if (unreadable) return std::unexpected(*unreadable);
			if (auto ok = registry->check(memory); !ok) return std::unexpected(ok.error());
			return std::nullopt;
		}
		auto profiles = r.table(manager, layout.profiles, sizeof(Address), 32);
		if (!profiles) return std::unexpected(profiles.error());
		Address holder{}, profile{};
		unsigned offset{};
		for (unsigned i = 0; i < profiles->size(); ++i)
		{
			auto link = field<Address>(profiles->row(i), 0);
			if (!link) continue;
			auto instance = r.read(link);
			if (!instance) return std::unexpected(instance.error());
			if (!*instance) continue;
			auto table = reader.method(*instance, layout.getter);
			if (!table) return std::unexpected(table.error());
			if (!*table) return fail(Errc::decode, "profile class does not implement the bound method");
			auto identity = reader.identity(*table);
			if (!identity) return std::unexpected(identity.error());
			auto value = r.read(*instance, *identity);
			if (!value) return std::unexpected(value.error());
			if (*value) continue;
			if (profile) return fail(Errc::decode, "ambiguous primary profile");
			holder = link;
			profile = *instance;
			offset = *identity;
		}
		std::optional<std::uint32_t> value;
		if (profile)
		{
			auto seed = reader.seed(profile, layout.preferred);
			if (seed && !*seed) seed = reader.seed(profile, layout.alternate);
			if (!seed) return std::unexpected(seed.error());
			value = *seed;
			if (r.read(holder) != profile || r.read(profile, offset) != 0)
				return fail(Errc::invalid, "profile owner changed during read");
		}
		if (r.read(owner) != manager) return fail(Errc::invalid, "profile manager changed during read");
		if (auto ok = profiles->check(memory); !ok) return std::unexpected(ok.error());
		if (auto ok = registry->check(memory); !ok) return std::unexpected(ok.error());
		if (!memory.current()) return fail(Errc::invalid, "game exited during profile read");
		return value;
	}
} // namespace retinue::warframe::player
