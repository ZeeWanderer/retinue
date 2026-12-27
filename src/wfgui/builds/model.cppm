module;
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

export module retinue.wfgui.app:builds;
export import retinue.wfgui.domain.session;
export import retinue.surface;
import retinue.session.service;

export namespace retinue::wfgui
{
	enum class PlannerTab
	{
		groups,
		equipment,
		discover
	};
	enum class MemberPage
	{
		current,
		planned,
		statistics
	};
	struct BuildItem
	{
		std::string id, name, category;
		unsigned owned{};
		bool operator==(BuildItem const&) const = default;
	};
	struct SavedMember
	{
		struct Mod
		{
			std::string name, polarity, slot;
			std::optional<unsigned> rank, cost;
			std::optional<unsigned> position;
			std::string item{}, rarity{}, variant{}, image{}, compatibility{}, effects{};
			std::optional<unsigned> limit{};
			bool arcane{};
			service::UpgradeKey key() const
			{
				return {item, rank, arcane};
			}
			bool operator==(Mod const&) const = default;
		};
		std::string id, name;
		std::string notes;
		std::vector<Mod> mods;
		std::string layout{}, author{};
		std::vector<service::GearDetail::Slot> slots{};
		std::vector<std::string> shards{}, abilities{};
		bool player_config{};
	};
	struct SlotRegion
	{
		struct Cell
		{
			SavedMember::Mod mod;
			std::string role, polarity;
			bool locked;
		};
		std::string title;
		std::vector<Cell> cells;
	};
	std::vector<SlotRegion> slot_regions(
		SavedMember const&, std::vector<service::GearDetail::Slot> const&, service::FormaPlan const* plan);
	struct BuildAnalysis
	{
		service::BuildStats result;
		unsigned armor{};
		std::vector<ui::Observable<std::string>> counts;
		BuildAnalysis(service::BuildStats, unsigned armor);
		bool changed(std::string const& target) const;
	};
	struct BuildOptions
	{
		bool preserve{}, omni{}, prefer{}, umbral{};
		std::string budget;
		bool operator==(BuildOptions const&) const = default;
	};
	struct BuildGroup
	{
		service::Builds::Group info;
		std::string baseline, layout;
		unsigned capacity{};
		std::vector<service::GearDetail::Slot> slots;
		std::vector<SavedMember> members;
		BuildOptions options;
	};
	struct Config
	{
		service::ReadGear key;
		std::string name;
		unsigned mods{};
		std::string custom_name;
	};
	std::string copy_label(std::string const& instance, std::string const& custom_name);
	struct ConfigPage
	{
		static constexpr unsigned limit = 20;
		std::vector<Config> rows;
		service::Cursor cursor;
		unsigned offset{}, total{};
	};
	struct PublicPage
	{
		service::SourceBuilds list;
		service::BrowseBuilds query;
	};
	struct PublicDetail
	{
		service::SourceBuilds build;
		SavedMember member;
	};
	struct PlannerBrowse
	{
		ui::Observable<std::string> filter{""}, category{""};
		ui::Observable<BuildItem> item{{}};
		ui::Scroll list, content, detail;
	};
	struct BuildDraft
	{
		service::BuildEdit kind{};
		std::string title, definition, member, document, baseline;
		std::vector<service::Builds::Group> destinations;
	};
	struct PlanModel
	{
		using Order = service::BrowseBuilds::Order;
		using Scope = service::BrowseBuilds::Scope;
		using Session = service::OverframeSession::Action;
		ui::Observable<Scope> scope{Scope::everyone};
		ui::Observable<service::OverframeProfile> profile{{}};
		ui::Observable<std::optional<Session>> connecting{{}};
		ui::Observable<std::string> account_error{""};
		ui::Observable<PlannerTab> tab{PlannerTab::groups};
		PlannerBrowse equipment, discover;
		ui::Observable<bool> all_equipment{false};
		bool picking_item() const
		{
			if (tab() == PlannerTab::equipment) return equipment.item->id.empty();
			return tab() == PlannerTab::discover && !all_equipment() && discover.item->id.empty();
		}
		ui::Observable<std::string> title{""}, error{""}, selected{""}, saved{""};
		ui::Observable<Order> order{Order::score};
		ui::Observable<bool> busy{false}, show_options{false}, use_baseline{true};
		ui::Observable<MemberPage> page{MemberPage::current};
		ui::Observable<std::shared_ptr<BuildGroup const>> group{nullptr};
		ui::Observable<std::shared_ptr<ConfigPage const>> configs{nullptr};
		ui::Observable<std::string> baseline_name{""};
		ui::Observable<std::shared_ptr<service::GearDetail const>> gear{nullptr};
		ui::Observable<std::shared_ptr<SavedMember const>> config{nullptr};
		ui::Observable<std::shared_ptr<PublicPage const>> results{nullptr};
		ui::Observable<std::shared_ptr<PublicDetail const>> preview{nullptr};
		ui::Observable<std::shared_ptr<service::UpgradeCards const>> cards{nullptr};
		SavedMember::Mod decorate(SavedMember::Mod) const;
		ui::Observable<std::shared_ptr<service::FormaPlan const>> plan{nullptr};
		ui::Observable<std::string> plan_issue{""};
		service::FormaPlan::Fit const* fit() const;
		std::vector<service::GearDetail::Slot> const& target_slots() const;
		ui::Observable<std::shared_ptr<BuildAnalysis const>> analysis{nullptr};
		ui::Observable<std::string> armor{"0"};
		ui::Observable<unsigned> scenario{1};
		ui::Observable<BuildOptions> options{{}};
		ui::Observable<std::shared_ptr<BuildDraft const>> draft{nullptr};
		ui::Observable<std::string> name{""}, destination{""};
		ui::Scroll groups, detail, editor;
		ui::Scroll& viewport();
		bool pending() const;
		void show(PlannerTab);
		void browse(PlannerTab, BuildItem);
		void browse_account();
		void back();
		void open(std::string id, std::string member = {});
		void select(std::string member);
		void edit(service::BuildEdit, std::string member = {});
		void add(service::Builds const&, bool baseline = false);
		void submit();
		void save_options();
		bool superseded() const;
		void load_configs(unsigned offset = 0);
		void load_gear(Config const&);
		void search();
		void use_source(Scope);
		void connect(Session);
		void stop_login();
		void refresh();
		void load_page(unsigned offset);
		void inspect(std::uint64_t id);
		void calculate();
		std::optional<service::ReadStats::Role> role() const;
		void display(MemberPage);
		void statistics();
		void watch(session::Poll&) const;
		void advance(Desktop&, Time, bool visible);

	private:
		session::Read request, card_read, identity, plan_read, baseline_read;
		bool checked{};
		void advance_identity(Time, bool visible);
		void forget_private();
		std::shared_ptr<SavedMember const> card_owner;
		void advance_page(Desktop&, Time, bool visible);
		ui::Observable<std::shared_ptr<service::Builds const>> directory{nullptr};
		service::Cursor detail_at{};
		// A direct calculation can arrive before its directory notification.
		std::uint64_t listed_plan{}, wanted_plan{};
		service::Cursor instances_at{};
		bool plan_due{}, restore_planned{}, solving{}, solve_changed{};
		std::vector<service::GearDetail::Slot> owned_slots;
		void invalidate_plan(std::uint64_t stamp);
		void plan_failed(std::string issue);
		void advance_plan(Time);
		void accept_plan(service::FormaPlan, bool local);
		void reconcile();
		bool changed(service::Builds::Group const&, service::Cursor) const;
		std::shared_ptr<SavedMember const> active_member() const;
		bool writing{}, active{};
		std::string current, requested_member;
		std::uint64_t epoch{};
		std::optional<std::uint64_t> requested_build;
		service::BrowseBuilds query;
		unsigned config_offset{};
		service::Cursor equipment_at{}, copies_at{}, config_at{}, baseline_at{};
		std::string baseline_copy;
		std::optional<service::ReadGear> choice;
		void advance_baseline(Time);
		void reconcile_equipment(service::Arsenal const&);
		void accept_configs(service::DatasetPage const&);
		void send(service::Operation, bool desktop = false);
		void cancel();
		void resume();
		void clear_group();
		void clear_analysis();
		void accept(service::BuildStats);
		struct Calculation
		{
			service::ReadStats::Member member;
			unsigned armor;
		};
		std::optional<Calculation> calculation;
	};
} // namespace retinue::wfgui
