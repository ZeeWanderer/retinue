module;
#include <algorithm>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module retinue.wfgui.app;
import retinue.protocol.mutation;

namespace retinue::wfgui
{
	using namespace service;
	std::optional<std::uint64_t> order_owned(OrderItems const* items, MarketOrder const& row)
	{
		if (!items || row.charges || row.amber_stars || row.cyan_stars || !row.subtype.empty()) return {};
		auto it = items->find(row.item);
		if (it == items->end()) return {};
		if (!row.rank) return it->second.owned;
		if (*row.rank >= it->second.by_rank.size()) return {};
		return it->second.by_rank[*row.rank];
	}

	namespace
	{
		bool same_orders(std::vector<MarketOrder> const& expected, MarketAccount const& current)
		{
			if (current.orders.size() != expected.size()) return false;
			std::map<std::string_view, MarketOrder const*> index;
			for (auto& row : current.orders) index.emplace(row.id, &row);
			for (auto& row : expected)
			{
				auto found = index.find(row.id);
				if (found == index.end() || *found->second != row) return false;
			}
			return true;
		}
	} // namespace

	std::expected<OrderReview, std::string> OrderDesk::review(
		OrderAction action, std::shared_ptr<Arsenal const> inventory) const
	{
		if (!owner || owner->account.empty() || !owner->unresolved.empty() || !cards())
			return std::unexpected("Check the account before changing orders.");
		OrderReview plan;
		plan.title = order_choices(OrderField::bulk)[unsigned(action)];
		plan.base = owner;
		plan.reconcile = action == OrderAction::reconcile;
		if (plan.reconcile)
		{
			if (!inventory || !inventory->observed) return std::unexpected("Waiting for Warframe inventory.");
			plan.inventory = std::move(inventory);
		}
		Selection ids;
		if (action == OrderAction::remove_filtered)
			for (auto& card : *cards()) ids.insert(card.row.id);
		if (action == OrderAction::remove_selected) ids = selected();
		bool visibility = action == OrderAction::show || action == OrderAction::hide;
		if (visibility) plan.changes.emplace_back(OrderVisibility{OrderSide::both, action == OrderAction::show});
		std::set<std::pair<std::string_view, std::optional<unsigned>>> seen;
		for (auto& row : owner->orders)
		{
			auto name = order_target(row, items.get()).name;
			auto variant = order_detail(row);
			if (!variant.empty()) name += " (" + variant + ")";
			if (visibility)
			{
				if (row.visible == (action == OrderAction::show)) continue;
			}
			else if (plan.reconcile)
			{
				if (row.side != OrderSide::sell) continue;
				auto owned = order_owned(items.get(), row);
				if (!owned || !seen.emplace(row.item, row.rank).second)
					return std::unexpected("Cannot verify separate stock for " + name + ".");
				if (*owned >= row.quantity) continue;
				auto per = row.per_trade.value_or(1);
				if (!per) return std::unexpected("Invalid lot size.");
				auto target = unsigned(*owned) / per * per;
				if (target)
				{
					auto adjusted = row;
					adjusted.quantity = target;
					plan.changes.emplace_back(std::move(adjusted));
				}
				else plan.changes.emplace_back(RemoveOrder{row.id});
				name += std::format(": {} to ", row.quantity) + (target ? std::to_string(target) : "remove");
			}
			else
			{
				if (!ids.contains(row.id)) continue;
				plan.changes.emplace_back(RemoveOrder{row.id});
			}
			plan.details.push_back(
				std::format("{}: {} ({} platinum)", row.side == OrderSide::sell ? "Sell" : "Buy", name, row.platinum));
		}
		if (plan.details.empty()) return std::unexpected("No matching orders to change.");
		return plan;
	}

	void Workbench::quick_change(MarketOrder row, bool add)
	{
		auto& page = account->value;
		if (market_busy() || !page || !page->unresolved.empty() || !std::ranges::contains(page->orders, row)) return;
		if (add)
		{
			auto lot = row.per_trade.value_or(1);
			if (!lot || lot > 1000000 - row.quantity) return;
			row.quantity += lot;
		}
		else row.visible = !row.visible;
		if (valid_order(row)) update({EditOrders{mutation_id(), page->account, page->cursor, std::move(row)}});
	}

	void Workbench::review_orders(OrderAction action)
	{
		if (market_busy() || orders.sequence) return;
		auto proposal = orders.review(action, arsenal->value);
		if (!proposal)
		{
			banner.set(std::move(proposal.error()));
			return;
		}
		validation.set("");
		order_edit_scroll.set(0);
		orders.proposal.set(std::make_shared<OrderReview>(std::move(*proposal)));
		navigate([](Navigation& n) { n.present(Layer::modal); });
	}

	void Workbench::confirm_orders()
	{
		auto plan = orders.proposal();
		if (!plan || orders.sequence || market_busy()) return;
		if (plan->base != account->value || (plan->reconcile && plan->inventory != arsenal->value))
		{
			validation.set("Orders or stock changed. Review again.");
			return;
		}
		orders.sequence.emplace(OrderSequence{plan, plan->base->orders, 0, {}});
		navigate([](Navigation& n) { n.escape(); });
		continue_orders(desktop.data());
	}

	void Workbench::continue_orders(DesktopState const& state)
	{
		if (!orders.sequence) return;
		auto& run = *orders.sequence;
		auto& plan = *run.plan;
		auto& page = state.account.value;
		auto stop = [&](std::string reason)
		{
			orders.sequence.reset();
			orders.progress.set("");
			banner.set(std::move(reason));
		};
		if (!page || page->account != plan.base->account || page->cursor.epoch != plan.base->cursor.epoch ||
			!page->unresolved.empty() || !state.account.error.empty() || !state.account_error.empty())
			return stop("Order changes stopped. Check the current account.");
		if (state.account_pending || state.account.loading) return;
		if ((plan.reconcile && plan.inventory != state.arsenal.value) || !same_orders(run.expected, *page))
			return stop("Orders or stock changed. Review remaining orders.");
		if (run.sent &&
			(!state.order || state.order->identity != run.receipt || state.order->state != EffectState::confirmed))
			return stop("Order change not confirmed. Review remaining orders.");
		if (run.sent == plan.changes.size()) return stop("Orders updated.");

		// Only a confirmed receipt followed by an exact full readback can grant
		// the next request. Never replay a batch on reconnect.
		auto& change = plan.changes[run.sent];
		run.receipt = mutation_id();
		if (!update({EditOrders{run.receipt, page->account, page->cursor, change}}))
			return stop("Order changes stopped. Check the current account.");
		if (auto* visibility = std::get_if<OrderVisibility>(&change))
		{
			for (auto& row : run.expected) row.visible = visibility->visible;
		}
		else if (auto* edit = std::get_if<MarketOrder>(&change))
		{
			*std::ranges::find(run.expected, edit->id, &MarketOrder::id) = *edit;
		}
		else if (auto* remove = std::get_if<RemoveOrder>(&change))
		{
			std::erase_if(run.expected, [&](auto& row) { return row.id == remove->id; });
		}
		++run.sent;
		orders.progress.set(std::format("Updating orders: {} of {}", run.sent, plan.changes.size()));
		market_busy.set(true);
	}
} // namespace retinue::wfgui
