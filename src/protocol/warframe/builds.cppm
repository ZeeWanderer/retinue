module;
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module retinue.protocol.warframe.builds;
export import retinue.protocol.common;

export namespace retinue::service
{
	struct ReadBuilds
	{
		std::string id, after;
		Cursor applied{};
	};
	enum class BuildEdit
	{
		create = 1,
		rename,
		put_member,
		remove_member,
		options,
		erase,
		baseline
	};
	struct EditBuild
	{
		std::string identity, id;
		std::uint64_t revision;
		BuildEdit kind;
		std::string name, definition, member, document;
		std::string initial_baseline{};
	};
	struct Builds
	{
		struct Group
		{
			std::string id;
			std::uint64_t revision;
			std::string name, definition;
			unsigned members;
			std::string document;
			std::uint64_t plan_stamp{};
		};
		std::vector<Group> groups;
		std::string next{};
		Cursor cursor{};
	};
	struct BuildReceipt
	{
		std::string id;
		std::uint64_t revision;
	};

	struct OverframeSession
	{
		enum class Action
		{
			status,
			sign_in,
			sign_out
		};
		Action action{};
		std::uint64_t account{};
	};
	struct OverframeProfile
	{
		std::uint64_t account{};
		std::string name;
		bool operator==(OverframeProfile const&) const = default;
	};
	struct BrowseBuilds
	{
		enum class Scope
		{
			everyone,
			favorites,
			mine
		};
		enum class Order
		{
			score,
			updated,
			least_forma,
			most_forma,
			newest
		};
		std::string definition, title;
		Order order{};
		unsigned offset{}, limit{30};
		Scope scope{};
		std::uint64_t account{};
	};
	struct PreviewBuild
	{
		std::uint64_t id;
		std::uint64_t account{};
	};
	struct SourceBuilds
	{
		struct Entry
		{
			std::uint64_t id;
			std::string definition, title, author, updated;
			std::int64_t score;
			unsigned forma;
			std::string created{};
		};
		unsigned total{};
		std::vector<Entry> rows;
		std::string fingerprint, member_id, member;
	};
	struct FormaLoadout
	{
		struct Slot
		{
			std::string id, role, polarity;
			bool swap_locked{};
		};
		struct Mod
		{
			std::string slot, polarity;
			std::optional<unsigned> drain;
			bool fixed{};
			std::vector<std::string> elements;
			std::string name;
			std::optional<unsigned> rank;
		};
		struct Arcane
		{
			std::string name;
			std::optional<unsigned> rank;
		};
		struct Member
		{
			std::string id;
			std::vector<Mod> mods;
			std::vector<Arcane> arcanes;
			std::vector<std::string> elemental_order, ability_override;
			std::string title;
		};
		std::string item;
		unsigned capacity{};
		std::vector<Slot> slots;
		std::vector<Member> members;
		bool needs_unlock{}, allow_omni{}, allow_umbral{}, prefer_omni{};
		std::optional<unsigned> max_cost;
	};
	struct ReadPlan
	{
		BuildReceipt group;
		std::uint64_t stamp{};
	};
	struct PlanBuild
	{
		std::variant<BuildReceipt, FormaLoadout, ReadPlan> input;
	};
	struct FormaPlan
	{
		enum class Status
		{
			optimal = 1,
			feasible,
			impossible,
			limit,
			incomplete
		};
		enum class Basis
		{
			authored,
			snapshot,
			owned
		};
		struct Change
		{
			std::string slot, swap_with, polarity;
		};
		struct Assignment
		{
			std::string source, slot, polarity;
			unsigned drain;
			std::string name;
			std::optional<unsigned> rank;
		};
		struct Slot
		{
			std::string id, before, after;
		};
		struct Fit
		{
			std::string member;
			unsigned capacity, used;
			std::vector<Assignment> assignments;
			std::vector<FormaLoadout::Arcane> arcanes;
			std::vector<std::string> ability_override;
			std::string title;
		};
		std::optional<BuildReceipt> saved;
		Status status{Status::incomplete};
		std::string detail;
		unsigned cost{};
		std::vector<Change> operations;
		std::vector<Fit> builds;
		std::vector<Slot> slots;
		std::string item;
		std::vector<std::string> warnings;
		std::uint64_t plan_stamp{};
		Basis basis{};
		std::string target{};
	};
} // namespace retinue::service
