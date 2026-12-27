module;
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.wfgui.app:collection;
export import retinue.wfgui.collection.catalog;
export import retinue.surface;

export namespace retinue::wfgui
{
	struct Ingredient
	{
		std::string parent;
		unsigned occurrence{};
		std::uint64_t owned{}, blueprints{};
		unsigned required{};
		bool observed{}, relic_drop{}, owned_relic{};
		bool operator==(Ingredient const&) const = default;
	};

	enum class ItemAction
	{
		favorite,
		foundry,
		relics,
		market
	};
	struct ItemActions
	{
		ItemTarget item;
		std::optional<Ingredient> ingredient{};
		ItemAction selected{ItemAction::favorite};
		bool operator==(ItemActions const&) const = default;
		static ItemActions part(Card const&, unsigned index);
		std::vector<ItemAction> choices() const;
		bool marketable() const
		{
			return !item.slug.empty() || item.resolve_component;
		}
		service::OrderSide side() const;
		std::string hint() const;
	};

	struct SortChoice
	{
		Page page;
		unsigned category;
		bool operator==(SortChoice const&) const = default;
	};

	struct FilterSheet
	{
		Page page;
		unsigned category;
		ui::Rect box;
		static constexpr double row = 64, chrome = 88;
		static constexpr unsigned close = 1, first = 2;
		static constexpr unsigned choice(unsigned index, bool positive)
		{
			return first + 2 * index + !positive;
		}
		static constexpr unsigned target(unsigned id)
		{
			return id & ~1u;
		}
		bool operator==(FilterSheet const&) const = default;
	};

	struct CollectionModel
	{
		ui::Observable<Filter> filter{Filter{}};
		ui::Observable<bool> filters{false};
		ui::Observable<unsigned> summary_panel{0};
		ui::Observable<std::shared_ptr<Catalog const>> catalog{nullptr};
		ui::FocusState<> editing, filterButton, sortButton;
		ui::FocusState<std::optional<Sort>> sortFocus;
		ui::TextInput searchEditor;
		ui::FocusState<unsigned> filterFocus;
		ui::Scroll offset, filterScroll;
		ui::ScrollGeometry accepted{};

		void reveal_filter(unsigned id)
		{
			filterFocus.set(id);
			filterScroll.scrollTo(FilterSheet::target(id));
		}

		void find()
		{
			searchEditor.sync(filter.binding<&Filter::search>());
			searchEditor.select_all();
			editing.set(true);
		}
		unsigned active_filters(Page page) const
		{
			unsigned n = 0;
			for (auto facet : facets(page, filter->category)) n += filter->options[unsigned(facet)].has_value();
			return n;
		}

		void edit(auto change)
		{
			auto next = filter();
			change(next);
			if (filter.set(next)) offset.set(0);
		}
		void toggle(Facet facet)
		{
			edit(
				[=](Filter& f)
				{
					auto& value = f.options[unsigned(facet)];
					if (!value) value = true;
					else if (*value) value = false;
					else value.reset();
				});
		}
		void publish(Page page, DesktopState const& data, Preferences const& prefs,
			std::optional<ItemTarget> const& target, std::uint64_t favorites)
		{
			auto relics = page == Page::relics ? data.relics.value : nullptr;
			auto arsenal = page == Page::relics ? nullptr : data.arsenal.value;
			auto upgrades = page == Page::inventory ? data.upgrades.value : nullptr;
			auto revision = page == Page::foundry ? 0 : data.valuation_revision;
			if (catalog() && last_ == filter() && arsenal_ == arsenal && upgrades_ == upgrades && relics_ == relics &&
				valuation_ == revision && target_ == target && favorites_ == favorites)
				return;
			auto next = std::make_shared<Catalog const>(project(page, filter(), data, prefs, target));
			if (target != target_ || last_ != filter()) offset.set(0);
			else if (catalog()) offset.preservePosition(accepted, *catalog()->rows, *next->rows, &Card::key);
			accepted = {};
			last_ = filter();
			arsenal_ = arsenal;
			upgrades_ = upgrades;
			relics_ = relics;
			valuation_ = revision;
			target_ = target;
			favorites_ = favorites;
			catalog.set(std::move(next));
		}
		void unmount()
		{
			editing.set(false);
			offset.release();
			accepted = {};
			catalog.set(nullptr);
			arsenal_.reset();
			upgrades_.reset();
			relics_.reset();
		}

	private:
		Filter last_;
		std::shared_ptr<service::Arsenal const> arsenal_;
		std::shared_ptr<service::UpgradeInventory const> upgrades_;
		std::shared_ptr<service::RelicSelection const> relics_;
		std::optional<ItemTarget> target_;
		std::uint64_t favorites_{}, valuation_{};
	};
} // namespace retinue::wfgui
