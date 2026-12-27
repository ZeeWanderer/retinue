module;
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <string_view>

export module retinue.datasets;

export namespace retinue::service::query
{
	enum class Kind
	{
		text,
		count,
		number,
		flag,
		integer,
		instant,
		dynamic
	};
	struct Order
	{
		unsigned index;
		bool descending;
	};
	inline constexpr std::string_view syntax =
		"Search text or use field:value (field default), field~substring, =, !=, <, <=, >, >=. "
		"Use quotes for phrases, | for alternatives in a field, parentheses, NOT, AND (also implicit), OR. "
		"Use field=null for missing values or field!=null for known values. "
		"Times accept epoch milliseconds, RFC 3339 or now with an optional offset (ms, s, m, h, d, w). "
		"Examples: era:Lith AND NOT vaulted:true; expiry_ms<now+30m.";
	inline constexpr std::string_view sorting =
		"Up to four comma-separated sort fields. Prefix descending fields with -, e.g. tier,-expiry_ms.";
	enum class Source
	{
		recipes,
		player,
		gear,
		collection,
		market,
		overframe,
		world,
		incidents,
		logs,
		captures,
		diagnostics,
		reference
	};
	enum class Access
	{
		catalog,
		history,
		personal,
		inventory,
		equipment,
		instances
	};
	struct Field
	{
		std::string_view name;
		Kind type;
		bool search{};
		bool nullable{};
		bool selected{true};
		bool substring{}; // The field's default for ':'. Explicit '=' always means equality.
	};
	inline bool document_path(std::string_view key)
	{
		if (key.empty() || key.size() > 256 || key.ends_with('.') || key.contains("..") ||
			key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.$-*") != key.npos)
			return false;
		auto root = key.substr(0, key.find('.'));
		if (!key.contains('.') || (root != "data" && root != "typed" && root != "choices")) return false;
		for (auto at = key.find('*'); at != key.npos; at = key.find('*', at + 1))
			if (key[at - 1] != '.' || (at + 1 < key.size() && key[at + 1] != '.')) return false;
		return true;
	}

	struct Dataset
	{
		std::string_view name;
		Source source;
		Access access;
		std::span<Field const> fields;
		std::string_view section{};
		bool path(std::string_view key) const
		{
			return document_path(key) && field(key.substr(0, key.find('.')));
		}

		bool supports_snapshot() const
		{
			return source == Source::world && name != "teshin";
		}

		std::optional<std::vector<Order>> order(std::string_view spec, bool descending) const;
		std::string_view predicate(std::string_view key) const;
		Field const* field(std::string_view key) const
		{
			for (auto& f : fields)
				if (f.name == key) return &f;
			return nullptr;
		}
	};

	std::span<Dataset const> datasets();
	Dataset const* dataset(std::string_view);
	std::optional<std::uint64_t> timestamp(std::string_view);
	std::string_view name(Kind);
	std::string_view prerequisite(Access);
} // namespace retinue::service::query
