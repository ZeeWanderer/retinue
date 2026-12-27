module;
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module retinue.protocol.warframe.account;
import retinue.protocol.common;

export namespace retinue::service
{
	enum class OrderSide
	{
		both,
		buy,
		sell
	};
	struct MarketOrder
	{
		std::string id, item;
		OrderSide side{};
		unsigned platinum{}, quantity{};
		bool visible{};
		std::optional<unsigned> rank, charges, amber_stars, cyan_stars, per_trade;
		std::string subtype;
		bool operator==(MarketOrder const&) const = default;
	};
	struct MarketAccount
	{
		enum class Issue
		{
			none,
			unavailable,
			unverified,
			expired
		};
		Cursor cursor;
		std::string account, name;
		std::vector<MarketOrder> orders;
		std::string unresolved;
		Issue issue{};
	};
	struct ReadMarket
	{
	};
	struct LoginMarket
	{
		std::string email, password;
	};
	struct LogoutMarket
	{
		Cursor expected;
	};
	struct CloseOrder
	{
		std::string id;
		unsigned quantity;
	};
	struct RemoveOrder
	{
		std::string id;
	};
	struct OrderVisibility
	{
		OrderSide side;
		bool visible;
	};
	struct EditOrders
	{
		std::string identity, account;
		Cursor expected;
		// An order without an id creates a listing. An update supplies all
		// editable fields, never a new owner, item or side.
		std::variant<MarketOrder, RemoveOrder, CloseOrder, OrderVisibility> change;
	};
	struct LookupOrderChange
	{
		std::string account, identity;
	};
	struct ReviewOrderChange
	{
		LookupOrderChange change;
		Cursor expected;
	};
	enum class PresenceMode
	{
		invisible,
		automatic,
		online,
		ingame
	};
	enum class PresencePhase
	{
		idle,
		connecting,
		authenticating,
		syncing,
		ready,
		retry,
		denied
	};
	struct MarketPresence
	{
		Cursor cursor;
		std::string account;
		PresenceMode mode{};
		PresencePhase phase{};
		std::optional<PresenceMode> status;
		std::optional<PresenceMode> previous_mode{};
		bool operator==(MarketPresence const&) const = default;
	};
	struct WatchPresence
	{
		std::string account;
		Cursor applied;
	};
	struct SetPresence
	{
		std::string account;
		Cursor expected;
		PresenceMode mode;
	};
	struct MarketRequest
	{
		std::variant<ReadMarket, LoginMarket, LogoutMarket, EditOrders, LookupOrderChange, ReviewOrderChange,
			WatchPresence, SetPresence>
			action;
	};
	bool market_id(std::string const& value)
	{
		return !value.empty() && value.size() <= 128 &&
		       std::ranges::all_of(value,
				   [](char c)
				   {
					   return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' ||
					          c == '_';
				   });
	}
	bool valid_order(MarketOrder const& row)
	{
		return (row.id.empty() || market_id(row.id)) && market_id(row.item) &&
		       (row.side == OrderSide::buy || row.side == OrderSide::sell) && row.platinum && row.platinum <= 1000000 &&
		       row.quantity && row.quantity <= 1000000 && row.rank.value_or(0) <= 100 &&
		       row.charges.value_or(0) <= 1000000 && row.amber_stars.value_or(0) <= 100 &&
		       row.cyan_stars.value_or(0) <= 100 && row.per_trade.value_or(1) > 0 && row.per_trade.value_or(1) <= 6 &&
		       row.subtype.size() <= 128 && !row.subtype.contains('\0');
	}
} // namespace retinue::service
