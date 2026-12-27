module;
#include <cstdint>
#include <map>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <uv.h>

export module retinue.daemon.warframe.catalog;
import retinue.compute;
import retinue.daemon.http;
import retinue.daemon.jobs;

export namespace retinue::service
{
	struct AssetNames
	{
		std::map<std::string, std::string, std::less<>> entries;
		std::uint64_t revision{};
		static std::string key(std::string_view);
		void include(compute::Team&, std::string_view bytes, std::string_view partition = {});
		void seal();
	};
	using AssetNamesPin = std::shared_ptr<AssetNames const>;

	struct Definition
	{
		struct Drop
		{
			std::string relic;
			double probability;
		};
		struct Component
		{
			std::string item;
			unsigned required;
			std::string name, image, slug;
			unsigned ducats{};
		};
		std::string id, name, category, type, image, slug;
		std::string aura, stance, exilus;
		std::vector<std::string> polarities;
		std::vector<Component> parts;
		std::vector<Drop> drops;
		std::string reward;
		std::optional<bool> vaulted;
		unsigned mastery{}, ranks{}, ducats{};
		bool masterable{}, prime{}, tradable{};

		unsigned mastery_per_rank() const
		{
			return category == "Warframes" || category == "Archwing" || category == "Pets" || category == "Sentinels" ||
			               type == "K-Drive Component" ?
			           200u :
			           100u;
		}
		std::string component_name(Definition const& part) const
		{
			if (part.category != "Components" || part.name.starts_with(name + " ")) return part.name;
			auto& path = part.id;
			bool standalone = path.contains("/Types/Items/") || path.contains("/Resource/") ||
			                  path.contains("/Resources/") || path.starts_with("/Lotus/Weapons/") ||
			                  path.starts_with("/Lotus/Powersuits/") || part.name.contains("Kavasa Prime");
			if (standalone && part.name != "Blueprint") return part.name;
			return name + " " + part.name;
		}
	};
	struct ItemIndex
	{
		std::uint64_t revision{};
		std::string version;
		std::vector<std::shared_ptr<std::vector<Definition> const>> partitions;
		std::map<std::string_view, Definition const*, std::less<>> definitions;
	};
	using ItemPin = std::shared_ptr<ItemIndex const>;
	struct ModIndex
	{
		struct Mod
		{
			std::string name, polarity, type, rarity, compatibility, image;
			std::optional<int> base;
			std::optional<unsigned> limit;
			std::string variant, description;
			std::vector<std::string> effects;
		};
		std::uint64_t revision{};
		std::string version;
		using Definitions = std::map<std::string, Mod, std::less<>>;
		Definitions entries;
		std::vector<Definitions::value_type const*> source_order;
		std::uint64_t integrity{};
	};
	using ModPin = std::shared_ptr<ModIndex const>;
	Result<ModPin> decode_upgrades(compute::Team&, std::string const&);
	struct VerifiedFile
	{
		std::string version;
		std::shared_ptr<std::string const> bytes;
		std::string integrity;
	};
	struct CatalogIdentity
	{
		std::uint64_t equipment{}, mods{};
		bool operator==(CatalogIdentity const&) const = default;
	};
	class ItemSource
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		ItemSource();
		~ItemSource();
		void start(uv_loop_t&, Jobs&, Http&, std::string directory, std::function<void()> changed = {});
		std::optional<CatalogIdentity> identity() const;
		// Blocking, cache-only proof on cold start.
		static std::optional<CatalogIdentity> cached_identity(std::string const& directory);
		compute::Product<std::string> revalidate(compute::Graph&, bool populate, std::function<void()>);
		compute::Product<VerifiedFile> relics(compute::Graph&);
		compute::Product<VerifiedFile> enemies(compute::Graph&);
		compute::Product<ItemPin> equipment(compute::Graph&);
		compute::Product<ItemPin> names(compute::Graph&);
		compute::Product<AssetNamesPin> cached_names(compute::Graph&);
		compute::Product<ItemPin> reward_names(compute::Graph&);
		compute::Product<ModPin> mod_names(compute::Graph&);
		compute::Product<ModPin> mods(compute::Graph&);
		compute::Product<ModPin> arcanes(compute::Graph&);
		compute::Product<ModPin> mods_if(compute::Graph&, compute::Product<bool>);
		void tick();
		void stop();
	};
} // namespace retinue::service
