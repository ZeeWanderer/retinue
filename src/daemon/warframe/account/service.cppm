module;
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <uv.h>

export module retinue.daemon.warframe.account.service;
import retinue.operations;
import retinue.daemon.http;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.storage.writes;
import retinue.daemon.storage.credential;

export namespace retinue::service
{
	class MarketAccounts
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		MarketAccounts();
		~MarketAccounts();
		void start(
			uv_loop_t&, Jobs&, Http&, Writes&, std::string const&, bool managed, std::uint64_t, Publish, std::string);
		void request(std::uint64_t, MarketRequest);
		void cancel(std::uint64_t);
		void demand(bool desktop, bool game);
		void tick();
		bool idle() const;
		void stop();
	};
} // namespace retinue::service

namespace retinue::service::account
{
	struct Profile
	{
		std::string token, account, name;
		std::optional<Fault> fault;
		MarketAccount::Issue issue{};
	};
	Profile stored(Credential const&);
	bool remember(Credential const&, std::string const& owner, std::string const& token);

	class Presence
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Presence(uv_loop_t&, Jobs&, Http&, Publish, Credential, std::string root, std::string name, std::string url,
			std::uint64_t epoch, std::string previous);
		~Presence();
		void demand(bool desktop, bool game);
		void checked(Profile const* verified, bool reload);
		bool needs_verification() const;
		void watch(std::uint64_t, WatchPresence);
		void set(std::uint64_t, SetPresence);
		void cancel(std::uint64_t);
		bool idle() const;
		void tick();
		void stop();
	};
	struct Snapshot
	{
		Profile profile;
		std::vector<MarketOrder> rows;
		std::string exact, anonymous;
	};
	struct Plan
	{
		PrivateCall::Method method;
		std::string path;
		std::optional<std::string> body;
		std::string desired;
	};

	bool valid_token(std::string const&);
	PrivateCall action(std::string const& origin, std::string const& token, PrivateCall::Method,
		std::string const& path, std::optional<std::string> json = {});
	std::optional<std::string> login(LoginMarket const&);
	Profile authenticate(HttpResponse const&);
	Profile profile(Profile, HttpResponse const&);
	Snapshot orders(Profile, HttpResponse const&);
	std::optional<Plan> prepare(EditOrders const&, Snapshot const&);
	std::string digest(std::vector<MarketOrder> const&, bool anonymous);
	std::string fingerprint(EditOrders const&);
	EffectState outcome(HttpResponse const&);
	std::string rotation(HttpResponse const&);
} // namespace retinue::service::account
