module;
#include <algorithm>
#include <compare>
#include <cstdint>
#include <functional>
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

namespace retinue::wfgui
{
	using service::MarketOrder;
	using service::OrderSide;

	std::vector<std::string_view> const& order_choices(OrderField field)
	{
		static const std::vector<std::string_view> choices[] = {{"All orders", "Sell orders", "Buy orders"},
			{"Public and hidden", "Public", "Hidden"},
			{"All items", "Misc", "Parts", "Sets", "Mods", "Arcanes", "Relics"},
			{"All stock", "In stock", "Insufficient", "Unknown stock"}, {"Name", "Price", "Quantity"},
			{"Invisible", "Automatic", "Online", "In game"},
			{"Show all orders", "Hide all orders", "Remove selected", "Remove filtered", "Reconcile sell orders"}};
		return choices[unsigned(field)];
	}

	unsigned OrderDesk::current(OrderField field) const
	{
		auto& f = filter();
		switch (field)
		{
		case OrderField::side: return f.side;
		case OrderField::visibility: return f.visibility;
		case OrderField::category: return f.category;
		case OrderField::stock: return f.stock;
		case OrderField::sort: return f.sort;
		default: return 0;
		}
	}

	void OrderDesk::choose(OrderField field, unsigned i)
	{
		if (i >= order_choices(field).size() || current(field) == i) return;
		auto f = filter();
		switch (field)
		{
		case OrderField::side: f.side = i; break;
		case OrderField::visibility: f.visibility = i; break;
		case OrderField::category: f.category = i; break;
		case OrderField::stock: f.stock = i; break;
		case OrderField::sort: f.sort = i; break;
		default: return;
		}
		filter.set(std::move(f));
		rebuild(true);
	}

	ui::Binding<std::string> OrderDesk::query()
	{
		return filter.binding<&OrderFilter::query>().onChange([this](auto const&) { rebuild(true); });
	}
	void OrderDesk::toggle(std::string const& id)
	{
		selected.update(
			[&](auto& rows)
			{
				if (!rows.erase(id)) rows.insert(id);
				return true;
			});
	}

	void OrderDesk::publish(DesktopState const& data)
	{
		comparisons.set(data.comparisons);
		if (owner == data.account.value && items == data.order_items.value) return;
		auto reset = owner && (!data.account.value || data.account.value->account != owner->account);
		if (reset)
		{
			filter.set({});
			editing.set(false);
			selected.set({});
		}
		else if (owner && owner != data.account.value && !selected().empty())
		{
			// Never leave an updated order selected on the strength of its ID alone.
			std::map<std::string_view, MarketOrder const*> previous;
			for (auto& row : owner->orders)
				if (selected().contains(row.id)) previous.emplace(row.id, &row);
			Selection keep;
			for (auto& row : data.account.value->orders)
			{
				auto it = previous.find(row.id);
				if (it != previous.end() && row == *it->second) keep.insert(row.id);
			}
			selected.set(std::move(keep));
		}
		owner = data.account.value;
		items = data.order_items.value;
		rebuild(reset);
	}

	void OrderDesk::rebuild(bool reset)
	{
		if (reset) offset.set(0);
		if (!owner || owner->account.empty()) return (void)cards.set({});
		auto& f = filter();
		auto rows = std::make_shared<std::vector<OrderCard>>();
		rows->reserve(owner->orders.size());
		auto fold = [](char c)
		{
			return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c;
		};
		for (auto& row : owner->orders)
		{
			if (f.side && (row.side == OrderSide::sell) != (f.side == 1)) continue;
			if (f.visibility && row.visible != (f.visibility == 1)) continue;
			auto target = order_target(row, items.get());
			if (!f.query.empty() && std::ranges::search(target.name, f.query, {}, fold, fold).empty()) continue;
			auto* entry = items && items->contains(row.item) ? &items->at(row.item) : nullptr;
			if (f.category && (!entry || unsigned(entry->category) + 1 != f.category)) continue;
			auto count = order_owned(items.get(), row);
			// A pointer press must not survive replacement of the accepted account snapshot.
			auto key = std::hash<std::string>{}(row.id) ^ owner->cursor.epoch ^
			           (owner->cursor.revision * 0x9e3779b97f4a7c15ULL);
			OrderCard card{row, std::move(target), count, key};
			if (f.stock == 1 && (!count || *count < row.quantity)) continue;
			if (f.stock == 2 && !card.missing()) continue;
			if (f.stock == 3 && count) continue;
			rows->push_back(std::move(card));
		}
		std::ranges::sort(*rows,
			[&](OrderCard const& a, OrderCard const& b)
			{
				auto cmp = f.sort == 1 ? a.row.platinum <=> b.row.platinum :
				           f.sort == 2 ? a.row.quantity <=> b.row.quantity :
				                         a.target.name <=> b.target.name;
				if (cmp == 0) return a.row.id < b.row.id;
				return f.descending ? cmp > 0 : cmp < 0;
			});
		cards.set(std::move(rows));
	}

	void Workbench::order_menu(OrderField field, ui::Rect anchor)
	{
		unsigned i =
			field == OrderField::presence && presence->value ? unsigned(presence->value->mode) : orders.current(field);
		popup(OrderMenuState{field, i}, anchor);
	}
	void Workbench::order_key(session::Key const& key)
	{
		auto next = *menu();
		auto& choice = std::get<OrderMenuState>(next.subject);
		auto last = unsigned(order_choices(choice.field).size() - 1);
		using enum session::Key::Code;
		switch (key.code)
		{
		case escape:
		case tab: navigate([](Navigation& n) { n.escape(); }); return;
		case enter:
		case space:
			if (!key.repeat && !key.alt && !key.control) order_choice(choice.highlighted);
			return;
		case home: choice.highlighted = 0; break;
		case end: choice.highlighted = last; break;
		case up:
			if (choice.highlighted) --choice.highlighted;
			break;
		case down:
			if (choice.highlighted < last) ++choice.highlighted;
			break;
		default: return;
		}
		menu.set(std::move(next));
	}
	void Workbench::order_choice(unsigned i)
	{
		if (!menu()) return;
		auto* choice = std::get_if<OrderMenuState>(&menu()->subject);
		if (!choice || i >= order_choices(choice->field).size()) return;
		auto field = choice->field;
		navigate([](Navigation& n) { n.escape(); });
		if (field == OrderField::presence)
		{
			auto& status = presence->value;
			auto mode = service::PresenceMode(i);
			if (!market_busy() && status && account->value && status->account == account->value->account &&
				(status->previous_mode || status->mode != mode || status->phase == service::PresencePhase::denied))
				update({service::SetPresence{status->account, status->cursor, mode}});
		}
		else if (field == OrderField::bulk) review_orders(OrderAction(i));
		else orders.choose(field, i);
	}
} // namespace retinue::wfgui
