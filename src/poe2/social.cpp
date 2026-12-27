module;

#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.state;

namespace retinue::poe2::state
{
	namespace
	{
		using Range = std::array<Address, 3>;

		Result<Range> records(Sample& s, Address at, unsigned stride, unsigned limit)
		{
			auto range = s.get<Range>(at);
			if (!range || *range == Range{}) return range;
			auto [begin, end, capacity] = *range;
			if (!stride || !s.valid(begin) || end < begin || capacity < end || end - begin > stride * limit ||
				capacity - begin > stride * limit * 2 || (end - begin) % stride || (capacity - begin) % stride)
				return fail(Errc::decode, "invalid social record range");
			return range;
		}
	} // namespace

	Result<Party> Sample::party(Address frame, Character const* local)
	{
		if (!layout.social) return std::unexpected(layout.social.error());
		auto const& binding = *layout.social;
		auto server = pointer(frame + binding.server);
		if (!server) return std::unexpected(server.error());
		auto group = records(*this, *server + binding.party, 0x50, 64);
		if (!group) return std::unexpected(group.error());
		auto roster = records(*this, *server + binding.records, binding.stride, 0x512);
		if (!roster) return std::unexpected(roster.error());

		Party result;
		std::set<std::string> wanted;
		for (auto p = group->front(); p < (*group)[1]; p += 0x50)
		{
			auto account = string(p + 8, 256, true);
			auto name = string(p + 0x28, 256, true);
			if (!account || account->empty() || !name || name->empty() || !wanted.insert(*name).second)
				return fail(Errc::decode, "invalid or duplicate party member");
			result.members.push_back({std::move(*name), std::move(*account), {}, {}, {}});
		}
		if (local) wanted.insert(local->name);
		std::map<std::string, Member> details;
		for (auto p = roster->front(); p < (*roster)[1]; p += binding.stride)
		{
			auto online = get<std::uint8_t>(p + binding.online);
			if (!online || *online > 1) return fail(Errc::decode, "invalid social online state");
			if (!*online || wanted.empty()) continue;
			auto name = string(p + 0x40, 256, true);
			if (!name) return std::unexpected(name.error());
			if (!wanted.contains(*name)) continue;
			auto account = string(p, 256, true);
			auto league = string(p + 0x60, 256, true);
			auto profession = get<std::uint8_t>(p + binding.online - 2);
			auto level = get<std::uint8_t>(p + binding.online - 1);
			if (!account || account->empty() || !league || !profession || !level || *level < 1 || *level > 100)
				return fail(Errc::decode, "invalid social character identity");
			Member member{*name, std::move(*account), {}, {}, *level};
			if (!league->empty()) member.league = std::move(*league);
			if (*profession != 255) member.profession = *profession;
			if (!details.emplace(*name, std::move(member)).second)
				return fail(Errc::decode, "ambiguous social character identity");
		}
		if (local)
		{
			auto item = details.find(local->name);
			if (item != details.end() && item->second.level == local->level && item->second.league)
				result.local = Identity{local->name, item->second.account, *item->second.league};
		}
		for (auto& member : result.members)
		{
			auto item = details.find(member.character);
			if (item == details.end()) continue;
			if (member.account != item->second.account) return fail(Errc::decode, "party account mismatch");
			member = std::move(item->second);
		}
		auto now = get<Range>(*server + binding.party);
		auto after = get<Range>(*server + binding.records);
		if (!now || *now != *group || !after || *after != *roster ||
			pointer(frame + binding.server).value_or(0) != *server)
			return fail(Errc::decode, "social context changed during observation");
		return result;
	}
} // namespace retinue::poe2::state
