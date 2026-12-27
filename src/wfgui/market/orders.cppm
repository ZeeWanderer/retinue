module;
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

export module retinue.wfgui.app:orders;
export import retinue.wfgui.shell.navigation;
export import retinue.surface;

export namespace retinue::wfgui
{
	enum class Intent
	{
		save,
		remove,
		close
	};
	std::string order_detail(service::MarketOrder const&);
	ItemTarget order_target(service::MarketOrder const&, OrderItems const*);
	bool can_list(service::ListingInfo const&, service::MarketVariant const&);

	struct PostForm
	{
		struct Submission
		{
			std::string identity, title;
			service::MarketOrder terms;
			std::shared_ptr<service::MarketAccount const> before;
		};
		std::optional<Submission> submitted;
		ui::Observable<std::string> issue{""};
		ui::Observable<std::string> price{""}, quantity{"1"};
		bool price_edited{}, quantity_edited{};

		void reset(unsigned lot);
		void reconcile(DesktopState const&);
		void suggest(service::PublicBook const*, service::OrderSide, unsigned lot);
		ui::Binding<std::string> price_input();
		ui::Binding<std::string> quantity_input();
	};

	struct OrderDraft
	{
		service::MarketOrder order;
		service::Cursor expected;
		std::string owner, title, price, quantity;
		Intent intent{};
		std::optional<service::ListingInfo> item;
		std::string rank, charges, amber, cyan, lot, subtype;
		bool visible{};

		void prepare();
		service::MarketVariant limits() const;
		bool lot_editable() const;
		ui::IntegerSteps quantity_steps() const;
		std::expected<service::MarketOrder, std::string> checked() const;
		bool operator==(OrderDraft const&) const = default;
	};

	enum class OrderField
	{
		side,
		visibility,
		category,
		stock,
		sort,
		presence,
		bulk
	};
	enum class OrderAction
	{
		show,
		hide,
		remove_selected,
		remove_filtered,
		reconcile
	};
	struct OrderMenuState
	{
		OrderField field;
		unsigned highlighted{};
		bool operator==(OrderMenuState const&) const = default;
	};
	struct OrderFilter
	{
		std::string query;
		unsigned side{}, visibility{}, category{}, stock{}, sort{};
		bool descending{};
		bool operator==(OrderFilter const&) const = default;
	};
	struct OrderCard
	{
		service::MarketOrder row;
		ItemTarget target;
		std::optional<std::uint64_t> owned;
		std::uint64_t key;
		bool missing() const
		{
			return row.side == service::OrderSide::sell && owned && *owned < row.quantity;
		}
	};
	using OrderChange = decltype(service::EditOrders::change);
	std::optional<std::uint64_t> order_owned(OrderItems const*, service::MarketOrder const&);
	struct OrderReview
	{
		std::string title;
		std::shared_ptr<service::MarketAccount const> base;
		std::shared_ptr<service::Arsenal const> inventory;
		std::vector<std::string> details;
		std::vector<OrderChange> changes;
		bool reconcile{};
	};
	struct OrderSequence
	{
		std::shared_ptr<OrderReview const> plan;
		std::vector<service::MarketOrder> expected;
		std::size_t sent{};
		std::string receipt;
	};
	struct OrderDesk
	{
		using Selection = std::set<std::string, std::less<>>;
		std::shared_ptr<service::MarketAccount const> owner;
		std::shared_ptr<OrderItems const> items;
		ui::Observable<OrderFilter> filter{OrderFilter{}};
		ui::TextInput search;
		ui::FocusState<> editing;
		ui::Scroll offset;
		ui::Observable<ui::Collection<OrderCard>> cards{{}};
		ui::Observable<Selection> selected{Selection{}};
		ui::Observable<std::shared_ptr<Comparisons const>> comparisons{{}};
		ui::Observable<std::shared_ptr<OrderReview const>> proposal{{}};
		std::optional<OrderSequence> sequence;
		ui::Observable<std::string> progress{""};

		void publish(DesktopState const&);
		void rebuild(bool reset);
		void toggle(std::string const&);
		unsigned current(OrderField) const;
		void choose(OrderField, unsigned);
		ui::Binding<std::string> query();
		std::expected<OrderReview, std::string> review(OrderAction, std::shared_ptr<service::Arsenal const>) const;
	};
	std::vector<std::string_view> const& order_choices(OrderField);
} // namespace retinue::wfgui
