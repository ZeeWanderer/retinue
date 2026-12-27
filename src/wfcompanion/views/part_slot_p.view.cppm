module;
#include <string>
#include <utility>

module retinue.wf.overlay:part_slot_p;
import :model;
import :style_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct PartSlot : View
	{
		Part part;
		bool operator==(PartSlot const&) const = default;

		auto body() const
		{
			auto bg = part.owned >= part.required ? Color{0xb5316330} : Color{0x26ffffff};
			return Image(part.picture())
			    .scaledToFit()
			    .frame({.width = 38, .height = 38})
			    .clipShape(Circle{})
			    .padding(2)
			    .background(bg, {.cornerRadius = 21})
			    .border(part.current ? gold : Color{}, {.width = 2, .cornerRadius = 21})
			    .overlay(Alignment::bottomTrailing)
			{
				Text(std::to_string(part.owned))
					.font(16)
					.padding(Edge::horizontal, 4)
					.height(21)
					.background({0xba000000}, {.cornerRadius = 5});
			};
		}
	};
} // namespace retinue::wf::views
