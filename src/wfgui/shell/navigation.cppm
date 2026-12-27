module;
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.wfgui.shell.navigation;
export import retinue.wfgui.domain.session;

export namespace retinue::wfgui
{
	enum class Page
	{
		foundry,
		mastery,
		inventory,
		relics,
		market,
		builds,
		settings
	};
	enum class Rail
	{
		activity,
		market
	};
	enum class Layer
	{
		none,
		menu,
		modal
	};
	enum class Family
	{
		all,
		lith,
		meso,
		neo,
		axi,
		requiem,
		vanguard
	};

	constexpr std::array<std::string_view, 7> family_keys{"all", "lith", "meso", "neo", "axi", "requiem", "vanguard"};

	constexpr std::optional<Family> fissure_family(std::string_view tier)
	{
		auto matches = [tier](std::string_view key)
		{
			if (tier.size() != key.size()) return false;
			for (auto i = 0u; i < tier.size(); ++i)
			{
				char c = tier[i];
				if ((c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) != key[i]) return false;
			}
			return true;
		};
		if (matches("omnia")) return Family::all;
		for (unsigned i = 0; i < family_keys.size(); ++i)
			if (matches(family_keys[i])) return Family(i);
		return {};
	}

	struct ItemTarget
	{
		std::string id, name, slug;
		std::vector<std::string> recipes{};
		service::MarketVariant variant{};
		bool resolve_component{};
		bool operator==(ItemTarget const&) const = default;
	};

	// Page-specific edits and scroll positions live in their page models. These
	// targets describe explicit cross-page jumps, independent of keyboard focus.
	class Navigation
	{
		Page page_{Page::foundry};
		Rail rail_{Rail::activity};
		Layer layer_{};
		bool compact_{}, docked_{true}, left_closed_{}, right_closed_{}, drawer_{};
		Family family_{};
		std::optional<ItemTarget> reward_, listing_, material_;

		void retire_rail()
		{
			drawer_ = false;
		}

	public:
		bool operator==(Navigation const&) const = default;
		Page page() const
		{
			return page_;
		}
		Rail rail() const
		{
			return rail_;
		}
		Layer layer() const
		{
			return layer_;
		}
		Family family() const
		{
			return family_;
		}
		auto const& reward() const
		{
			return reward_;
		}
		auto const& material() const
		{
			return material_;
		}
		auto const& listing() const
		{
			return listing_;
		}
		bool compact() const
		{
			return compact_ || left_closed_;
		}
		auto rail_toggles() const
		{
			return std::pair{left_closed_, right_closed_};
		}
		bool supports_dock() const
		{
			return docked_;
		}
		bool drawer() const
		{
			return drawer_;
		}
		bool visible() const
		{
			return docked_ ? !right_closed_ : drawer_;
		}

		void resize(float logical_width)
		{
			compact_ = logical_width < 720;
			docked_ = logical_width >= 1088;
			if (docked_) drawer_ = false;
			if (!visible()) retire_rail();
		}
		void toggle_left()
		{
			if (!compact_ && layer_ == Layer::none) left_closed_ = !left_closed_;
		}
		void toggle_right()
		{
			if (layer_ != Layer::none) return;
			if (docked_) right_closed_ = !right_closed_;
			else drawer_ = !drawer_;
			if (!visible()) retire_rail();
		}
		void present(Layer layer)
		{
			layer_ = layer;
		}
		bool outside_press()
		{
			if (layer_ == Layer::modal) return true;
			return escape();
		}
		bool escape()
		{
			if (layer_ != Layer::none) layer_ = Layer::none;
			else if (drawer_) retire_rail();
			else return false;
			return true;
		}
		bool select(Page next)
		{
			if (layer_ == Layer::modal) return false;
			layer_ = Layer::none;
			retire_rail();
			page_ = next;
			return true;
		}
		bool show(Rail next)
		{
			if (layer_ == Layer::modal) return false;
			layer_ = Layer::none;
			right_closed_ = false;
			drawer_ = !docked_;
			rail_ = next;
			return true;
		}
		bool prices(ItemTarget item)
		{
			if (!show(Rail::market)) return false;
			listing_ = std::move(item);
			return true;
		}
		bool relics(Family family, std::optional<ItemTarget> reward = {})
		{
			if (!select(Page::relics)) return false;
			family_ = family;
			reward_ = std::move(reward);
			return true;
		}
		bool foundry(std::optional<ItemTarget> material = {})
		{
			if (!select(Page::foundry)) return false;
			material_ = std::move(material);
			return true;
		}
		Interests interests() const
		{
			Interests result{visible() && rail_ == Rail::activity, {}, page_ == Page::builds};
			result.orders = page_ == Page::market;
			result.storage = page_ == Page::settings;
			if (visible() && rail_ == Rail::market)
			{
				auto& demand = result.market.emplace();
				if (listing_ && !listing_->slug.empty()) demand.book.emplace(listing_->slug, listing_->variant);
				else if (listing_ && listing_->resolve_component)
					demand.book.emplace("", listing_->variant, listing_->id);
			}
			if (page_ == Page::relics) result.relic_family.emplace(family_keys[unsigned(family_)]);
			return result;
		}
	};
} // namespace retinue::wfgui
