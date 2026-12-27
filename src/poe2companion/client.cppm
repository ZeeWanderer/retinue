module;
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

export module retinue.poe2.companion.client;
export import retinue.poe2.companion.journal;
export import retinue.session.service;

export namespace retinue::poe2::companion
{
	struct Visibility
	{
		bool overlay{true}, hud{};
	};

	struct PlayerPosition
	{
		session::ProcessId process;
		std::string character;
		std::optional<poe2::state::Identity> identity;
		std::optional<LogPosition> log;
	};

	enum class Match
	{
		waiting,
		changed,
		same
	};

	enum class LogState
	{
		inactive,
		waiting,
		listening,
		missing,
		unreadable
	};

	class Client
	{
		session::GameLink link_{service::Game::poe2};
		std::optional<session::ProcessId> process_;
		Log log_;
		LogState log_state_{};
		std::string log_error_;
		std::optional<service::ObserveExile> latest_;
		std::uint64_t sent_{}, first_sequence_{};
		std::string character_;
		std::optional<poe2::state::Identity> identity_;
		Visibility visibility_;
		std::vector<service::Check> checks_;
		bool dirty_{true};

		session::Read progress_, alerts_;
		std::optional<service::ExileSession> session_;
		std::vector<std::string> wanted_, pending_, active_;
		service::LiveSearches live_;
		std::optional<bool> registered_;
		Time poll_after_{}, alerts_after_{}, register_after_{}, now_{};
		enum class Sending
		{
			observation,
			registrations,
			restart
		};
		Sending sending_{};
		std::optional<service::Cursor> restart_;
		std::optional<bool> restarted_;
		std::uint64_t restart_scope_{};
		std::uint64_t scope_{}, revision_{};

		friend class session::GameLink;
		void connected();
		service::CommandResult apply(service::Dispatch const&, Time);
		std::optional<service::ReportHealth> health(bool force);
		std::optional<service::Operation> next();
		bool accept(service::Answer const&);
		void read_session();
		void read_alerts();
		void clear_registration();

	public:
		explicit Client(Visibility state = {}) : visibility_(state) {}
		void observe(Sample, std::uint64_t timestamp);
		std::optional<PlayerPosition> position() const;
		Match resume(PlayerPosition const&);
		std::optional<Changes> follow(compute::Executor&, Time, Monitor);
		LogState log_state() const
		{
			return log_state_;
		}
		void subscribe(std::vector<std::string> const& keys);
		bool restart(service::Cursor);
		std::optional<bool> take_restart();
		void advance(Time, session::Poll const&);
		void watch(session::Poll&, std::optional<Time>&);
		auto process() const
		{
			return process_;
		}
		auto const& current() const
		{
			return session_;
		}
		auto const& observed() const
		{
			return latest_;
		}
		std::vector<service::Check> checks() const;
		auto const& alerts() const
		{
			return live_;
		}
		auto visibility() const
		{
			return visibility_;
		}
		auto scope() const
		{
			return scope_;
		}
		auto revision() const
		{
			return revision_;
		}
		bool busy() const
		{
			return link_.settling() || restart_ || sending_ == Sending::restart ||
			       (online() && (!link_.ready() || (latest_ && latest_->sequence != sent_)));
		}
		bool online() const
		{
			return link_.connected();
		}
	};
} // namespace retinue::poe2::companion
