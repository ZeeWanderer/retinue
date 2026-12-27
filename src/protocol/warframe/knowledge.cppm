module;
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

export module retinue.protocol.warframe.knowledge;

export namespace retinue::service
{
	enum class KnowledgeSource
	{
		exports = 1,
		community,
		world,
		nodes,
		languages,
		star_chart,
		trader,
		manifest,
		recipes,
		weapons,
		warframes,
		resources,
		upgrades,
		wfcd
	};
	inline constexpr unsigned max_world_document = 8u << 20;
	struct RefreshKnowledge
	{
		KnowledgeSource source;
		bool export_snapshot{};
	};
	struct EquipmentPools
	{
		struct Alias
		{
			std::string source, canonical;
		};
		std::string build;
		std::vector<std::string> suits, primaries, secondaries, melees, owned_suits, owned_weapons;
		std::vector<Alias> suit_aliases, weapon_aliases;
	};
	struct ReadRotation
	{
		std::string build;
	};
	struct Rotation
	{
		std::string build;
		std::optional<std::uint32_t> seed;
		std::optional<EquipmentPools> pools;
	};
	struct KnowledgeReceipt
	{
		KnowledgeSource source;
		std::string snapshot{};
	};
} // namespace retinue::service
