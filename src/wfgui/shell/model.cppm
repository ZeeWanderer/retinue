module;
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

export module retinue.wfgui.app:model;
export import :collection;
export import :builds;
export import :alerts;
export import :lookup;
export import :orders;
export import retinue.artwork;
export import retinue.wayland;

export namespace retinue::wfgui
{
	struct Resources
	{
		ui::Fonts fonts;
		std::map<std::string, paint::Asset, std::less<>> icons;
		static Result<Resources> open();
	};

	struct CardTarget
	{
		SavedMember::Mod mod;
		ui::ImageResource art;
		double width;
		std::string slot_polarity{};
		bool operator==(CardTarget const&) const = default;
	};

	struct Menu
	{
		using Subject = std::variant<ItemActions, SortChoice, AlertChoice, FilterSheet, OrderMenuState>;
		Subject subject;
		ui::Rect anchor;
		bool operator==(Menu const&) const = default;
	};

	struct Screen
	{
		static constexpr paint::Extent canvas{640, 460};
		double width{}, height{}, scale = 1, density = 1;
		bool maximized{};
		bool operator==(Screen const&) const = default;
	};

	enum class Difficulty
	{
		all,
		normal,
		steel
	};

	struct BuildSearch
	{
		ui::TextInput editor;
		ui::FocusState<> editing;
	};

	struct Workbench : session::Controller
	{
		Resources const& resources;
		Preferences& prefs;
		session::Artwork* artwork;
		Desktop desktop;
		PlanModel planner;
		BuildSearch equipment_search, discover_search, title_search;
		BuildSearch* build_search();
		ui::HoverState<CardTarget> card;
		wayland::Window* surface{};
		bool closing{};
		ui::Observable<Screen> screen{Screen{}};
		ui::Observable<Navigation> navigation{Navigation{}};
		ui::Observable<std::optional<Menu>> menu{std::nullopt};
		std::optional<ui::Target> menu_target;
		std::optional<unsigned> accepted_choice;
		std::array<CollectionModel, 4> collections;
		std::uint64_t favorites{};
		ui::Observable<std::uint64_t> favorite_revision{0};
		ui::Observable<unsigned> scale;
		ui::Observable<Feed<service::ArtworkUsage>> storage{{}}, thumbnails{{}};
		ui::FocusState<> settingsRefresh;
		ui::Observable<std::shared_ptr<service::ArtworkUsage const>> cleanup{{}};
		ui::Observable<std::uint64_t> layer_bytes{0}, mounted_bytes{0};
		ui::Observable<std::string> offline{""}, banner{""};
		ui::Observable<Feed<service::Arsenal>> arsenal{{}};
		ui::Observable<Feed<service::MasterySummary>> mastery{{}};
		ui::Observable<unsigned> pending_prices{0};
		ui::Observable<Feed<service::UpgradeInventory>> upgrades{{}};
		ui::Observable<Feed<service::Appraisals>> appraisals{{}};
		ui::Observable<Feed<service::RelicSelection>> relics{{}};
		ui::Observable<unsigned> squad_size{4};
		ui::Observable<Feed<service::Calendar>> calendar{{}};
		ui::Observable<Feed<service::Fissures>> fissures{{}};
		ui::Observable<Difficulty> difficulty{Difficulty::all};
		ui::Observable<Feed<service::Notifications>> policy{{}};
		ui::Observable<std::optional<RuleDraft>> rules{std::nullopt};
		ui::Scroll alert_scroll;
		ui::FocusState<std::optional<AlertInvoker>> alertButton;
		ui::FocusState<std::optional<unsigned>> alertFocus;
		ui::Observable<Feed<service::MarketAccount>> account{{}};
		ui::Observable<Feed<OrderItems>> order_items{{}};
		ui::Observable<Feed<service::MarketPresence>> presence{{}};
		ui::Observable<Feed<service::Builds>> groups{{}};
		MarketLookup lookup;
		OrderDesk orders;
		PostForm post;
		ui::Observable<std::shared_ptr<service::ListingInfo const>> book_item{{}};
		ui::Observable<Feed<service::Sale>> book{{}};
		ui::Observable<std::string> email{""}, password{""}, market_error{""};
		ui::Observable<service::MarketVariant> variant{{}};
		ui::Observable<service::OrderSide> book_side{service::OrderSide::sell};
		ui::Observable<bool> market_busy{false}, policy_busy{false};
		std::string website;
		std::uint64_t book_refresh{};
		ui::Observable<unsigned> lot_size{1};
		ui::Scroll activity_scroll, book_scroll, account_scroll, order_edit_scroll, settings_scroll;
		ui::Observable<OrderDraft> draft{OrderDraft{}};
		ui::Observable<std::string> validation{""};
		Workbench(Resources const& r, Preferences& p, session::Artwork* a)
			: resources(r), prefs(p), artwork(a), scale(p.scale())
		{
		}
		void navigate(auto change)
		{
			auto next = navigation();
			change(next);
			if (next.layer() != Layer::menu && menu()) retire_menu();
			if (next.layer() != Layer::modal)
			{
				orders.proposal.set({});
				cleanup.set({});
			}
			if (!next.visible() || next.rail() != Rail::market || next.layer() != Layer::none) lookup.dismiss();
			navigation.set(next);
		}
		CollectionModel& collection(Page page)
		{
			return collections[unsigned(page)];
		}
		void select(Page);
		paint::Extent minimum_size() const;
		wayland::ResizeBorder resize_border() const;
		unsigned displayed_scale() const;
		std::string scale_help() const;
		void resize(paint::Extent, double density, bool maximized);
		void scale_to(unsigned);
		void zoom_out();
		void popup(Menu::Subject, ui::Rect);
		void retire_menu();
		void dismiss_menu();
		std::optional<unsigned> menu_cursor() const;
		void popup(ItemTarget item, ui::Rect box)
		{
			popup(ItemActions{std::move(item)}, box);
		}
		void prices(ItemTarget, service::OrderSide = service::OrderSide::sell, unsigned lot = 1);
		void choose_item(ItemAction);
		void item_key(session::Key const&);
		void reconcile_item(Catalog const&);
		void drops(Family, std::optional<ItemTarget> = {}, bool owned_only = false);
		void select_family(Family);
		void toggle_favorite(std::string);
		bool favorite(std::string_view id) const;
		bool editor_key(ui::TextInput const&, session::Key const&) override;
		void submit_lookup();
		void whisper(std::string const&);
		void open_market(std::string_view slug);
		void set_book_side(service::OrderSide);
		void set_lot(unsigned);
		void refresh();
		void refresh_storage();
		void review_cleanup(std::shared_ptr<service::ArtworkUsage const> const&);
		void confirm_cleanup();
		void clear_layers();
		bool update(service::MarketRequest);
		void start_order(service::OrderSide);
		void order_menu(OrderField, ui::Rect);
		void order_key(session::Key const&);
		void order_choice(unsigned);
		void quick_change(service::MarketOrder, bool add);
		void review_orders(OrderAction);
		void confirm_orders();
		void continue_orders(DesktopState const&);
		void edit(service::MarketOrder, Intent, std::string title);
		void submit();
		void notifications(service::Mode, Rules = {});
		bool capture_keyboard() const override;
		bool alert_open() const;
		void open_sort(Page, ui::Rect);
		void choose_sort(SortChoice, Sort);
		void sort_key(session::Key const&);
		bool filter_available(Facet) const;
		void open_filters(Page, ui::Rect);
		void choose_filter(unsigned);
		void filter_key(session::Key const&);
		void alert_key(session::Key const&);
		void open_alert(ui::Rect, AlertField, unsigned row = 0);
		void choose_alert(unsigned);
		Rules const& rule_rows() const;
		void add_rule();
		void remove_rule(unsigned);
		void apply_rules();
		void reconcile_rules(DesktopState const&);
		Interests demand() const;
		void publish(DesktopState const&);
		void receive(session::Event const&, ui::Interaction const&, bool) override;
		ui::ImageResource image(std::string const&, std::optional<service::ImageSource> = {}) const;
		ui::ViewTree compose();
	};
} // namespace retinue::wfgui
