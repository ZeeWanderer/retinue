module;
#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

module retinue.wfgui.app;

namespace retinue::wfgui
{
	ItemActions ItemActions::part(Card const& card, unsigned index)
	{
		auto& parts = card.equipment->components;
		auto& p = parts[index];
		unsigned occurrence = 0;
		for (unsigned i = 0; i < index; ++i) occurrence += parts[i].id == p.id;
		bool owned_relic = card.observed && p.relic_probability > 0;
		// A partially filled repeat can only offer the remainder of this stack.
		auto available = p.allocated == p.required ? p.owned : p.allocated;
		return {{p.id, p.name, p.slug, p.recipes, {}, p.slug.empty() && p.tradable},
			Ingredient{card.id(), occurrence, available, p.blueprints, p.required, card.observed,
				p.relic_drop || owned_relic, owned_relic}};
	}

	std::vector<ItemAction> ItemActions::choices() const
	{
		using enum ItemAction;
		std::vector<ItemAction> result{favorite, foundry};
		if (!ingredient || ingredient->relic_drop) result.push_back(relics);
		if (!ingredient || marketable()) result.push_back(market);
		return result;
	}

	service::OrderSide ItemActions::side() const
	{
		if (ingredient && ingredient->observed && ingredient->owned >= ingredient->required)
			return service::OrderSide::buy;
		return service::OrderSide::sell;
	}

	std::string ItemActions::hint() const
	{
		auto text = item.name;
		if (ingredient)
		{
			auto& p = *ingredient;
			if (p.observed) text += std::format(" | {} / {}", p.owned, p.required);
			else text += std::format(" | {} required", p.required);
			if (p.observed && p.blueprints) text += " | Blueprint owned";
			if (p.owned_relic) text += " | In owned relics";
		}
		return text;
	}

	void Workbench::reconcile_item(Catalog const& page)
	{
		auto* current = std::get_if<ItemActions>(&menu()->subject);
		if (!current || !current->ingredient) return;
		auto& source = *current->ingredient;
		for (auto& card : *page.rows)
		{
			if (card.id() != source.parent) continue;
			auto& parts = card.equipment->components;
			unsigned occurrence = 0;
			for (unsigned i = 0; i < parts.size(); ++i)
			{
				if (parts[i].id != current->item.id || occurrence++ != source.occurrence) continue;
				auto next = ItemActions::part(card, i);
				if (std::ranges::contains(next.choices(), current->selected)) next.selected = current->selected;
				menu.set(Menu{std::move(next), menu()->anchor});
				return;
			}
			break;
		}
		navigate([](Navigation& n) { n.escape(); });
	}

	void Workbench::choose_item(ItemAction action)
	{
		if (!menu()) return;
		auto* current = std::get_if<ItemActions>(&menu()->subject);
		if (!current || !std::ranges::contains(current->choices(), action)) return;
		auto target = current->item;
		switch (action)
		{
		case ItemAction::favorite:
			toggle_favorite(target.id);
			if (!current->ingredient) navigate([](Navigation& n) { n.escape(); });
			break;
		case ItemAction::foundry:
		{
			auto& m = collection(Page::foundry);
			if (current->ingredient)
			{
				navigate([](Navigation& n) { n.foundry(); });
				m.edit([&](Filter& f) { f = Filter{.search = target.name}; });
				m.find();
			}
			else
			{
				navigate([&](Navigation& n) { n.foundry(target); });
				m.edit([](Filter& f) { f = Filter{}; });
			}
			break;
		}
		case ItemAction::relics: drops(Family::all, target); break;
		case ItemAction::market: prices(target, current->side()); break;
		}
	}

	void Workbench::item_key(session::Key const& key)
	{
		auto next = *menu();
		auto& current = std::get<ItemActions>(next.subject);
		using enum session::Key::Code;
		if (key.code == escape || key.code == tab || (key.control && key.symbol == XKB_KEY_f))
		{
			navigate([](Navigation& n) { n.escape(); });
			if (key.control && key.symbol == XKB_KEY_f && navigation->page() <= Page::relics)
				collection(navigation->page()).find();
			return;
		}
		if (key.code == enter || key.code == space)
		{
			if (!key.repeat && !key.alt && !key.control) choose_item(current.selected);
			return;
		}
		auto choices = current.choices();
		auto i = unsigned(std::ranges::find(choices, current.selected) - choices.begin());
		switch (key.code)
		{
		case up: current.selected = choices[(i + choices.size() - 1) % choices.size()]; break;
		case down: current.selected = choices[(i + 1) % choices.size()]; break;
		case home: current.selected = choices.front(); break;
		case end: current.selected = choices.back(); break;
		default: return;
		}
		menu.set(std::move(next));
	}
} // namespace retinue::wfgui
