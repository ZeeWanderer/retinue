module;
#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:whispers_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Whispers : View
	{
		double left, width, height;

		auto body() const
		{
			auto& hover = host().whisper();
			auto& m = host().model();
			auto group = m.outgoing_tab ? ReplyGroup::outgoing : ReplyGroup::incoming;
			auto& entries = m.files.settings.replies.entries(group);
			auto row = hover ? std::ranges::find(m.offers, hover->value, &InboxEntry::id) : m.offers.end();
			return Group()
			{
				if (!entries.empty() && row != m.offers.end() && row->outgoing() == m.outgoing_tab)
				{
					Rect anchor{left, hover->anchor.y, 322, hover->anchor.height};
					auto box = PopoverPlacement{anchor}.resolve({0, 0, width, height}, {322, 27. * entries.size()});
					VStack()
					{
						rows(entries,
							[&](auto& message, unsigned i)
							{
								auto expanded = m.expand_reply(row->offer, message);
								return Button(perform(&Model::send_reply, row->id, group, i))
								{
									caption(expanded, ink, 12)
										.minimumScaleFactor(.9)
										.frame({.width = 306,
											.height = box.height / entries.size(),
											.alignment = Alignment::leading})
										.clipped()
										.padding(Edge::horizontal, 8);
								}
								.buttonStyle(RowButton{stone});
							});
					}
					.background(stone).border(edge).id(row->id).hoverContent(*hover).offset({box.x, box.y});
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
