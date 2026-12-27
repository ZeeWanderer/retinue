module;
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:range_input_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct RangeInput : View
	{
		unsigned key;
		std::string initial;
		bool active;
		bool operator==(RangeInput const&) const = default;
		auto body() const
		{
			auto value = host().field(key, initial, inherited<WindowPane>());
			return TextField(value, {12, active ? ink : Color{0xff908e80}, 3})
			    .prompt(caption(key % 2 ? "Max" : "Min", dim))
			    .frame({.width = 47, .height = 18, .alignment = Alignment::leading})
			    .frame({.width = 57, .height = 19})
			    .background(active ? Color{0xff171512} : Color{0xff302e2b}, {.cornerRadius = 3})
			    .border(edge, {.cornerRadius = 3});
		}
	};

	inline auto range(unsigned key, trade::Bounds value, bool active)
	{
		return HStack({.spacing = 2})
		{
			RangeInput{.key = key, .initial = amount(value.min), .active = active};
			RangeInput{.key = key + 1, .initial = amount(value.max), .active = active};
		};
	}
} // namespace retinue::poe2::companion::views
