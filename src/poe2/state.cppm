module;

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.poe2.state;
export import retinue.poe2.model;
export import retinue.poe2.layout;
export import retinue.observation;

export namespace retinue::poe2::state
{
	using session::Address;

	constexpr session::Limits limits(bool record)
	{
		return {std::chrono::milliseconds(500), 1u << 20, record ? 16384u : 0u};
	}
	Result<Snapshot> observe(session::Observation&, Address image_base, Layout const&);
} // namespace retinue::poe2::state

namespace retinue::poe2::state
{
	using Components = std::map<std::string_view, Address, std::less<>>;
	using Accessors = std::array<std::string_view, 15>;

	struct Sample
	{
		session::Observation& memory;
		Address base;
		Layout const& layout;
		std::map<Address, Accessors> tables;
		std::optional<unsigned> slot;

		template <typename T>
		Result<T> get(Address address)
		{
			return memory.field<T>(address);
		}
		bool valid(Address value) const;
		Result<Address> pointer(Address address);
		Result<std::vector<Address>> pointers(Address address, unsigned limit);
		Result<std::string> terminated(Address address);
		Result<std::string> string(Address object, unsigned max_bytes, bool allow_empty = false);
		std::string_view accessor(Address address) const;
		Result<Components> components(Address entity, bool local);
		Result<std::vector<Address>> locals(Address frame);
		Result<Character> player(Address frame, Snapshot& out);
		Result<Zone> zone(Address frame);
		Result<unsigned> area_key(Address frame);
		Result<int> gold(Address frame);
		Status panels(Snapshot& out);
		Result<Party> party(Address frame, Character const* local);
		Result<Population> population(Address frame);
		Result<std::optional<Monster>> monster(unsigned id, Address entity);
	};

	template <class T>
	std::optional<T> optional_field(Snapshot& out, std::string_view field, Result<T> result)
	{
		if (result) return std::move(*result);
		out.issues.push_back({field, result.error().operation});
		return {};
	}
} // namespace retinue::poe2::state
