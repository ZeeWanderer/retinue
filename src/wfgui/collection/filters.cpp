module;
#include <algorithm>
#include <optional>
#include <span>
#include <variant>
#include <xkbcommon/xkbcommon-keysyms.h>

module retinue.wfgui.app;

namespace retinue::wfgui
{

	bool Workbench::capture_keyboard() const
	{
		return menu().has_value();
	}

	void Workbench::open_sort(Page page, ui::Rect anchor)
	{
		if ((page != Page::inventory && page != Page::relics) || navigation->page() != page ||
			navigation->layer() != Layer::none || navigation->drawer())
			return;
		auto& m = collection(page);
		auto& f = m.filter();
		m.sortButton.set(false);
		m.sortFocus.set(f.ordering(page).sort);
		popup(SortChoice{page, f.category}, anchor);
	}

	void Workbench::choose_sort(SortChoice owner, Sort sort)
	{
		if (!menu()) return;
		auto choice = std::get_if<SortChoice>(&menu()->subject);
		if (!choice || *choice != owner) return;
		auto& m = collection(owner.page);
		if (m.filter->category != owner.category ||
			!std::ranges::contains(orderings(owner.page, owner.category), sort, &Ordering::sort))
			return;
		m.edit(
			[=](Filter& f)
			{
				if (f.sort == sort) return;
				f.sort = sort;
				if (owner.page == Page::relics) f.descending = sort != Sort::name;
			});
		dismiss_menu();
	}

	void Workbench::sort_key(session::Key const& key)
	{
		auto choice = std::get<SortChoice>(menu()->subject);
		auto& m = collection(choice.page);
		using enum session::Key::Code;
		if (key.code == escape || key.code == tab) return dismiss_menu();
		if (key.code == enter || key.code == space)
		{
			if (m.sortFocus()) choose_sort(choice, *m.sortFocus());
			return;
		}
		auto options = orderings(choice.page, choice.category);
		auto current = m.sortFocus().value_or(m.filter->ordering(choice.page).sort);
		auto i = std::ranges::find(options, current, &Ordering::sort) - options.begin();
		if (auto next = session::choice_index(key, unsigned(i), unsigned(options.size())))
			m.sortFocus.set(options[*next].sort);
	}

	bool Workbench::filter_available(Facet facet) const
	{
		if (facet != Facet::mastery) return true;
		auto& stock = arsenal->value;
		return stock && stock->profile && stock->profile->level.has_value();
	}

	void Workbench::open_filters(Page page, ui::Rect anchor)
	{
		if (navigation->page() != page || navigation->layer() != Layer::none || navigation->drawer()) return;
		auto& m = collection(page);
		auto rows = facets(page, m.filter->category);
		auto& s = screen();
		ui::Rect bounds{8, 8, s.width / s.scale - 16, s.height / s.scale - 16};
		auto height = std::min(500., FilterSheet::chrome + rows.size() * FilterSheet::row);
		auto box = ui::PopoverPlacement{anchor, ui::HorizontalAlignment::trailing, 8}.resolve(bounds, {276, height});
		m.filterButton.set(false);
		m.reveal_filter(FilterSheet::first);
		popup(FilterSheet{page, m.filter->category, box}, anchor);
	}

	void Workbench::choose_filter(unsigned id)
	{
		if (!menu()) return;
		auto sheet = std::get_if<FilterSheet>(&menu()->subject);
		if (!sheet || !id) return;
		auto page = sheet->page;
		auto& m = collection(page);
		if (id == FilterSheet::close) return dismiss_menu();
		if (m.filter->category != sheet->category) return;
		auto list = facets(page, sheet->category);
		auto row = (id - FilterSheet::first) / 2;
		if (id == FilterSheet::choice(list.size(), true) && m.active_filters(page))
		{
			m.edit(
				[&](Filter& f)
				{
					for (auto facet : list) f.options[unsigned(facet)].reset();
				});
			m.reveal_filter(FilterSheet::first);
		}
		else if (row < list.size() && filter_available(list[row]))
		{
			m.edit(
				[&](Filter& f)
				{
					auto& choice = f.options[unsigned(list[row])];
					bool positive = id == FilterSheet::choice(row, true);
					if (choice == positive) choice.reset();
					else choice = positive;
				});
		}
	}

	void Workbench::filter_key(session::Key const& key)
	{
		if (!menu()) return;
		auto sheet = std::get_if<FilterSheet>(&menu()->subject);
		if (!sheet) return;
		auto& m = collection(sheet->page);
		if (key.control && key.symbol == XKB_KEY_f)
		{
			navigate([](Navigation& n) { n.escape(); });
			m.find();
			return;
		}
		using enum session::Key::Code;
		auto id = m.filterFocus();
		if (key.code == escape) return dismiss_menu();
		if (key.code == enter || key.code == space) return choose_filter(id);
		auto list = facets(sheet->page, sheet->category);
		auto count = unsigned(list.size());
		auto clear = FilterSheet::choice(count, true);
		bool any = m.active_filters(sheet->page);
		// Close and Clear bracket the matrix. Tab visits both buttons in
		// each available row, while vertical movement preserves the column.
		auto eligible = [&](unsigned row)
		{
			if (!row) return true;
			if (row > count) return any;
			return filter_available(list[row - 1]);
		};
		if (key.code == tab && !key.alt && !key.control)
		{
			do
			{
				if (key.shift) id = id <= FilterSheet::close ? clear : id - 1;
				else id = id >= clear ? FilterSheet::close : id + 1;
			} while (!eligible(id / 2));
		}
		else if ((key.code == left || key.code == right) && !key.shift && !key.alt && !key.control)
		{
			if (id < FilterSheet::first || id >= clear) return;
			id ^= 1;
		}
		else
		{
			auto row = session::choice_index(key, id / 2, count + 2, eligible);
			if (!row) return;
			if (!*row) id = FilterSheet::close;
			else if (*row > count) id = clear;
			else id = FilterSheet::choice(*row - 1, key.code != end && (id == FilterSheet::close || !(id % 2)));
		}
		if (id >= FilterSheet::first && id < clear) return m.reveal_filter(id);
		m.filterFocus.set(id);
	}
} // namespace retinue::wfgui
