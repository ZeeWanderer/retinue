module;
#include <optional>
#include <type_traits>
#include <variant>

export module retinue.daemon.admission;
import retinue.operations;

namespace retinue::service
{
	enum class Channel
	{
		query,
		producer,
		desktop,
		warframe_display
	};

	template <class T, class... Types>
	constexpr bool one_of = (std::is_same_v<T, Types> || ...);

	Channel channel(Operation const& op)
	{
		return std::visit(
			[]<class T>(T const& request)
			{
				if constexpr (one_of<T, ObserveStock, Rotation, ObserveExile, RestartExile, SetLiveSearches,
								  ReportHealth, CommandResult>)
					return Channel::producer;
				else if constexpr (one_of<T, MarketRequest, OverframeSession>) return Channel::desktop;
				else if constexpr (one_of<T, BrowseBuilds, PreviewBuild>)
					return request.account ? Channel::desktop : Channel::query;
				else if constexpr (one_of<T, ReportArtwork>) return Channel::warframe_display;
				else
				{
					static_assert(
						one_of<T, AttachDesktop, AttachGame, ReadNotifications, WatchNotifications, SetNotifications,
							WatchFoundry, ReadRotation, ReadGear, WatchFissures, WatchCalendar, ReadRelics, ReadKiosk,
							ReadQuote, ReadMarketItems, ReadParts, ReadAppraisals, ReadService, SetLifetime,
							RefreshKnowledge, ReadSession, ReadCollectors, ReadIncidents, Command, WatchCommand,
							ReadImage, ArtworkCache, ReadBuilds, EditBuild, PlanBuild, ReadStats, ReadDataset,
							WatchArsenal, ReadMastery, ReadUpgrades, ReadUpgradeCards, WatchExile, trade::Request,
							WatchLiveSearches, WatchPlayer>,
						"choose a connection scope for this operation");
					return Channel::query;
				}
			},
			op);
	}

	// The UID is authenticated at accept. Attaching a lease narrows the wire
	// vocabulary; it does not grant a process authority over another Unix user.
	export bool admits(Operation const& op, std::optional<Game> game, bool desktop)
	{
		auto role = desktop ? Channel::desktop : game ? Channel::producer : Channel::query;
		auto required = channel(op);
		if (required == Channel::warframe_display) return desktop || game == Game::warframe;
		if (required != role) return false;
		if (std::holds_alternative<ObserveStock>(op) || std::holds_alternative<Rotation>(op))
			return game == Game::warframe;
		if (std::holds_alternative<ObserveExile>(op) || std::holds_alternative<RestartExile>(op) ||
			std::holds_alternative<SetLiveSearches>(op))
			return game == Game::poe2;
		return true;
	}
} // namespace retinue::service
