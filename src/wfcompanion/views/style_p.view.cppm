module;
#include <string>
#include <utility>

module retinue.wf.overlay:style_p;
import :model;

namespace retinue::wf::views
{
	using namespace ui;

	struct Artwork
	{
		static inline Assets const initial{};
	};

	constexpr Color shell{0xff131923}, card{0xff20283e}, footer{0xff171e30};
	constexpr Color gold{0xffe4d21b}, muted{0xffb8c4d9};

	inline auto icon(Icon id, double size)
	{
		auto& art = *inherited<Artwork>();
		// The vaulted image has a wide transparent margin.
		auto width = (id == Icon::vaulted ? 1.4 : 1.) * size;
		return Image(art[id])
		    .resizable()
		    .frame({.width = width, .height = width})
		    .frame({.width = size, .height = size});
	}

	inline auto balance(Icon id, std::string label, double size)
	{
		return HStack({.spacing = size * .25})
		{
			Text(std::move(label)).font(size);
			icon(id, size * 1.15);
		};
	}

	inline auto instructions(bool active)
	{
		return Text(active ? "Press Ctrl + Tab or click outside to return to the game" :
							 "Press Ctrl + Tab to interact with the overlay");
	}
} // namespace retinue::wf::views
