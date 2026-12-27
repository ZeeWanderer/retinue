module;
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

export module retinue.poe2.companion.ledger;
export import retinue.poe2.companion.journal;
export import retinue.poe2.companion.client;
export import retinue.poe2.companion.preferences;

export namespace retinue::poe2::companion
{
	class Ledger
	{
		struct Basket
		{
			unsigned count{};
			std::vector<double> amounts;
		};
		std::map<std::pair<bool, std::vector<std::string>>, Basket> groups_;
		std::set<std::string> labels_;
		std::map<std::string, double> rates_;
		unsigned unit_{};
		std::uint64_t revision_{};
		std::optional<Time> refresh_;
		bool pending_{};
		void invalidate();
		void sum();

	public:
		std::string league;
		unsigned count{}, valued{};
		double earned{}, spent{};
		void record(Offer const&);
		void cycle();
		char const* unit() const;
		bool pending() const
		{
			return pending_;
		}
		std::optional<Time> refresh() const
		{
			return refresh_;
		}
		std::optional<trade::Request> request(Time);
		void deliver(trade::Reply, Time);
		void cancel();
	};

	class LedgerPort
	{
		session::Read channel_;
		std::uint64_t sent_{};

	public:
		bool advance(Ledger&, Time, bool active);
		void watch(session::Poll&, std::optional<Time>&) const;
	};
} // namespace retinue::poe2::companion
