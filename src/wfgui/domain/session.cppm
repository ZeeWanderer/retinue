module;
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.wfgui.domain.session;
export import retinue.operations;
export import retinue.loop;
import retinue.compute;

export namespace retinue::wfgui
{

	using Time = session::Poll::Clock::time_point;

	struct BookKey
	{
		std::string slug;
		service::MarketVariant variant;
		std::string component{};
		bool operator==(BookKey const&) const = default;
	};
	struct MarketDemand
	{
		std::string query;
		std::uint64_t submitted{};
		std::optional<BookKey> book;
		std::uint64_t refresh{};
	};
	struct MarketItem
	{
		std::string slug, name, image;
	};
	using OrderItems = std::map<std::string, service::MarketItems::Entry, std::less<>>;
	using Comparisons = std::map<std::string, std::optional<unsigned>, std::less<>>;

	struct Interests
	{
		bool activity{};
		std::optional<std::string> relic_family;
		bool builds{};
		std::optional<MarketDemand> market{};
		unsigned squad_size{4};
		std::optional<service::AppraisalScope> appraisal{};
		bool arcanes{};
		bool orders{};
		bool storage{};
	};

	// The view projection keeps a pin only for the data it actually displays.
	// Pending or failed refreshes leave the previous value available.
	template <class T>
	struct Feed
	{
		std::shared_ptr<T const> value;
		std::string_view error;
		bool loading{};
		bool operator==(Feed const&) const = default;
	};

	struct DesktopState
	{
		std::uint64_t epoch{};
		std::string_view disconnected;
		Feed<service::ArtworkUsage> storage, thumbnails;
		Feed<service::Arsenal> arsenal;
		Feed<service::MasterySummary> mastery;
		unsigned pending_prices{};
		Feed<service::UpgradeInventory> upgrades;
		Feed<service::Calendar> calendar;
		Feed<service::Fissures> fissures;
		Feed<service::Notifications> notifications;
		std::string_view notification_error;
		bool notification_pending{};
		Feed<service::RelicSelection> relics;
		// Only refreshed families have an override. Baseline rows remain pinned
		// across price updates, including while a grid is scrolling.
		std::map<std::string, std::shared_ptr<service::RelicSelection::Row const>, std::less<>> valued;
		Feed<service::Appraisals> appraisals;
		std::map<std::string, std::shared_ptr<service::Appraisals::Row const>, std::less<>> estimates;
		std::uint64_t valuation_revision{};
		Feed<service::Builds> groups;
		Feed<service::MarketAccount> account;
		Feed<OrderItems> order_items;
		std::shared_ptr<Comparisons const> comparisons;
		Feed<service::MarketPresence> presence;
		Feed<std::vector<MarketItem>> matches;
		std::shared_ptr<service::ListingInfo const> book_item;
		Feed<service::Sale> book;
		std::optional<service::EffectReceipt> order;
		std::string_view account_error;
		bool account_pending{};
	};

	class Desktop
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Desktop();
		~Desktop();
		DesktopState const& data() const;
		void advance(Time, session::Poll const& previous, Interests const&,
			std::chrono::system_clock::time_point wall = std::chrono::system_clock::now());
		void watch(session::Poll&);
		void images(service::ReportArtwork, Time);
		void visible_values(std::vector<std::string> paths);
		void visible_orders(std::vector<std::string> ids);
		void refresh();
		void refresh_account();
		void refresh_groups();
		void thumbnails(compute::Executor&, std::string directory);
		void refresh_storage();
		[[nodiscard]] Status clear_artwork(std::shared_ptr<service::ArtworkUsage const> const&);
		[[nodiscard]] Status notifications(service::SetNotifications);
		[[nodiscard]] Status account(service::MarketRequest);
	};
} // namespace retinue::wfgui
