module;

#include <array>
#include <cstdint>
#include <cstring>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

export module retinue.warframe.player;
export import retinue.observation;
export import retinue.warframe.layout;

export namespace retinue::warframe::player
{
	using session::Address;
	using session::Observation;

	struct Job
	{
		std::string recipe;
		std::uint64_t completion_ms;
		std::string target, fingerprint, ingredient;
		bool operator==(Job const&) const = default;
	};
	struct Inventory
	{
		using Stacks = std::map<std::string, unsigned>;
		std::string sync;
		Stacks items, recipes;
		std::map<std::string, Job> pending;
		bool operator==(Inventory const&) const = default;
	};

	struct Alias
	{
		std::string source, canonical;
	};
	struct Pools
	{
		using Items = std::vector<std::string>;
		Items suits, primaries, secondaries, melees;
		Items owned_suits, owned_weapons;
		std::vector<Alias> suit_aliases, weapon_aliases;
	};

	// A coherent registry can have no player during login or teardown.
	Result<std::optional<Inventory>> inventory(Observation&, Address base, layout::Inventory const&);
	Result<Pools> metadata(Observation&, Address base, layout::Equipment const&);
	Result<std::optional<std::uint32_t>> account_seed(Observation&, Address base, layout::Account const&);

	struct Resource
	{
		Address address, vtable, descriptor, holder;
		std::string path;
	};
	struct Equipment
	{
		Resource weapon;
		layout::Weapon fields;
		layout::Accessors access;
		Address data;
		unsigned used, capacity;
		std::vector<Resource> upgrades;
	};
	Result<Equipment> attached(Observation&, Address base, image::Image const&, Address weapon);
} // namespace retinue::warframe::player

namespace retinue::warframe::player
{
	Result<std::string> game_text(Observation&, std::span<char const> slot, unsigned limit = 4096);

	template <class T>
	T field(std::span<char const> row, unsigned offset)
	{
		T value;
		std::memcpy(&value, row.data() + offset, sizeof(T));
		return value;
	}

	struct Range
	{
		Address data;
		std::uint32_t length, capacity;
		bool operator==(Range const&) const = default;
	};
	static_assert(sizeof(Range) == 16);

	struct Table
	{
		Address owner;
		Range range;
		unsigned stride;
		std::vector<char> bytes;
		unsigned size() const
		{
			return range.length / stride;
		}
		std::span<char const> row(unsigned i) const
		{
			return std::span(bytes).subspan(i * stride, stride);
		}
		Status check(Observation& memory) const;
	};

	struct Records
	{
		Observation& memory;
		Address base;
		layout::Resources fields;

		template <typename T = Address>
		Result<T> read(Address start, Address offset = 0) const
		{
			if (!start || offset > UINT64_MAX - start) return fail(Errc::invalid, "invalid resource address");
			return memory.field<T>(start + offset);
		}
		Result<Table> table(Address owner, Address offset, unsigned stride, unsigned limit) const;
		Result<Table> registry(layout::Registry const& layout) const;
		Result<std::string> name(Address descriptor);
		Result<std::string> part(std::uint32_t token);
		Status check() const;

		Address strings{};
		std::unordered_map<std::uint32_t, std::string> tokens;
	};
} // namespace retinue::warframe::player
