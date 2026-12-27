module;
#include <algorithm>
#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:choices_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :skeleton_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Choices : View
	{
		auto body() const
		{
			auto& m = windowState();
			auto& t = m.trade_view;
			return VStack()
			{
				if (m.filter_at != Time{} || t.busy(Interest::catalog))
				{
					auto count = m.pending_rows ? std::min(m.pending_rows, Panels::finder_rows) : Panels::finder_rows;
					pending_lines(
						[count](Skeleton bars)
						{
							return VStack()
							{
								ForEach(indices(count), std::identity{},
									[bars](unsigned i)
									{
										return HStack()
										{
											bars.line(128 + 28 * (i % 3), 16)
												.frame({.width = 232, .alignment = Alignment::leading});
											bars.line(64, 14).frame({.width = 152, .alignment = Alignment::leading});
										}
										.frame({.width = 392, .height = 28});
									});
							};
						});
				}
				if (t.catalog)
				{
					auto const& table = *t.catalog;
					auto cursor = m.current_suggestion();
					auto key = [&](unsigned i)
					{
						return choice_key(table.revision, i);
					};
					VStack()
					{
						if (table.choices.empty())
						{
							section("No matches", 388);
						}
						ForEach(indices(table.choices.size()), key,
							[&](unsigned i)
							{
								auto& choice = table.choices[i];
								bool base = t.picker == Picker::base;
								bool named = base && !choice.label.empty() && choice.label != choice.id;
								bool chosen = t.currency_side() && std::ranges::contains(t.side(t.picker), choice.id);
								bool opposite = t.opposite_currency(choice.id);
								auto subtitle = base     ? (named ? choice.id : "Base") :
								                chosen   ? "Selected" :
								                opposite ? (t.picker == Picker::have ? "In Want" : "In Have") :
								                           choice.group;
								auto row = HStack()
								{
									section(choice.label.empty() ? choice.id : choice.label, 232,
										opposite ? dim :
										named    ? gold :
												   ink);
									section(subtitle, 152, chosen ? pale : dim, 11);
								}
								.frame({.width = 392, .height = 28});
								return Group()
								{
									if (opposite)
									{
										std::move(row);
									}
									else
									{
										Button(perform(&Model::choose_row, table.revision, i))
										{
											std::move(row);
										}
										.buttonStyle(RowButton{cursor == i ? Color{0xff494438} :
															   chosen      ? Color{0xff303127} :
															   i % 2       ? stone :
																			 Color{0xff1a1915}})
											.scrollTarget(key(i));
									}
								};
							});
						if (bool(table.next))
						{
							auto i = unsigned(table.choices.size());
							Button("More", perform(&Model::choose_row, table.revision, i))
								.buttonStyle(PanelButton{392, cursor == i ? gold : ink})
								.scrollTarget(key(i))
								.id(key(i));
						}
					};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
