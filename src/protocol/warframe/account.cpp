module;
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		void order(wire::MarketOrder* dst, MarketOrder const& row)
		{
			dst->set_id(row.id);
			dst->set_item(row.item);
			dst->set_side(wire::MarketOrder::Side(row.side));
			dst->set_platinum(row.platinum);
			dst->set_quantity(row.quantity);
			dst->set_visible(row.visible);
			if (row.rank) dst->set_rank(*row.rank);
			if (row.charges) dst->set_charges(*row.charges);
			if (row.amber_stars) dst->set_amber_stars(*row.amber_stars);
			if (row.cyan_stars) dst->set_cyan_stars(*row.cyan_stars);
			if (row.per_trade) dst->set_per_trade(*row.per_trade);
			dst->set_subtype(row.subtype);
		}

		MarketOrder order(wire::MarketOrder const& row)
		{
			MarketOrder result;
			result.id = row.id();
			result.item = row.item();
			result.side = OrderSide(row.side());
			result.platinum = row.platinum();
			result.quantity = row.quantity();
			result.visible = row.visible();
			if (row.has_rank()) result.rank = row.rank();
			if (row.has_charges()) result.charges = row.charges();
			if (row.has_amber_stars()) result.amber_stars = row.amber_stars();
			if (row.has_cyan_stars()) result.cyan_stars = row.cyan_stars();
			if (row.has_per_trade()) result.per_trade = row.per_trade();
			result.subtype = row.subtype();
			return result;
		}

		void edit(wire::MarketRequest::Edit& out, EditOrders const& op)
		{
			out.set_identity(op.identity);
			out.set_account(op.account);
			write_cursor(out.mutable_expected(), op.expected);
			std::visit(
				[&]<class T>(T const& value)
				{
					if constexpr (std::is_same_v<T, MarketOrder>)
						order(value.id.empty() ? out.mutable_create() : out.mutable_update(), value);
					else if constexpr (std::is_same_v<T, RemoveOrder>) out.set_remove(value.id);
					else if constexpr (std::is_same_v<T, CloseOrder>)
					{
						out.mutable_close()->set_id(value.id);
						out.mutable_close()->set_quantity(value.quantity);
					}
					else
					{
						out.mutable_visibility()->set_side(wire::MarketOrder::Side(value.side));
						out.mutable_visibility()->set_visible(value.visible);
					}
				},
				op.change);
		}

		bool identity(std::string const& id)
		{
			return !id.empty() && bounded(id, 64);
		}

		std::optional<EditOrders> edit(wire::MarketRequest::Edit const& input)
		{
			if (!identity(input.identity()) || !market_id(input.account()) || !input.expected().epoch() ||
				!input.expected().revision())
				return {};
			EditOrders op{input.identity(), input.account(), cursor(input.expected()), {}};
			using Edit = wire::MarketRequest::Edit;
			switch (input.action_case())
			{
			case Edit::kCreate:
			case Edit::kUpdate:
			{
				auto& row = input.has_create() ? input.create() : input.update();
				auto value = order(row);
				// Only the daemon has the prior row to distinguish a visibility-only update.
				if (value.id.empty() != input.has_create() || !row.has_visible() || !valid_order(value) ||
					(input.has_create() && value.quantity % value.per_trade.value_or(1)))
					return {};
				op.change = std::move(value);
				break;
			}
			case Edit::kRemove:
				if (!market_id(input.remove())) return {};
				op.change = RemoveOrder{input.remove()};
				break;
			case Edit::kClose:
				if (!market_id(input.close().id()) || !input.close().quantity() || input.close().quantity() > 1000000)
					return {};
				op.change = CloseOrder{input.close().id(), input.close().quantity()};
				break;
			case Edit::kVisibility:
				if (!input.visibility().has_visible() || !wire::MarketOrder::Side_IsValid(input.visibility().side()))
					return {};
				op.change = OrderVisibility{OrderSide(input.visibility().side()), input.visibility().visible()};
				break;
			default: return {};
			}
			return op;
		}
	} // namespace

	void write(wire::Request& out, MarketRequest const& query)
	{
		auto& body = *out.mutable_market();
		auto lookup = [](wire::MarketRequest::Lookup* out, LookupOrderChange const& key)
		{
			out->set_account(key.account);
			out->set_identity(key.identity);
		};
		std::visit(
			[&]<class T>(T const& value)
			{
				if constexpr (std::is_same_v<T, ReadMarket>) body.mutable_read();
				else if constexpr (std::is_same_v<T, LoginMarket>)
				{
					body.mutable_login()->set_email(value.email);
					body.mutable_login()->set_password(value.password);
				}
				else if constexpr (std::is_same_v<T, LogoutMarket>)
					write_cursor(body.mutable_logout()->mutable_expected(), value.expected);
				else if constexpr (std::is_same_v<T, EditOrders>) edit(*body.mutable_edit(), value);
				else if constexpr (std::is_same_v<T, LookupOrderChange>) lookup(body.mutable_lookup(), value);
				else if constexpr (std::is_same_v<T, WatchPresence>)
				{
					body.mutable_watch()->set_account(value.account);
					write_cursor(body.mutable_watch()->mutable_applied(), value.applied);
				}
				else if constexpr (std::is_same_v<T, SetPresence>)
				{
					auto* change = body.mutable_set_presence();
					change->set_account(value.account);
					change->set_mode(wire::MarketPresence::Mode(value.mode));
					write_cursor(change->mutable_expected(), value.expected);
				}
				else
				{
					lookup(body.mutable_review()->mutable_change(), value.change);
					write_cursor(body.mutable_review()->mutable_expected(), value.expected);
				}
			},
			query.action);
	}

	std::expected<Request, Response> account_request(wire::Request& in)
	{
		auto reject = std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
		auto& q = *in.mutable_market();
		MarketRequest op;
		using M = wire::MarketRequest;
		switch (q.action_case())
		{
		case M::kWatch:
			if (!market_id(q.watch().account())) return reject;
			op.action = WatchPresence{q.watch().account(), cursor(q.watch().applied())};
			break;
		case M::kSetPresence:
		{
			auto& cmd = q.set_presence();
			if (!market_id(cmd.account()) || !cmd.expected().epoch() || !cmd.expected().revision() || !cmd.has_mode() ||
				!wire::MarketPresence::Mode_IsValid(cmd.mode()))
				return reject;
			op.action = SetPresence{cmd.account(), cursor(cmd.expected()), PresenceMode(cmd.mode())};
			break;
		}
		case M::kRead: break;
		case M::kLogin:
			if (q.login().email().empty() || !bounded(q.login().email(), 320) || q.login().password().empty() ||
				!bounded(q.login().password(), 4096))
				return reject;
			op.action = LoginMarket{q.login().email(), std::move(*q.mutable_login()->mutable_password())};
			break;
		case M::kLogout:
			if (!q.logout().expected().epoch() || !q.logout().expected().revision()) return reject;
			op.action = LogoutMarket{cursor(q.logout().expected())};
			break;
		case M::kEdit:
		{
			auto value = edit(q.edit());
			if (!value) return reject;
			op.action = std::move(*value);
			break;
		}
		case M::kReview:
		case M::kLookup:
		{
			auto& key = q.has_lookup() ? q.lookup() : q.review().change();
			if (!identity(key.identity()) || !market_id(key.account())) return reject;
			LookupOrderChange change{key.account(), key.identity()};
			if (q.has_lookup()) op.action = std::move(change);
			else
			{
				auto expected = cursor(q.review().expected());
				if (!expected.epoch || !expected.revision) return reject;
				op.action = ReviewOrderChange{std::move(change), expected};
			}
			break;
		}
		default: return reject;
		}
		return Request{in.id(), std::move(op)};
	}

	void write(wire::Response& out, MarketAccount const& data)
	{
		auto* dst = out.mutable_market();
		write_cursor(dst->mutable_cursor(), data.cursor);
		dst->set_account(data.account);
		dst->set_name(data.name);
		dst->set_unresolved(data.unresolved);
		dst->set_issue(wire::MarketAccount::Issue(data.issue));
		for (auto& row : data.orders) order(dst->add_orders(), row);
	}

	void write(wire::Response& out, MarketPresence const& data)
	{
		auto* dst = out.mutable_presence();
		write_cursor(dst->mutable_cursor(), data.cursor);
		dst->set_account(data.account);
		dst->set_mode(wire::MarketPresence::Mode(data.mode));
		dst->set_phase(wire::MarketPresence::Phase(data.phase));
		if (data.status) dst->set_status(wire::MarketPresence::Mode(*data.status));
		if (data.previous_mode) dst->set_previous_mode(wire::MarketPresence::Mode(*data.previous_mode));
	}

	Result<Response> account_response(wire::Response& in)
	{
		if (in.has_presence())
		{
			auto& value = in.presence();
			using P = wire::MarketPresence;
			if (!market_id(value.account()) || !value.cursor().epoch() || !value.cursor().revision() ||
				!P::Mode_IsValid(value.mode()) || !P::Phase_IsValid(value.phase()) ||
				(value.has_previous_mode() &&
					(!P::Mode_IsValid(value.previous_mode()) || value.mode() != P::INVISIBLE)) ||
				(value.has_status() && (!P::Mode_IsValid(value.status()) || value.status() == P::AUTO)))
				return fail(Errc::decode, "market presence");
			MarketPresence result{
				cursor(value.cursor()), value.account(), PresenceMode(value.mode()), PresencePhase(value.phase()), {}};
			if (value.has_status()) result.status = PresenceMode(value.status());
			if (value.has_previous_mode()) result.previous_mode = PresenceMode(value.previous_mode());
			return Response{in.id(), std::move(result)};
		}
		auto& src = in.market();
		MarketAccount data{cursor(src.cursor()), src.account(), src.name(), {}, src.unresolved()};
		if (!wire::MarketAccount::Issue_IsValid(src.issue()) ||
			(src.issue() != wire::MarketAccount::NONE && !data.account.empty()))
			return fail(Errc::decode, "market session state");
		data.issue = MarketAccount::Issue(src.issue());
		if (!data.cursor.epoch || !data.cursor.revision || !bounded(data.name, 256) || !bounded(data.unresolved, 64) ||
			(data.account.empty() ? !data.name.empty() || src.orders_size() || !data.unresolved.empty() :
									!market_id(data.account) || data.name.empty()) ||
			src.orders_size() > 4096)
			return fail(Errc::decode, "market account");
		for (auto& row : src.orders())
		{
			if (row.id().empty() || !row.has_visible() || !valid_order(data.orders.emplace_back(order(row))))
				return fail(Errc::decode, "market order");
		}
		return Response{in.id(), std::move(data)};
	}
} // namespace retinue::service
