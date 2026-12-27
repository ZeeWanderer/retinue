module;
#include <cstdint>
#include <expected>
#include <variant>

export module retinue.operations:types;
export import retinue.protocol.common;
export import retinue.protocol.poe2.session;
export import retinue.protocol.poe2.trade;
export import retinue.protocol.warframe.account;
export import retinue.protocol.warframe.builds;
export import retinue.protocol.warframe.inventory;
export import retinue.protocol.warframe.knowledge;
export import retinue.protocol.warframe.stats;
export import retinue.protocol.warframe.trading;
export import retinue.protocol.warframe.world;

export namespace retinue::service
{
	using Operation = std::variant<ReadNotifications, WatchNotifications, SetNotifications, WatchFoundry, AttachGame,
		ObserveStock, ReadGear, AttachDesktop, WatchFissures, WatchCalendar, ReadRelics, ReadKiosk, ReadQuote,
		ReadMarketItems, ReadParts, ReadAppraisals, ReportHealth, ReadSession, ReadIncidents, Command, WatchCommand,
		CommandResult, ReadImage, ArtworkCache, ReadBuilds, EditBuild, BrowseBuilds, PreviewBuild, PlanBuild, ReadStats,
		ReadDataset, WatchArsenal, ReadMastery, ReadUpgrades, ReadUpgradeCards, MarketRequest, ObserveExile, WatchExile,
		RestartExile, trade::Request, SetLiveSearches, WatchLiveSearches, ReadService, RefreshKnowledge, Rotation,
		ReadRotation, ReportArtwork, OverframeSession, ReadCollectors, WatchPlayer, SetLifetime>;
	struct Request
	{
		std::uint64_t id;
		Operation operation;
	};
	using Answer =
		std::expected<std::variant<Notifications, Foundry, GameLease, StockReceipt, GearDetail, DesktopLease, Fissures,
						  Calendar, RelicSelection, KioskInventory, Sale, MarketItems, Parts, Appraisals, Receipt,
						  Session, Incidents, Dispatch, CommandResult, ImageObject, ArtworkUsage, Builds, BuildReceipt,
						  SourceBuilds, FormaPlan, BuildStats, DatasetPage, Arsenal, MasterySummary, UpgradeInventory,
						  UpgradeCards, MarketAccount, EffectReceipt, MarketPresence, ExileSession, trade::Reply,
						  LiveSearches, ServiceStatus, KnowledgeReceipt, Rotation, OverframeProfile, CollectorReport>,
			Fault>;
	struct Response
	{
		std::uint64_t id;
		Answer result;
	};
} // namespace retinue::service
