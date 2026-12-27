module;
#include <chrono>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <variant>
#include <utility>

export module retinue.tools;
export import retinue.connection;
export import retinue.datasets;

export namespace retinue::tools
{
	using Clock = session::Poll::Clock;
	using Deadline = Clock::time_point;
	enum class Audience
	{
		catalog,
		warframe,
		player,
		terminal
	};
	enum class RefreshAccess
	{
		deny,
		allow
	};
	struct PublicSource
	{
		service::KnowledgeSource id;
		std::string_view name, description;
	};
	inline constexpr PublicSource sources[]{{service::KnowledgeSource::exports, "exports", "all official export files"},
		{service::KnowledgeSource::community, "community", "community item manifest"},
		{service::KnowledgeSource::world, "world", "live world state"},
		{service::KnowledgeSource::nodes, "nodes", "mission node names"},
		{service::KnowledgeSource::languages, "languages", "Warframe labels"},
		{service::KnowledgeSource::star_chart, "star-chart", "Star Chart mastery"},
		{service::KnowledgeSource::trader, "trader", "independent trader inventory"},
		{service::KnowledgeSource::manifest, "manifest", "image manifest"},
		{service::KnowledgeSource::recipes, "recipes", "official index and recipes"},
		{service::KnowledgeSource::weapons, "weapons", "weapon definitions"},
		{service::KnowledgeSource::warframes, "warframes", "Warframe definitions"},
		{service::KnowledgeSource::resources, "resources", "resource definitions"},
		{service::KnowledgeSource::upgrades, "upgrades", "upgrade definitions"},
		{service::KnowledgeSource::wfcd, "wfcd", "community item and enemy files"}};
	std::optional<service::RefreshKnowledge> refresh(std::string_view);
	PublicSource const& source(service::KnowledgeSource);
	std::string_view name(service::Game);
	std::optional<service::Game> game(std::string_view);
	bool visible(service::query::Dataset const&, Audience);

	using Request = std::variant<service::ReadService, service::SetLifetime, service::ReadSession,
		service::ReadIncidents, service::ReadDataset, service::ReadNotifications, service::RefreshKnowledge,
		service::SetNotifications, service::Command, service::ReadBuilds, service::PlanBuild, service::ReadStats,
		service::ReadQuote, service::WatchExile>;

	// One request owns the channel until the last page. Dropping it cancels
	// the outstanding credit; an edit is never replayed by this layer.
	class Invocation
	{
		service::Connection stream_;
		Request request_;
		Deadline deadline_;
		unsigned offset_{}, limit_{};
		std::optional<service::DatasetPage> page_;

		Invocation(service::Connection, Request, Deadline);
		Status issue();
		Result<bool> append(service::DatasetPage);

	public:
		static Result<Invocation> start(
			std::string const&, Request, Deadline, Audience, RefreshAccess = RefreshAccess::deny);
		Deadline deadline() const
		{
			return deadline_;
		}
		void watch(session::Poll& poll) const
		{
			stream_.watch(poll);
		}
		Result<std::optional<service::Answer>> advance();
		std::optional<service::ReadDataset> continuation(service::DatasetPage const&) const;
		Result<service::Answer> wait();
	};

	Result<service::Answer> invoke(std::string const&, Request, Deadline);
	Result<service::CollectorReport> collect(service::Connection&, service::ReadCollectors, Deadline);

	template <class T>
	Result<T> read(std::string const& path, Request op, Deadline end)
	{
		auto result = invoke(path, std::move(op), end);
		if (!result) return std::unexpected(result.error());
		if (!*result) return std::unexpected(Error{Errc::invalid, service::describe(result->error())});
		auto* value = std::get_if<T>(&**result);
		if (!value) return fail(Errc::decode, "unexpected service reply");
		return std::move(*value);
	}

	enum class Feed
	{
		player,
		notifications,
		foundry,
		fissures,
		calendar,
		exile,
		events
	};
	struct Events
	{
		service::Cursor cursor;
		bool connected, gap;
		std::vector<service::ExileEvent> items;
		std::uint64_t offline_at_ms{};
	};
	using Update = std::variant<service::Notifications, service::FoundryView, service::Fissures, service::Calendar,
		service::ExileSession, Events, service::DatasetPage>;

	class Subscription
	{
		std::string path_;
		Feed feed_;
		service::WatchPlayer::View player_view_;
		service::Cursor applied_{};
		std::optional<service::Connection> stream_;
		Update update_;
		bool delta_{};

		Result<service::Answer> receive(Deadline);

	public:
		Subscription(std::string const&, Feed, service::WatchPlayer::View = service::WatchPlayer::View::metadata);
		bool delta() const
		{
			return delta_;
		}
		// Asking for the next item acknowledges the last one.
		Result<Update const*> next(Deadline, bool reconnect);
	};
} // namespace retinue::tools
