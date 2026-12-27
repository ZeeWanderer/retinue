module;
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <cstdint>

module retinue.wfgui.app:style_p;
import :model;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct App
	{
		static constexpr Workbench* initial = nullptr;
	};
	inline Workbench* app()
	{
		return inherited<App>();
	}

	constexpr Color canvas{0xff101623}, panel{0xff171e30}, tile{0xff20283e}, hover{0xff303b55}, accent{0xff6434b9},
		bright{0xff996fea}, ink{0xfff1f3fa}, muted{0xffaab2c2}, gold{0xffffd552}, green{0xff80e9a1}, red{0xffff878c};

	constexpr Color component_ready{0x786e9b68}, component_empty{0x12ffffff}, component_glow{0xff46d234};

	inline auto icon(std::string_view name, double size)
	{
		auto& icons = app()->resources.icons;
		auto entry = icons.find(name);
		auto image = entry == icons.end() ? Image(session::Picture{}) : Image(entry->second);
		auto picture = std::move(image).scaledToFit().frame({.width = size, .height = size});
		bool tint = name == "ui/panel-left" || name == "ui/panel-right" || name == "ui/zoomin" || name == "ui/zoomout";
		return ZStack()
		{
			if (tint)
			{
				Rectangle{}.fill(ink).frame({.width = size, .height = size}).mask()
				{
					picture;
				};
			}
			else
			{
				picture;
			}
		};
	}
	inline auto label(std::string text, double size = 14, Color tone = ink)
	{
		return Text(std::move(text))
		    .font(size)
		    .foregroundStyle(tone)
		    .truncationMode(TruncationMode::tail)
		    .minimumScaleFactor(.85);
	}

	struct Pill
	{
		double width{};
		bool active{};
		double height = 30;
		auto body(Text name, bool selected, ButtonState state) const
		{
			FrameOptions box{.height = height};
			if (width) box.width = width - 10;
			return std::move(name)
			    .font(14)
			    .minimumScaleFactor(.8)
			    .truncationMode(TruncationMode::tail)
			    .frame(box)
			    .padding(Edge::horizontal, width ? 5 : 16)
			    .background(state.isPressed ? bright :
							selected        ? accent :
							state.isHovered ? hover :
											  tile,
					{.cornerRadius = height / 2})
			    .border(ink, {.width = state.isKeyboardFocused ? 1. : 0., .cornerRadius = height / 2})
			    .opacity(state.isEnabled ? 1. : .45);
		}
		auto body(Text name, ButtonState state) const
		{
			return body(std::move(name), active, state);
		}
	};

	struct Tint
	{
		Color normal{};
		double radius = 6;
		auto body(auto content, ButtonState state) const
		{
			return std::move(content)
			    .background(state.isPressed ? accent :
							state.isHovered ? hover :
											  normal,
					{.cornerRadius = radius})
			    .border(ink, {.width = state.isKeyboardFocused ? 1. : 0., .cornerRadius = radius})
			    .opacity(state.isEnabled ? 1. : .45);
		}
	};
	inline auto tool(std::string_view name, std::string help, auto action, double size = 30, Tint style = {})
	{
		return Button(action)
		{
			icon(name, size * .58).frame({.width = size, .height = size});
		}
		.buttonStyle(style).help(std::move(help));
	}
	inline auto counter(std::string_view image, std::string text, double size = 14)
	{
		return HStack({.spacing = 3})
		{
			label(std::move(text), size);
			icon(image, size + 2);
		};
	}
	struct PlannerSearch
	{
		static constexpr BuildSearch* initial = nullptr;
	};
	inline auto field(Binding<std::string> binding, double width)
	{
		auto search = inherited<PlannerSearch>();
		if (search) search->editor.sync(binding);
		return Group()
		{
			if (search)
			{
				TextField(search->editor, {.size = 15}).focused(search->editing);
			}
			else
			{
				TextField(binding, {.size = 15});
			}
		}
		.frame({.width = width - 16, .height = 30, .alignment = Alignment::leading})
			.padding(Edge::horizontal, 8)
			.background(canvas, {.cornerRadius = 5})
			.border(hover, {.cornerRadius = 5});
	}
	inline auto number_field(Binding<std::string> binding, double width, IntegerSteps steps)
	{
		return HStack({.spacing = 2})
		{
			field(binding, width - 24);
			Stepper(binding, steps, {.foreground = ink, .background = tile, .hover = hover, .pressed = accent});
		};
	}
	inline auto thumbnail(ui::ImageResource const& pin, double side)
	{
		return Image(pin).scaledToFit().frame({.width = side, .height = side});
	}
	inline auto material_icon(auto image, double side, bool ready)
	{
		return std::move(image)
		    .clipShape(Circle{})
		    .padding(2)
		    .background(ready ? component_ready : component_empty, {.cornerRadius = side / 2})
		    .innerShadow(ready ? component_glow : Color{0}, {.blur = 4, .spread = 1, .cornerRadius = side / 2});
	}
	inline auto material(ui::ImageResource const& pin, double side, bool ready)
	{
		return material_icon(thumbnail(pin, side - 4), side, ready);
	}
	inline std::string amount(std::uint64_t n)
	{
		if (n < 1000) return std::to_string(n);
		auto unit = n >= 1000000000 ? 1000000000 : n >= 1000000 ? 1000000 : 1000;
		auto digits = n * 10 / unit;
		return std::to_string(digits / 10) + (digits < 100 && digits % 10 ? "." + std::to_string(digits % 10) : "") +
		       (unit == 1000       ? "K" :
				   unit == 1000000 ? "M" :
									 "B");
	}
	inline auto star(std::string id)
	{
		auto w = app();
		bool selected = w->favorite(id);
		return tool(
			selected ? "ui/favorite_active" : "ui/favorite", selected ? "Remove from favourites" : "Add to favourites",
			[w, id] { w->toggle_favorite(id); }, 26);
	}
	inline auto item_menu(ItemTarget item)
	{
		return [w = app(), item = std::move(item)](Rect box)
		{
			w->popup(item, box);
		};
	}
	inline auto target_button(ItemTarget const& item, auto content, std::string help = {})
	{
		auto open = item_menu(item);
		if (help.empty()) help = item.name;
		return Button(open)(std::move(content)).onContextMenu(open).help(std::move(help));
	}
} // namespace retinue::wfgui::views
