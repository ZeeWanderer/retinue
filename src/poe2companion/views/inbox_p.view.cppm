module;
#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <ranges>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:inbox_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :offer_row_p;
import :whispers_p;
import :action_feedback_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Inbox : View
	{
		double width, height;

		struct Focus
		{
			unsigned id{};
			double top{}, step{}, height{};
			bool bottom{};
		};

		static Scroll queuePosition(Model const& m, unsigned count)
		{
			auto scroll = m.inbox_scroll;
			if (!m.selected || *m.selected >= m.offers.size() || !count) return scroll;
			auto& selection = m.offers[*m.selected];
			if (selection.outgoing() != m.outgoing_tab) return scroll;
			auto before = m.offers | std::views::take(*m.selected);
			auto row = unsigned(std::ranges::count(before, m.outgoing_tab, &InboxEntry::outgoing));
			bool bottom = m.files.settings.inbox.bottom_up;
			if (bottom) row = count - 1 - row;
			auto previous = ui::state<"ticket-focus">(Focus{});
			return scroll.onScrollGeometryChange(
				[previous, scroll, id = selection.id, row, count, bottom](ScrollGeometry g)
				{
					auto step = g.content / count;
					auto top = row * step;
					auto last = previous();
					previous.set({id, top, step, g.viewport, bottom});
					if (scroll.dragging()) return;
					// The user can scroll away from the keyboard target. A new whisper
					// may shift its row in a bottom-up queue without changing focus.
					auto offset = g.offset;
					if (last.id == id && std::abs(last.step - step) < .001 && last.height == g.viewport &&
						last.bottom == bottom)
						offset += top - last.top;
					else offset = std::clamp(g.offset, std::min(top, top + step - g.viewport), top);
					if (offset != g.offset) scroll.jump(offset, std::max(0., g.content - g.viewport));
				});
		}

		auto body() const
		{
			auto& m = host().model();
			auto& win = m.files.settings.inbox;
			auto travel = width - 322;
			auto located = m.located();
			auto incoming = std::ranges::count(m.offers, false, &InboxEntry::outgoing);
			auto outgoing = std::ptrdiff_t(m.offers.size()) - incoming;
			auto count = m.outgoing_tab ? outgoing : incoming;
			auto show_tabs = !win.compact || (incoming && outgoing);
			auto collapsed = m.folded || !count;
			TicketLayout layout{
				win.compact, m.stash_open || !m.combat || !win.collapse, m.stash_open && !m.outgoing_tab};
			auto chrome = (show_tabs ? 60. : 28.) + (located ? 28. : 0.);
			auto capacity = std::max(1., std::floor((height * win.height / 100 - chrome) / layout.height()));
			auto available = std::min(double(count), capacity) * layout.height();
			auto extent = collapsed ? 28. : chrome + available;
			// The inventory occupies the right side of a centered, at most 2.4:1 play area.
			auto inventory = std::min(width, (width + height * 2.4) / 2) - height * 8 / 13;
			auto stash_end = m.stash_open ? width - inventory : 0.;
			auto default_x = std::max(inventory - 322, stash_end);
			auto x = win.position ? travel * (*win.position)[0] / 65535 : default_x;
			auto inset = win.position ? height * (*win.position)[1] / 65535 : 0.;
			auto delta = host().moving_offer();
			auto at = [x = std::clamp(x, 0., travel), inset = std::min(inset, height - extent), travel,
						  limit = height - extent, bottom = win.bottom_up](Point d)
			{
				return Point{std::clamp(x + d.x, 0., travel), std::clamp(inset + (bottom ? -d.y : d.y), 0., limit)};
			};
			auto [left, gap] = at(delta);
			auto drag = DragGesture{}
			                .updating(host().moving_offer, [](DragValue d, Point& value) { value = d.translation(); })
			                .onEnded(
								[p = &host(), at, travel, height = height, owner = m.generation](DragValue d)
								{
									if (p->model->generation != owner || !p->model->show_offers()) return;
									auto [x, y] = at(d.translation());
									p->action(&Model::move_window, std::array{unsigned(std::round(x * 65535 / travel)),
																	   unsigned(std::round(y * 65535 / height))})();
								});
			auto tab = [&](std::string name, bool sent)
			{
				auto entries = sent ? outgoing : incoming;
				bool current = m.outgoing_tab == sent;
				return Button(perform(&Model::direction, sent))
				{
					caption(std::format("{} ({})", name, entries), current ? pale : dim, 13)
						.frame({.width = 161, .height = 32});
				}
				.buttonStyle(RowButton{current ? Color{0xff494638} : stone}).allowsHitTesting(entries != 0);
			};
			auto bar = HStack()
			{
				Button(perform(&Model::toggle_fold))
				{
					caption(collapsed ? "+" : "-", ink, 18, 2).frame({.width = 32, .height = 28});
				}
				.buttonStyle(RowButton{}).allowsHitTesting(count != 0);
				caption(std::format("PoE2 - Trade ({})", m.offers.size()))
					.frame({.width = 142, .height = 28})
					.gesture(std::move(drag), {.isEnabled = !win.pinned});
				Button("Clear", perform(&Model::clear_offers, m.sequence))
					.buttonStyle(PanelButton{54})
					.help("Clear all pending offers")
					.allowsHitTesting(!m.offers.empty())
					.id(m.sequence);
				Button(win.pinned ? "Unpin" : "Pin", perform(&Model::change_window, WindowEdit::pin))
					.buttonStyle(PanelButton{54});
				Button(perform(&Model::manage_offers))
				{
					sprite("settings", 16, 16);
				}
				.buttonStyle(IconButton{}).width(40);
			}
			.background(m.folded ? Color{((win.opacity * 255 / 100) << 24) | 0x171512} : Color{0xff171512});
			auto tickets = [&](auto const& offers)
			{
				auto group = m.outgoing_tab ? ReplyGroup::outgoing : ReplyGroup::incoming;
				bool replies = !m.files.settings.replies.entries(group).empty();
				return ForEach(offers,
					[&](auto& entry)
					{
						return Group()
						{
							if (entry.outgoing() == m.outgoing_tab)
							{
								OfferRow{.id = entry.id,
									.layout = layout,
									.entry = entry.offer,
									.received = entry.received,
									.selected_row = m.selected && *m.selected < m.offers.size() &&
									                m.offers[*m.selected].id == entry.id,
									.marked = m.marker == entry.id,
									.can_locate = entry.fits(24),
									.can_copy = !entry.search.item.empty(),
									.type_known = entry.search.type.has_value(),
									.has_type = entry.search.type && !entry.search.type->empty(),
									.has_replies = replies};
							}
						};
					});
			};
			auto tabs = [&]
			{
				return HStack()
				{
					tab("Incoming", false);
					tab("Outgoing", true);
				};
			};
			auto grid = [&]
			{
				bool forced = m.needs_quad(located->offer.tab);
				return HStack({.spacing = 4})
				{
					section(located->offer.tab, 100, dim);
					Button(located->grid.folder ? "In folder" : "No folder",
						perform(&Model::respond, OfferAction::folder, located->id))
						.buttonStyle(PanelButton{100});
					if (forced)
					{
						caption("Quad", dim).width(100).help("An offer on this tab is outside the standard grid");
					}
					else
					{
						Button(located->grid.quad ? "Quad" : "Standard",
							perform(&Model::respond, OfferAction::quad, located->id))
							.buttonStyle(PanelButton{100});
					}
				}
				.height(28);
			};
			auto list = [&]
			{
				return VStack()
				{
					if (located && win.bottom_up)
					{
						grid();
					}
					if (show_tabs && !win.bottom_up)
					{
						tabs();
					}
					ScrollView({{322, available}, 0, brass}, queuePosition(m, unsigned(count)))
					{
						VStack()
						{
							if (win.bottom_up)
							{
								tickets(m.offers | std::views::reverse);
							}
							else
							{
								tickets(m.offers);
							}
						};
					};
					if (show_tabs && win.bottom_up)
					{
						tabs();
					}
					if (located && !win.bottom_up)
					{
						grid();
					}
				};
			};
			auto inbox = VStack()
			{
				if (!collapsed && win.bottom_up)
				{
					list();
				}
				std::move(bar);
				if (!collapsed && !win.bottom_up)
				{
					list();
				}
			}
			.background(layout.expanded ? stone : Color{((win.opacity * 255 / 100) << 24) | 0x11110e})
				.border(edge)
				.blocksPointerEvents()
				.animation({std::chrono::milliseconds(180), Curve::ease_out}, collapsed)
				.padding({.top = win.bottom_up ? 0. : gap, .bottom = win.bottom_up ? gap : 0., .leading = left})
				.frame({.width = width,
					.height = height,
					.alignment = win.bottom_up ? Alignment::bottomLeading : Alignment::topLeading});
			return ZStack(Alignment::topLeading)
			{
				std::move(inbox);
				ActionFeedback{.width = width,
					.height = height,
					.avoid = {left, win.bottom_up ? height - gap - extent : gap, 322, extent}};
				if (!collapsed && layout.expanded)
				{
					Whispers{.left = left, .width = width, .height = height};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
