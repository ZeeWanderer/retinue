module;

#include <cstdint>
#include <deque>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <array>

export module retinue.wf.panels;
export import retinue.wf.screens;
export import retinue.connection;

export namespace retinue::wf
{
	using Recommendations = service::RelicSelection;
	using RewardContext = service::Parts;

	struct RewardSlot
	{
		std::string label, slug;
		bool forma{};
		std::optional<unsigned> ducats;
	};

	using AssetKey = std::string;
	class Relics
	{
		enum class Demand
		{
			none,
			suggestions,
			prices,
			parts,
			part_prices
		};
		Demand demand_{};
		std::optional<Opening> opening_;
		enum class Labels
		{
			settled,
			waiting,
			resolving,
			unidentified,
			timed_out,
			failed
		};
		Labels labels_{};
		Time expires_{}, retry_{}, deadline_{};
		std::string era_;
		std::vector<RewardSlot> slots_;
		std::optional<Recommendations> suggestions_;
		std::optional<RewardContext> context_;
		session::Read query_;
		struct Image
		{
			AssetKey name;
			session::Read query;
			bool refresh{};
		};
		std::array<Image, 3> images_;
		std::deque<AssetKey> needed_;
		std::map<AssetKey, service::ImageObject> art_;
		bool art_failed_{};
		std::uint64_t revision_{}, art_revision_{};
		std::optional<Error> error_;
		void failed(PanelChecks&, Error);
		void artwork(Time, PanelChecks&);
		void advance(Time, PanelChecks&);

	public:
		void observe(ScreenSample const&, Time);
		void settle(Signals&, RelicRecovery&, Time);
		void renewed(Time);
		void tick(Time, PanelChecks&);
		void watch(session::Poll&, std::optional<Time>& until) const;
		void apply(Opening const&, Recommendations, PanelChecks&);
		bool apply(Opening const&, RewardContext, PanelChecks&);
		bool reading() const
		{
			return demand_ == Demand::suggestions || demand_ == Demand::prices;
		}
		bool pending() const;
		bool awaiting_labels() const
		{
			return labels_ == Labels::waiting || (labels_ == Labels::resolving && !error_);
		}
		auto const& era() const
		{
			return era_;
		}
		auto const& opening() const
		{
			return opening_;
		}
		auto const& slots() const
		{
			return slots_;
		}
		Recommendations const* suggestions() const
		{
			return suggestions_ ? &*suggestions_ : nullptr;
		}
		RewardContext const* context() const
		{
			return context_ ? &*context_ : nullptr;
		}
		auto const& art() const
		{
			return art_;
		}
		auto art_revision() const
		{
			return art_revision_;
		}
		auto const& error() const
		{
			return error_;
		}
		auto revision() const
		{
			return revision_;
		}
	};

	struct Badges
	{
		bool owned, mastered, subsumed;
		bool operator==(Badges const&) const = default;
	};
	struct PriceTag
	{
		warframe::ui::Hover hover;
		std::optional<Badges> parent;
		bool listed{};
		std::optional<unsigned> platinum;
		bool loading{};
		bool operator==(PriceTag const&) const = default;
	};

	class Ducats
	{
		struct Price
		{
			std::optional<unsigned> sell;
			bool quoted{};
			Time refresh{}, retry{};
		};
		struct Item
		{
			std::string slug;
			std::optional<Badges> badges;
		};
		using Key = std::pair<std::string, unsigned>;
		std::map<Key, std::optional<Item>> catalog_;
		std::map<std::string, Price> prices_;
		std::deque<std::string> warm_;
		std::optional<PriceTag> tag_;
		std::optional<Time> inventory_;
		Time last_inventory_{}, hovered_{}, observed_until_{};
		bool open_{}, current_catalog_{};
		session::Read query_;
		std::string requested_;
		std::uint64_t revision_{};
		Item const* selected() const;
		void update(std::optional<warframe::ui::Hover> const&, Time);
		void check_match(PanelChecks&, bool confirmed) const;
		Status accept(service::Answer const&, Time);
		void finish(Status, Time, PanelChecks&);

	public:
		void observe(ScreenSample const&, Time, PanelChecks&);
		void disconnected();
		void watch(session::Poll&, std::optional<Time>& until) const;
		void tick(Time, PanelChecks&);
		std::optional<service::Operation> next(Time);
		void receive(service::Answer const&, Time, PanelChecks&);
		auto const& tag() const
		{
			return tag_;
		}
		auto revision() const
		{
			return revision_;
		}
	};
} // namespace retinue::wf
