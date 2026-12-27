module;
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module retinue.wfgui.collection.catalog;
export import retinue.wfgui.shell.navigation;
export import retinue.wfgui.domain.preferences;

export namespace retinue::wfgui
{
	enum class Facet
	{
		prime,
		mastered,
		owned,
		vaulted,
		ready,
		mastery,
		ingredient,
		favorite,
		shards,
		incarnon,
		duplicates,
		complete,
		parts,
		equipment,
		copies,
		equipped,
		maxed,
		count
	};
	enum class Sort
	{
		name,
		amount,
		platinum,
		ducats,
		missing,
		platinum_gain,
		ducat_gain,
		completion,
		ratio,
		rank
	};
	constexpr bool ranked_tab(unsigned category)
	{
		return category == 2 || category == 3;
	}
	inline constexpr std::array<std::string_view, 5> tiers = {
		"Any tier", "Intact", "Exceptional", "Flawless", "Radiant"};
	struct Ordering
	{
		Sort sort;
		std::string_view label;
	};
	std::span<Ordering const> orderings(Page, unsigned category = 0);
	enum class Method
	{
		easy,
		relics,
		platinum
	};

	struct Filter
	{
		std::string search;
		unsigned category{};
		std::array<std::optional<bool>, unsigned(Facet::count)> options{};
		Method method{};
		Sort sort{};
		bool descending{};
		unsigned tier{};
		bool favorites_first{};
		Ordering ordering(Page) const;
		bool operator==(Filter const&) const = default;
	};

	struct Category
	{
		std::string_view name, icon;
	};
	std::span<Category const> categories(Page);
	std::span<Facet const> facets(Page, unsigned category);

	struct Card
	{
		// The aliasing pointer pins the snapshot that supplied the card. A
		// retained action cannot resolve an index against a replacement page.
		std::shared_ptr<service::Arsenal::Item const> equipment;
		std::shared_ptr<service::Arsenal::Stack const> stack;
		std::shared_ptr<service::UpgradeInventory::Row const> upgrade;
		std::shared_ptr<service::RelicSelection::Row const> relic;
		std::shared_ptr<service::Appraisals::Row const> appraisal;
		std::uint64_t key{};
		std::optional<std::uint64_t> quantity;
		std::optional<std::uint64_t> platinum;
		std::optional<unsigned> ducats;
		std::optional<double> ratio;
		double completion{}, probability{};
		bool favorite{}, observed{};
		std::uint32_t highlighted_rewards{}, favorite_rewards{};
		std::uint32_t highlighted_parts{};
		std::optional<double> refinement_gain;
		bool operator==(Card const&) const = default;
		std::string const& id() const;
		std::string const& name() const;
		std::string const& image() const;
		ItemTarget target() const;
	};
	struct Grade
	{
		std::string_view name;
		std::uint64_t owned;
		std::optional<unsigned> platinum, ducats;
		std::optional<double> platinum_gain{}, ducat_gain{};
	};
	std::vector<Grade> grades(service::RelicSelection::Row const&, bool owned_only);
	struct Progress
	{
		struct Group
		{
			unsigned mastered{}, total{};
		};
		std::array<Group, 3> groups{};
		std::uint64_t experience{}, favored{};
	};
	struct Catalog
	{
		std::shared_ptr<std::vector<Card> const> rows;
		Progress progress;
	};

	Catalog project(
		Page, Filter const&, DesktopState const&, Preferences const&, std::optional<ItemTarget> const& target = {});
} // namespace retinue::wfgui
