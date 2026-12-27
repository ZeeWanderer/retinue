module;
#include <algorithm>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:note_content_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct NoteContentView : View
	{
		auto body() const
		{
			auto& c = host().model->content;
			return VStack({.spacing = 5, .alignment = HorizontalAlignment::leading})
			{
				if (!c.error.empty())
				{
					caption(c.error, warning).multiline().frame({.width = 496, .alignment = Alignment::leading});
				}
				else if (c.image)
				{
					auto h = std::min(446., 496. * c.image->height() / c.image->width());
					Image(*c.image).scaledToFit().frame({.width = 496, .height = h});
				}
				else if (host().model->editing->image)
				{
					section("Loading image...", 496);
				}
				else
				{
					rows(c.blocks,
						[](auto& block, unsigned)
						{
							using Kind = NoteBlock::Kind;
							bool heading = block.kind == Kind::heading;
							return Group()
							{
								if (block.kind == Kind::rule)
								{
									rule(496);
								}
								else
								{
									caption(block.text, heading ? pale : ink, heading ? 17 : 13, heading ? 2 : 3)
										.multiline()
										.frame({.width = 496, .alignment = Alignment::leading})
										.background(block.kind == Kind::code ? stone : Color{});
								}
							};
						});
				}
			}
			.padding(8).background({0xff171512});
		}
	};
} // namespace retinue::poe2::companion::views
