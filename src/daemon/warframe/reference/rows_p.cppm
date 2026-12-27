module;
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.reference:rows_p;
import retinue.compute;
import retinue.operations;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.catalog;

namespace retinue::service::reference
{
	struct Entry
	{
		struct Attribute
		{
			unsigned column;
			std::variant<double, std::uint64_t, std::string> value;
		};
		std::vector<Attribute> attributes;
		std::string id, name, category, description;
		std::span<std::string const> files;
		bool secret, excluded;
		std::optional<std::uint64_t> mastery;
	};
	struct Part
	{
		std::string_view key;
		std::string filename;
		std::uint64_t revision;
		std::vector<Entry> entries;
	};
	struct Catalog
	{
		std::uint64_t revision;
		std::vector<std::shared_ptr<Part const>> parts;
		std::vector<Entry const*> all, visible;
		struct Combined
		{
			Entry row;
			std::vector<std::string> sources;
		};
		std::map<std::size_t, Combined> combined;
	};
	struct Enemy
	{
		std::string id, name, faction, resistances, description;
		std::optional<double> health, shield, armor;
		std::uint64_t drops{};
	};
	struct Drop
	{
		std::string item, rarity, table;
		double chance;
		unsigned enemy;
	};
	struct EnemyIndex
	{
		std::uint64_t revision;
		std::string version;
		std::vector<Enemy> enemies;
		std::vector<Drop> drops;
	};

	using Codex = std::shared_ptr<Catalog const>;
	using EnemyPin = std::shared_ptr<EnemyIndex const>;
	using Partition = std::shared_ptr<Part const>;
	std::vector<ExportFile> default_files(bool items);
	std::vector<ExportFile> selection(LocalCatalog const&, bool items);
	Result<Partition> decode_part(
		compute::Team&, std::string_view, std::string_view filename, std::string const&, bool items, bool managed);
	Result<Codex> merge(compute::Team&, compute::Reads<Partition>, bool items);
	compute::Product<Codex> local_catalog(compute::Graph&, ReadDataset const&);
	compute::Product<EnemyPin> local_enemies(compute::Graph&, LocalCatalog const&);
	compute::Product<ModPin> local_mods(compute::Graph&, LocalCatalog const&);
	Result<EnemyPin> decode_enemies(compute::Team&, std::string const&, std::optional<std::string_view> release);
	compute::Product<Codex> catalog(
		compute::Graph&, PublicExports&, bool items, LocalCatalog const* selection = nullptr);
	Result<EnemyPin> decode(compute::Team&, VerifiedFile const&);
	Answer page(compute::Team&, ReadDataset const&, std::uint64_t, Catalog const&);
	Answer page(compute::Team&, ReadDataset const&, std::uint64_t, EnemyIndex const&);
	Answer page(compute::Team&, ReadDataset const&, std::uint64_t, ModIndex const&, ModIndex const* details = nullptr);

	using Json = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
	Json parse(std::string const& bytes)
	{
		return {yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free};
	}

	std::string text(yyjson_val* row, char const* key)
	{
		auto* value = yyjson_obj_get(row, key);
		if (!yyjson_is_str(value) || yyjson_get_len(value) > 4096) return {};
		std::string_view str(yyjson_get_str(value), yyjson_get_len(value));
		return str.contains('\0') ? std::string{} : std::string(str);
	}
} // namespace retinue::service::reference
