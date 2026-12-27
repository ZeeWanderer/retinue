module;
#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <ranges>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:form_p;
import retinue.poe2.companion.presentation;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	constexpr Color paper{0xfa151415}, ink{0xffe0dbce}, brass{0xff94794f}, gold{0xffe4c78d};
	constexpr Color selected{0xff9ce4ab}, muted{0xffaca59c}, warning{0xffff996f}, stat{0xffa4aafa};
	constexpr Color pale{0xffffe3c7}, dim{0xff9f9d8a}, stone{0xff11110e}, edge{0xff474538}, blue{0xff8888ff};
	inline Color marker(std::string_view name)
	{
		static constexpr std::array names{"bright-red", "hot-pink", "vivid-purple", "lavender", "forest-green",
			"bright-green", "mint-green", "pale-green", "cyan", "royal-blue", "primary-blue", "sky-blue",
			"lemon-yellow", "deep-orange", "lime-yellow", "peach"};
		static constexpr Color colors[]{{0xffff0000}, {0xffff00c8}, {0xffcc00ff}, {0xffb179ff}, {0xff378500},
			{0xff4fba2e}, {0xff0dda70}, {0xff63ff8c}, {0xff08eaff}, {0xff2c5fce}, {0xff0077ff}, {0xff96b8f3},
			{0xfffff600}, {0xfffe7b00}, {0xffe2ff84}, {0xffffc081}};
		static_assert(names.size() == std::size(colors));
		for (unsigned i = 0; i < names.size(); ++i)
			if (name == names[i]) return colors[i];
		return {};
	}

	struct Art
	{
		static inline Assets const initial{};
	};
	struct Host
	{
		static constexpr Panels* initial = nullptr;
	};
	inline auto& host()
	{
		return *inherited<Host>();
	}
	struct WindowPane
	{
		static constexpr std::optional<Pane> initial{};
	};
	inline TradingWindow const& windowState()
	{
		auto& m = host().model();
		return m.pane_state(inherited<WindowPane>().value_or(m.foreground));
	}
	inline CurrencyArt& windowCurrencies()
	{
		return inherited<WindowPane>() == Pane::market ? host().market_currencies : host().currencies;
	}

	inline auto sprite(std::string const& name, double w, double h)
	{
		auto& frames = inherited<Art>()->frames;
		auto image = frames.find(name);
		if (image == frames.end()) return Image(session::Picture{}).resizable().frame({.width = w, .height = h});
		return Image(image->second).resizable().frame({.width = w, .height = h});
	}
	inline auto perform(auto operation, auto... args)
	{
		return host().actionIn(inherited<WindowPane>(), operation, args...);
	}
	inline auto selectPreference(auto operation)
	{
		return host().requestIn(inherited<WindowPane>(), operation);
	}
	inline auto pick(Picker picker, unsigned row = 0)
	{
		auto& p = host();
		return [&p, stamp = p.model->generation, pane = inherited<WindowPane>(), picker, row](Rect anchor)
		{
			p.model.update(
				[&](Model& model)
				{
					if (stamp != model.generation || (pane && *pane != model.foreground)) return false;
					model.front().anchor = anchor;
					model.status.clear();
					if (picker == Picker::condition) model.front().trade_view.option_row = row;
					model.pick(picker);
					return true;
				});
		};
	}
	inline auto caption(std::string text, Color color = dim, double size = 12, unsigned face = 3)
	{
		return Text(std::move(text)).font({.size = size, .family = face}).foregroundStyle(color);
	}
	inline auto exchange_mark(double width = 28)
	{
		paint::Path arrows;
		arrows.move(0, 2).line(7, 2).line(7, 0).line(11, 2.5).line(7, 5).line(7, 3).line(0, 3).close();
		arrows.move(11, 6).line(4, 6).line(4, 4).line(0, 6.5).line(4, 9).line(4, 7).line(11, 7).close();
		return Path{arrows}.fill(dim).frame({.width = 11, .height = 9}).width(width);
	}

	inline auto chevron(bool up = false)
	{
		auto y = [&](double v)
		{
			return (up ? 5 - v : v);
		};
		paint::Path shape;
		shape.move(0, y(1)).line(.8, y(.2)).line(4, y(3.4)).line(7.2, y(.2)).line(8, y(1)).line(4, y(5)).close();
		return Path{shape}.fill(dim).frame({.width = 8, .height = 5});
	}
	struct DropDownStyle
	{
		auto body(auto label, ButtonState state) const
		{
			return std::move(label)
			    .background(state.isPressed ? stone :
							state.isHovered ? Color{0xff23221d} :
											  Color{0xff171512},
					{.cornerRadius = 4})
			    .border(edge, {.cornerRadius = 4});
		}
	};
	inline std::string option_label(Trade const& t, Picker picker)
	{
		auto& d = t.draft;
		auto& key = picker == Picker::currency ? d.currency : picker == Picker::indexed ? d.indexed : d.status;
		auto group = picker == Picker::currency ? "currency" : picker == Picker::indexed ? "indexed" : "status";
		if (t.exchange && picker == Picker::status) return key == "online" ? "Online" : "Any status";
		for (auto& opt : t.options)
			if (opt.id == key && opt.group == group && !opt.label.empty())
			{
				if (picker == Picker::currency && opt.label.ends_with(" Equivalent"))
					return opt.label.substr(0, opt.label.size() - 11) + " equiv.";
				return opt.label;
			}
		auto option = picker == Picker::currency ? SearchOption::price :
		              picker == Picker::indexed  ? SearchOption::listed :
		                                           SearchOption::status;
		if (!t.exchange || !key.empty())
			for (auto choice : search_choices(option))
				if (choice.id == key) return std::string(choice.label);
		if (!key.empty()) return key;
		return picker == Picker::currency ? "Any currency" : picker == Picker::indexed ? "Any time" : "Any status";
	}
	inline auto dropdown(std::string text, Picker kind, double width, double height = 33, unsigned row = 0)
	{
		return Button(pick(kind, row))
		{
			HStack()
			{
				caption(text, dim, height > 24 ? 14 : 12)
					.minimumScaleFactor(.85)
					.frame({.width = (width - 28), .height = height, .alignment = Alignment::leading})
					.clipped();
				chevron().width(16);
			}
			.frame({.width = width, .height = height});
		}
		.buttonStyle(DropDownStyle{});
	}

	struct PanelButton
	{
		int width;
		Color tone = ink;
		Color disabledTone = tone;

		auto body(Text label, ButtonState state) const
		{
			auto fill = state.isPressed ? Color{0xff494638} : state.isHovered ? Color{0xff3b372b} : Color{0xff22201a};
			return std::move(label)
			    .font({.size = 12, .family = 3})
			    .foregroundStyle(state.isEnabled ? tone : disabledTone)
			    .minimumScaleFactor(.9)
			    .frame({.width = (width - 8), .height = 24})
			    .clipped()
			    .padding(Edge::horizontal, 4)
			    .background(fill, {.cornerRadius = 2})
			    .border(edge, {.cornerRadius = 2});
		}
	};

	struct PreferenceStyle
	{
		int width = 264;
		auto body(Text label, bool enabled, ButtonState state) const
		{
			return PanelButton{width}.body(std::move(label).appending(enabled ? ": on" : ": off"), state);
		}
	};

	struct PanelTab
	{
		int width;
		auto body(Text label, bool active, ButtonState state) const
		{
			return PanelButton{width, active ? gold : ink}.body(std::move(label), state);
		}
	};

	struct IconButton
	{
		bool floating{}, close{};
		auto body(auto icon, ButtonState state) const
		{
			auto fill = state.isPressed ? (close ? Color{0xffb52c2c} : Color{0xff494638}) :
			            state.isHovered ? (close       ? Color{0xffef4343} :
											  floating ? Color{0xf0161512} :
														 Color{0xff161512}) :
			            floating        ? Color{0x80161512} :
			                              Color{};
			return std::move(icon)
			    .frame({.width = 28, .height = 28})
			    .background(fill, {.cornerRadius = floating ? 3. : 0.});
		}
	};

	inline auto closeButton(auto action)
	{
		return Button(std::move(action))
		{
			sprite("close", 16, 16);
		}
		.buttonStyle(IconButton{.close = true}).help("Close");
	}

	struct RowButton
	{
		Color idle{};
		auto body(auto label, ButtonState state) const
		{
			return std::move(label).background(state.isPressed ? Color{0xff494438} :
											   state.isHovered ? Color{0xff35332b} :
																 idle);
		}
	};

	struct TextAction
	{
		Color idle = dim;
		auto body(auto label, ButtonState state) const
		{
			return std::move(label).foregroundStyle(state.isPressed ? ink : state.isHovered ? pale : idle);
		}
	};

	// The filter owns the hit area, but only the label carries the selection.
	inline auto filter_label(auto label, bool included, ButtonState state)
	{
		auto fill = state.isHovered ? (included ? Color{0x1fffffff} : Color{0x14ffffff}) :
		            included        ? Color{0x29ffffff} :
		                              Color{};
		return std::move(label).padding(Edge::horizontal, 4).background(fill);
	}
	struct ItemChoice
	{
		bool included;
		double width = 400;
		double height = 20;
		auto body(auto label, ButtonState state) const
		{
			return filter_label(std::move(label), included, state).frame({.width = width, .height = height});
		}
	};

	inline auto styled_input(auto value, double width, std::string prompt)
	{
		return TextField(value, {12, ink, 3})
		    .prompt(caption(std::move(prompt)), Alignment::center)
		    .frame({.width = (width - 12), .height = 26, .alignment = Alignment::leading})
		    .padding(Edge::horizontal, 6)
		    .background({0xff171512}, {.cornerRadius = 4})
		    .border(edge, {.cornerRadius = 4});
	}
	inline auto input(Binding<std::string> value, double width, std::string prompt = {})
	{
		return styled_input(value, width, std::move(prompt));
	}
	inline auto input(unsigned key, double width, std::string initial = {}, std::string prompt = {})
	{
		return input(host().field(key, std::move(initial), inherited<WindowPane>()), width, std::move(prompt));
	}
	inline auto finder_input(double width, std::string initial, std::string prompt = {})
	{
		auto& window = windowState();
		window.finder_editor.sync(host().field(query, std::move(initial), inherited<WindowPane>()));
		return styled_input(window.finder_editor, width, std::move(prompt)).focused(window.finder_focus, query);
	}
	inline auto market_control(auto control, unsigned key)
	{
		return std::move(control).focused(windowState().finder_focus, key).scrollTarget(key);
	}
	inline auto limits(unsigned key, trade::Bounds const& value)
	{
		return HStack({.spacing = 4})
		{
			market_control(input(key, 58, amount(value.min), "Min"), key);
			market_control(input(key + 1, 58, amount(value.max), "Max"), key + 1);
		};
	}
	inline auto indices(std::size_t count)
	{
		return std::views::iota(0u, unsigned(count));
	}
	template <class T, class F>
	auto rows(T const& values, F make)
	{
		return ForEach(indices(values.size()), std::identity{}, [&](unsigned i) { return make(values[i], i); });
	}
	inline auto section(std::string title, double width, Color color = ink, double size = 12)
	{
		return caption(std::move(title), color, size)
		    .minimumScaleFactor(.85)
		    .frame({.width = width, .height = 24, .alignment = Alignment::leading})
		    .clipped();
	}
	inline auto rule(double width)
	{
		return Rectangle{}.fill(edge).frame({.width = width, .height = 1});
	}
} // namespace retinue::poe2::companion::views
