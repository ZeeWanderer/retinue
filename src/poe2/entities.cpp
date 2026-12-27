module;

#include <algorithm>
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
		using Bounds = std::array<Address, 2>;
		using Header = std::array<Address, 4>;
		using Words = std::array<Address, 6>;
		struct Node
		{
			Address address;
			Words words;
			unsigned id() const
			{
				return static_cast<unsigned>(words[4]);
			}
			Address entity() const
			{
				return words[5];
			}
		};
	} // namespace

	Result<std::optional<Monster>> Sample::monster(unsigned id, Address entity)
	{
		auto fields = components(entity, false);
		if (!fields) return std::unexpected(fields.error());
		if (fields->contains("NPC") || !fields->contains("Monster")) return std::nullopt;
		auto props = fields->find("ObjectMagicProperties");
		if (props == fields->end()) return fail(Errc::decode, "missing monster properties");
		auto rarity = get<unsigned>(props->second + 0x144);
		if (!rarity || *rarity > 3) return fail(Errc::decode, "invalid monster rarity");
		if (*rarity != 3) return std::nullopt;
		auto pos = fields->find("Positioned");
		if (pos == fields->end()) return fail(Errc::decode, "missing monster position");
		auto state = get<std::uint8_t>(pos->second + 0x1e1);
		if (!state) return std::unexpected(state.error());
		if (*state & 0x7f) return std::nullopt;
		auto life = fields->find("Life"), render = fields->find("Render");
		if (life == fields->end() || render == fields->end()) return fail(Errc::decode, "missing monster fields");
		auto value = get<int>(life->second + 0x1e0);
		if (!value || *value < 0) return fail(Errc::decode, "invalid monster life");
		auto name = string(render->second + 0x160, 512, true);
		if (!name || name->empty()) return fail(Errc::decode, "invalid monster name");
		return Monster{id, entity, std::move(*name), *value};
	}

	Result<Population> Sample::population(Address frame)
	{
		if (!layout.entities) return std::unexpected(layout.entities.error());
		for (auto name : {"NPC", "Monster", "Life", "Render", "ObjectMagicProperties", "Positioned"})
			if (std::ranges::none_of(layout.getters, [name](auto& entry) { return entry.second == name; }))
				return fail(Errc::decode, "missing entity component getters");
		auto at = frame + layout.entities->tree;
		auto bounds = get<Bounds>(at);
		if (!bounds) return std::unexpected(bounds.error());
		auto [tree, count] = *bounds;
		if (!valid(tree) || count > 4096) return fail(Errc::decode, "invalid entity tree size or address");
		auto key = area_key(frame);
		if (!key) return std::unexpected(key.error());
		auto header = get<Header>(tree);
		if (!header || ((*header)[3] & 0xfffe) != 0x100) return fail(Errc::decode, "invalid entity tree sentinel");

		// Iterative in-order traversal verifies ordering across entire subtrees and
		// bounds memory even for a malformed tree consisting of a single chain.
		std::vector<Node> nodes, pending;
		nodes.reserve(count);
		std::set<Address> seen;
		auto next = (*header)[1], parent = tree;
		while (next != tree || !pending.empty())
		{
			if (next != tree)
			{
				if (!valid(next) || seen.size() >= count || !seen.insert(next).second)
					return fail(Errc::decode, "invalid address, cycle or excess entity");
				auto words = get<Words>(next);
				if (!words || ((*words)[3] & 0xfffe) || (*words)[1] != parent || !valid((*words)[5]))
					return fail(Errc::decode, "invalid entity node");
				pending.push_back({next, *words});
				parent = next;
				next = (*words)[0];
				continue;
			}
			auto node = pending.back();
			pending.pop_back();
			auto id = get<unsigned>(node.entity() + layout.entities->id);
			if (!id || *id != node.id() || (!nodes.empty() && nodes.back().id() >= node.id()))
				return fail(Errc::decode, "entity identity or order mismatch");
			nodes.push_back(node);
			parent = node.address;
			next = node.words[2];
		}
		if (nodes.size() != count || nodes.empty() || nodes.front().address != (*header)[0] ||
			nodes.back().address != (*header)[2])
			return fail(Errc::decode, "inconsistent entity tree bounds");
		auto local = locals(frame);
		if (!local || local->empty() ||
			std::ranges::none_of(nodes, [&](Node const& n) { return n.entity() == local->front(); }))
			return fail(Errc::decode, "local player missing from entity tree");

		Population result{tree, *key, count, {}};
		for (auto& node : nodes)
		{
			if (node.id() & 0xc0000000u) continue;
			auto item = monster(node.id(), node.entity());
			if (!item) return std::unexpected(item.error());
			if (!*item) continue;
			if (result.unique.size() == 128) return fail(Errc::decode, "too many unique monsters");
			result.unique.push_back(std::move(**item));
		}
		// A disappearing node during a read must never be reported as a kill.
		for (auto& node : nodes)
		{
			auto words = get<Words>(node.address);
			auto id = get<unsigned>(node.entity() + layout.entities->id);
			if (!words || *words != node.words || !id || *id != node.id())
				return fail(Errc::decode, "entity tree changed during observation");
		}
		auto range = get<Bounds>(at);
		auto root = get<Header>(tree);
		auto area = area_key(frame);
		auto players = locals(frame);
		if (!range || *range != *bounds || !root || *root != *header || !area || *area != *key || !players ||
			*players != *local)
			return fail(Errc::decode, "entity context changed during observation");
		return result;
	}
} // namespace retinue::poe2::state
