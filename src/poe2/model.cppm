module;
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.poe2.model;

export namespace retinue::poe2::state
{
	struct Character
	{
		std::string name;
		std::optional<std::string> profession;
		unsigned level;
		std::optional<std::uint32_t> experience;
		std::optional<int> gold, life;
		bool operator==(Character const&) const = default;
	};
	struct Zone
	{
		std::string name;
		bool town;
		unsigned key;
		bool operator==(Zone const&) const = default;
	};
	struct Identity
	{
		std::string character, account, league;
		bool operator==(Identity const&) const = default;
	};
	struct Member
	{
		std::string character, account;
		std::optional<std::string> league;
		std::optional<unsigned> profession, level;
		bool operator==(Member const&) const = default;
	};
	struct Party
	{
		std::optional<Identity> local;
		std::vector<Member> members;
		bool operator==(Party const&) const = default;
	};
	struct Monster
	{
		unsigned id;
		std::uint64_t address;
		std::string name;
		int life;
		bool operator==(Monster const&) const = default;
	};
	struct Population
	{
		std::uint64_t tree;
		unsigned area;
		std::size_t count;
		std::vector<Monster> unique;
		bool operator==(Population const&) const = default;
	};
	struct Issue
	{
		std::string field, reason;
		Issue(std::string_view key, std::string_view detail) : field(key), reason(detail) {}
		bool operator==(Issue const&) const = default;
	};
	struct Snapshot
	{
		std::string scene;
		std::vector<std::string> states;
		std::optional<Character> player;
		std::optional<Zone> area;
		std::map<std::string, std::optional<bool>, std::less<>> panels;
		std::optional<Party> social;
		std::optional<Population> entities;
		std::vector<Issue> issues;
		bool operator==(Snapshot const&) const = default;
	};

	inline bool outside_world(Snapshot const& s)
	{
		return s.scene == "login" || s.scene == "select_character";
	}

	inline bool changed_character(std::string_view name, std::optional<Identity> const& identity, Snapshot const& s)
	{
		if (outside_world(s)) return !name.empty() || identity.has_value();
		return (s.player && !name.empty() && s.player->name != name) ||
		       (s.social && s.social->local && identity && *s.social->local != *identity);
	}

#include "poe2_xp.inc"

	constexpr bool valid_experience(unsigned level, std::uint32_t xp)
	{
		if (!level || level > experience.size()) return false;
		return xp >= experience[level - 1] &&
		       (level == experience.size() ? xp == experience.back() : xp < experience[level]);
	}
} // namespace retinue::poe2::state
