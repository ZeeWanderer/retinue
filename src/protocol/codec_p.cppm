module;
#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <service.pb.h>

module retinue.operations:codec_p;
import :types;

namespace retinue::service
{
	namespace wire = retinue::local::v1;
	void write(wire::Request&, trade::Request const&);
	void write(wire::Response&, trade::Reply const&);
	std::expected<Request, Response> trade_request(wire::Request&);
	Result<Response> trade_response(wire::Response&);
	void write(wire::Request&, Rotation const&);
	void write(wire::Request&, ReadRotation const&);
	void write(wire::Response&, Rotation const&);
	std::expected<Request, Response> rotation_request(wire::Request&);
	Result<Response> rotation_response(wire::Response&);
	void write_lease(wire::GameLease*, GameLease);
	std::optional<GameLease> read_lease(wire::GameLease const&);
	void write(wire::Request&, ObserveExile const&);
	void write(wire::Request&, WatchExile const&);
	void write(wire::Request&, RestartExile const&);
	void write(wire::Request&, SetLiveSearches const&);
	void write(wire::Request&, WatchLiveSearches const&);
	void write(wire::Response&, LiveSearches const&);
	void write(wire::Response&, ExileSession const&);
	std::expected<Request, Response> exile_request(wire::Request&);
	Result<Response> exile_response(wire::Response&);
	void write(wire::Request&, MarketRequest const&);
	void write(wire::Response&, MarketAccount const&);
	void write(wire::Response&, MarketPresence const&);
	std::expected<Request, Response> account_request(wire::Request&);
	Result<Response> account_response(wire::Response&);
	void write_cursor(wire::Cursor*, Cursor);
	Cursor cursor(wire::Cursor const&);
	bool bounded(std::string const&, std::size_t);
	void write(wire::Request& out, ReportHealth const&);
	void write(wire::Request&, ReadService const&);
	void write(wire::Request&, SetLifetime const&);
	void write(wire::Request&, ReadCollectors const&);
	void write(wire::Response&, CollectorReport const&);
	void write(wire::Response&, ServiceStatus const&);
	void write(wire::Request& out, ReadSession const&);
	void write(wire::Request& out, ReadIncidents const&);
	void write(wire::Request& out, Command const&);
	void write(wire::Request& out, WatchCommand const&);
	void write(wire::Request& out, CommandResult const&);
	void write(wire::Request& out, AttachDesktop const&);
	void write(wire::Request& out, AttachGame const&);
	void write(wire::Response& out, GameLease const&);
	void write(wire::Response& out, Receipt const&);
	void write(wire::Response& out, Session const&);
	void write(wire::Response& out, Incidents const&);
	void write(wire::Response& out, Dispatch const&);
	void write(wire::Response& out, CommandResult const&);
	void write(wire::Response& out, DesktopLease const&);
	std::expected<Request, Response> sessions_request(wire::Request& in);
	Result<Response> sessions_response(wire::Response& in);

	void write(wire::Request& out, ReadNotifications const&);
	void write(wire::Request& out, WatchNotifications const&);
	void write(wire::Request& out, SetNotifications const&);
	void write(wire::Request& out, WatchFissures const&);
	void write(wire::Request& out, WatchCalendar const&);
	void write(wire::Response& out, Calendar const&);
	void write(wire::Response& out, Notifications const&);
	void write(wire::Response& out, Fissures const&);
	std::expected<Request, Response> policy_request(wire::Request& in);
	Result<Response> policy_response(wire::Response& in);

	void write_profile(wire::PlayerProfile&, PlayerProfile const&);
	std::optional<PlayerProfile> read_profile(wire::PlayerProfile const&);
	void write_instance(wire::GearInstance&, GearInstance const&);
	std::optional<GearInstance> read_instance(wire::GearInstance const&);
	void write(wire::Request&, ReadGear const&);
	void write(wire::Response&, GearDetail const&);
	Result<Response> gear_response(wire::Response&);
	void write(wire::Request&, WatchArsenal const&);
	void write(wire::Request&, ReadMastery const&);
	void write(wire::Response&, MasterySummary const&);
	void write(wire::Response&, Arsenal const&);
	void write(wire::Request&, ReadUpgrades const&);
	void write(wire::Request&, ReadUpgradeCards const&);
	std::optional<UpgradeKey> read_key(wire::UpgradeKey const&);
	void write(wire::Response&, UpgradeCards const&);
	void write(wire::Response&, UpgradeInventory const&);
	Result<Response> arsenal_response(wire::Response&);
	void write(wire::Request& out, WatchFoundry const&);
	void write(wire::Request& out, WatchPlayer const&);
	void write(wire::Request& out, ObserveStock const&);
	void write(wire::Response& out, StockReceipt const&);
	void write(wire::Response& out, Foundry const&);
	std::expected<Request, Response> inventory_request(wire::Request& in);
	Result<Response> inventory_response(wire::Response& in);

	void write(wire::Request& out, ReadParts const&);
	void write(wire::Request&, ReadAppraisals const&);
	void write(wire::Response&, Appraisals const&);
	void write(wire::Request& out, ReadKiosk const&);
	void write(wire::Request& out, ReadQuote const&);
	void write(wire::Request&, ReadMarketItems const&);
	void write(wire::Response&, MarketItems const&);
	void write(wire::Request& out, ReadRelics const&);
	void write(wire::Response& out, Parts const&);
	void write(wire::Response& out, Sale const&);
	void write(wire::Response& out, KioskInventory const&);
	void write(wire::Response& out, RelicSelection const&);
	std::expected<Request, Response> trading_request(wire::Request& in);
	Result<Response> trading_response(wire::Response& in);

	void write(wire::Request& out, ReadBuilds const&);
	void write(wire::Request&, BrowseBuilds const&);
	void write(wire::Request&, OverframeSession const&);
	void write(wire::Response&, OverframeProfile const&);
	void write(wire::Request&, PreviewBuild const&);
	void write(wire::Response&, SourceBuilds const&);
	std::expected<Request, Response> imports_request(wire::Request&);
	Result<Response> imports_response(wire::Response&);
	void write(wire::Request& out, EditBuild const&);
	void write(wire::Request& out, PlanBuild const&);
	void write(wire::Response& out, FormaPlan const&);
	std::expected<Request, Response> plan_request(wire::Request&);
	Result<Response> plan_response(wire::Response&);
	void write(wire::Request&, ReadStats const&);
	void write(wire::Response&, BuildStats const&);
	std::expected<Request, Response> stats_request(wire::Request&);
	Result<Response> stats_response(wire::Response&);
	void write(wire::Response& out, Builds const&);
	void write(wire::Response& out, BuildReceipt const&);
	std::expected<Request, Response> builds_request(wire::Request& in);
	Result<Response> builds_response(wire::Response& in);

	void write(wire::Request& out, ReadDataset const&);
	void write(wire::Response& out, DatasetPage const&);
	std::expected<Request, Response> datasets_request(wire::Request&);
	Result<Response> datasets_response(wire::Response&);

	void write(wire::Request& out, ReadImage const&);
	void write(wire::Request& out, ReportArtwork const&);
	void write(wire::Response& out, ImageObject const&);
	void write(wire::Request& out, ArtworkCache const&);
	void write(wire::Response& out, ArtworkUsage const&);
	std::expected<Request, Response> artwork_request(wire::Request& in);
	Result<Response> artwork_response(wire::Response& in);
} // namespace retinue::service
