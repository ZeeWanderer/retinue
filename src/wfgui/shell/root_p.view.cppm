module;
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <chrono>

module retinue.wfgui.app:root_p;
import :model;
import :style_p;
import :title_p;
import :workspace_p;
import :item_menu_p;
import :order_menu_p;
import :filter_menu_p;
import :rail_p;
import :picker_p;
import :review_p;
import :editor_p;
import :card_overlay_p;
import :settings_p;
import :confirm_cleanup_p;
import :alert_menu_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Root : View
	{
		auto body() const
		{
			auto w = app();
			auto screen = w->screen();
			auto& n = w->navigation();
			double width = screen.width / screen.scale, height = screen.height / screen.scale;
			constexpr double right = Workspace::railWidth;
			constexpr double radius = 428;
			auto docked = n.visible() && !n.drawer();
			auto motion = Animation{std::chrono::milliseconds(170), Curve::ease_in_out};
			auto dismiss = [w]
			{
				if (w->menu()) return w->dismiss_menu();
				w->navigate([](Navigation& n) { n.outside_press(); });
			};
			return ZStack(Alignment::topLeading)
			{
				ZStack(Alignment::topLeading)
				{
					VStack()
					{
						Title{.width = width}.focusSection().inspectionID<"titlebar">();
						Workspace{.size = {width - 12, height - 46},
							.page = n.page(),
							.left = n.compact() ? 0. : 1.,
							.right = docked ? 1. : 0.,
							.docked = docked}
							.animation(motion, n.rail_toggles())
							.padding({.top = 6});
					}
					.frame({.width = width, .height = height, .alignment = Alignment::top}).background()
					{
						// Keep the title's radial tint continuous through the gutter and navigation rail.
						Rectangle{}.fill(canvas).overlay(Alignment::topLeading)
						{
							Circle{}
								.fill({0xff141d32})
								.frame({.width = radius * 2, .height = radius * 2})
								.innerShadow(
									canvas, {.blur = radius * .6, .spread = radius / 2, .cornerRadius = radius})
								.offset({7 - radius, 3 - radius});
						}
						.blocksPointerEvents().allowsHitTesting(n.drawer() || n.layer() != Layer::none);
					}
					.covered(n.drawer(), dismiss);
					Group()
					{
						if (n.drawer())
						{
							RightRail{.size = {right, height - 46}}
								.focusSection({.isDefault = true})
								.clipped()
								.inspectionID<"right-rail">()
								.border(hover, {.cornerRadius = 10})
								.padding({.top = 46, .leading = width - right - 6});
						}
					}
					.transition({.insertion = {.offset = {right + 6, 0}, .fade = false}});
				}
				.animation(motion, n.drawer()).covered(n.layer() != Layer::none, dismiss);
				if (w->menu())
				{
					if (auto item = std::get_if<ItemActions>(&w->menu()->subject); item)
					{
						ItemMenu{.actions = *item, .anchor = w->menu()->anchor, .area = {width, height}};
					}
					else if (auto sort = std::get_if<SortChoice>(&w->menu()->subject); sort)
					{
						OrderMenu{.choice = *sort, .anchor = w->menu()->anchor, .area = {width, height}};
					}
					else if (auto sheet = std::get_if<FilterSheet>(&w->menu()->subject); sheet)
					{
						FilterMenu{.sheet = *sheet};
					}
					else if (auto alert = std::get_if<AlertChoice>(&w->menu()->subject); alert)
					{
						AlertMenu{.choice = *alert, .anchor = w->menu()->anchor, .area = {width, height}};
					}
					else if (auto picker = std::get_if<OrderMenuState>(&w->menu()->subject); picker)
					{
						MarketPicker{.choice = *picker, .anchor = w->menu()->anchor, .area = {width, height}};
					}
				}
				if (n.layer() == Layer::modal)
				{
					if (w->cleanup())
					{
						ConfirmCleanup{.usage = w->cleanup()}
							.frame({.width = width, .height = height})
							.background({0x90050912});
					}
					else if (w->orders.proposal())
					{
						OrderReviewPanel{.plan = w->orders.proposal()}
							.frame({.width = width, .height = height})
							.background({0x90050912});
					}
					else
					{
						Editor{}.frame({.width = width, .height = height}).background({0x90050912});
					}
				}
				if (n.page() == Page::builds && !w->planner.draft() && n.layer() != Layer::modal && !w->menu())
				{
					CardOverlay{.area = {width, height}};
				}
				HelpOverlay(std::chrono::milliseconds(600),
					[width, height](std::string const& text, Rect anchor)
					{
						return Text(text)
						    .font(13)
						    .foregroundStyle(ink)
						    .multiline()
						    .frame({.maxWidth = 380})
						    .padding(Edge::horizontal, 9)
						    .padding(Edge::vertical, 6)
						    .background(canvas, {.cornerRadius = 5})
						    .border(hover, {.cornerRadius = 5})
						    .anchored({anchor, HorizontalAlignment::center, 5}, {width, height}, 5);
					});
			}
			.layoutScale(screen.scale)
				.frame({.width = screen.width, .height = screen.height, .alignment = Alignment::topLeading})
				.clipped();
		}
	};
} // namespace retinue::wfgui::views
