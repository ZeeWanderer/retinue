module;
#include <algorithm>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <picosha2.h>
#include <yyjson.h>

module retinue.daemon.warframe.account.service;
import retinue.operations;
import retinue.daemon.http;

namespace retinue::service::account
{
	namespace
	{
		using Method = PrivateCall::Method;
		char const* side(OrderSide value)
		{
			return value == OrderSide::buy ? "buy" : "sell";
		}

		std::optional<std::string> body(auto fields)
		{
			std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> owner(
				yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
			auto* doc = owner.get();
			auto* root = yyjson_mut_obj(doc);
			if (!root || !fields(doc, root)) return {};
			yyjson_mut_doc_set_root(doc, root);
			std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_write(doc, 0, nullptr), std::free);
			if (!bytes) return {};
			return std::string(bytes.get());
		}

		std::optional<std::string> fields(MarketOrder const& row)
		{
			return body(
				[&](auto* doc, auto* root)
				{
					auto number = [&](char const* key, std::optional<unsigned> value)
					{
						return !value || yyjson_mut_obj_add_uint(doc, root, key, *value);
					};
					if (row.id.empty() && (!yyjson_mut_obj_add_str(doc, root, "itemId", row.item.c_str()) ||
											  !yyjson_mut_obj_add_str(doc, root, "type", side(row.side))))
						return false;
					return yyjson_mut_obj_add_uint(doc, root, "platinum", row.platinum) &&
					       yyjson_mut_obj_add_uint(doc, root, "quantity", row.quantity) &&
					       yyjson_mut_obj_add_bool(doc, root, "visible", row.visible) && number("rank", row.rank) &&
					       number("charges", row.charges) && number("amberStars", row.amber_stars) &&
					       number("cyanStars", row.cyan_stars) && number("perTrade", row.per_trade) &&
					       (row.subtype.empty() || yyjson_mut_obj_add_str(doc, root, "subtype", row.subtype.c_str()));
				});
		}

		std::string key(MarketOrder const& row, bool anonymous)
		{
			// IDs cannot contain separators. The freeform subtype comes last and
			// the complete record is length-prefixed when hashed.
			return std::format("{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}", anonymous ? "" : row.id, row.item, int(row.side),
				row.platinum, row.quantity, row.visible, row.rank.value_or(~0u), row.charges.value_or(~0u),
				row.amber_stars.value_or(~0u), row.cyan_stars.value_or(~0u), row.per_trade.value_or(1), row.subtype);
		}
	} // namespace

	std::string digest(std::vector<MarketOrder> const& orders, bool anonymous)
	{
		std::vector<std::string> rows;
		rows.reserve(orders.size());
		for (auto& row : orders) rows.push_back(key(row, anonymous));
		std::ranges::sort(rows);
		std::string canonical = anonymous ? "created:" : "known:";
		for (auto& row : rows)
		{
			canonical += std::to_string(row.size());
			canonical += ':';
			canonical += row;
		}
		return picosha2::hash256_hex_string(canonical);
	}

	std::string fingerprint(EditOrders const& op)
	{
		auto command = std::format("{}:{}:{}:", op.account, op.expected.epoch, op.expected.revision);
		std::visit(
			[&]<class T>(T const& value)
			{
				if constexpr (std::is_same_v<T, MarketOrder>) command += "put:" + key(value, false);
				else if constexpr (std::is_same_v<T, RemoveOrder>) command += "remove:" + value.id;
				else if constexpr (std::is_same_v<T, CloseOrder>)
					command += std::format("close:{}:{}", value.id, value.quantity);
				else command += std::format("visibility:{}:{}", int(value.side), value.visible);
			},
			op.change);
		return picosha2::hash256_hex_string(command);
	}

	std::optional<Plan> prepare(EditOrders const& edit, Snapshot const& before)
	{
		if (before.profile.account != edit.account || before.profile.fault) return {};
		auto rows = before.rows;
		Plan plan{Method::post, "/v2/order", {}, {}};
		bool create = false;
		bool valid = std::visit(
			[&]<class T>(T const& value)
			{
				if constexpr (std::is_same_v<T, OrderVisibility>)
				{
					for (auto& row : rows)
						if (value.side == OrderSide::both || value.side == row.side) row.visible = value.visible;
					plan.method = Method::patch;
					plan.path = "/v2/orders/group/all";
					plan.body = body(
						[&](auto* doc, auto* root)
						{
							return yyjson_mut_obj_add_bool(doc, root, "visible", value.visible) &&
							       (value.side == OrderSide::both ||
									   yyjson_mut_obj_add_str(doc, root, "type", side(value.side)));
						});
				}
				else
				{
					auto it = std::ranges::find(rows, value.id, &MarketOrder::id);
					if constexpr (std::is_same_v<T, MarketOrder>)
					{
						create = value.id.empty();
						if (create) rows.push_back(value);
						else
						{
							if (it == rows.end() || value.item != it->item || value.side != it->side ||
								(it->rank && !value.rank) || (it->charges && !value.charges) ||
								(it->amber_stars && !value.amber_stars) || (it->cyan_stars && !value.cyan_stars) ||
								(it->per_trade.value_or(1) > 1 && !value.per_trade) ||
								(!it->subtype.empty() && value.subtype.empty()))
								return false;
							plan.method = Method::patch;
							plan.path += "/" + value.id;
							// Compare every other term before allowing a partial provider lot through.
							auto prior = *it;
							prior.visible = value.visible;
							if (key(prior, false) == key(value, false))
							{
								it->visible = value.visible;
								plan.body = std::format("{{\"visible\":{}}}", value.visible);
								return true;
							}
							if (value.quantity % value.per_trade.value_or(1)) return false;
							*it = value;
						}
						plan.body = fields(value);
					}
					else
					{
						if (it == rows.end()) return false;
						plan.path += "/" + value.id;
						if constexpr (std::is_same_v<T, RemoveOrder>)
						{
							plan.method = Method::remove;
							rows.erase(it);
						}
						else
						{
							if (it->quantity < value.quantity || value.quantity % it->per_trade.value_or(1))
								return false;
							plan.path += "/close";
							plan.body = std::format("{{\"quantity\":{}}}", value.quantity);
							it->quantity -= value.quantity;
							if (!it->quantity) rows.erase(it);
						}
					}
				}
				return plan.method == Method::remove || plan.body.has_value();
			},
			edit.change);
		if (!valid) return {};
		// A create has no provider-assigned ID yet. Match the entire multiset
		// with multiplicity; a single similar listing is not evidence.
		plan.desired = digest(rows, create);
		if (plan.desired == before.exact) return {};
		return plan;
	}
} // namespace retinue::service::account
