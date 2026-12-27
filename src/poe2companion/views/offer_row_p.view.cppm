module;
#include <chrono>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:offer_row_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct TicketLayout
	{
		bool compact, expanded, stash;
		bool operator==(TicketLayout const&) const = default;
		double header() const
		{
			return compact ? 21 : 24;
		}
		double item() const
		{
			return compact ? 25 : 32;
		}
		bool location() const
		{
			return expanded && (!compact || stash);
		}
		double height() const
		{
			return header() + item() + (location() ? 16 : 0) + (stash ? 26 : 0) + (expanded ? 30 : 0);
		}
	};

	struct OfferRow : View
	{
		unsigned id;
		TicketLayout layout;
		Offer entry;
		Time received;
		bool selected_row, marked, can_locate, can_copy, type_known, has_type, has_replies;
		bool operator==(OfferRow const&) const = default;

		auto body() const
		{
			bool outgoing = !entry.outgoing.empty();
			auto key = [&](std::string name, OfferAction cmd)
			{
				return Button(std::move(name), perform(&Model::respond, cmd, id)).buttonStyle(PanelButton{60});
			};
			auto foreground = entry.here ? selected : dim;
			bool position = !entry.tab.empty();
			auto search = [&](std::string text, OfferAction action)
			{
				return Button(std::move(text), perform(&Model::respond, action, id))
				    .buttonStyle(PanelButton{position ? 100 : 152});
			};
			auto focus = perform(&Model::respond, OfferAction::manage, id);
			return VStack()
			{
				Button(focus)
				{
					HStack()
					{
						section(entry.player, 212, foreground);
						Group()
						{
							if (entry.here)
							{
								caption("In Area", selected);
							}
							else
							{
								TimelineView(std::chrono::seconds(1),
									[start = received](auto)
									{
										auto age =
											std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - start)
												.count();
										return caption(std::format("{:02}:{:02}", age / 60, age % 60));
									});
							}
						}
						.width(96);
					};
				}
				.buttonStyle(RowButton{}).height(layout.header());
				Button(focus)
				{
					HStack()
					{
						section(entry.item, 172, ink, 13);
						exchange_mark();
						caption(entry.price.empty() ? "Unpriced" : entry.price, pale, 13)
							.minimumScaleFactor(.8)
							.frame({.width = 108, .height = layout.item()})
							.clipped();
					};
				}
				.buttonStyle(RowButton{});
				if (layout.location())
				{
					Button(focus)
					{
						caption(position ? std::format("{}  \u00b7  Column {}  \u00b7  Row {}", entry.tab, entry.column,
											   entry.row) :
										   "",
							dim, 11)
							.frame({.width = 308, .height = 16, .alignment = Alignment::leading})
							.clipped();
					}
					.buttonStyle(RowButton{});
				}
				if (layout.stash)
				{
					HStack({.spacing = 4})
					{
						if (can_locate)
						{
							search(marked ? "Hide marker" : "Locate", OfferAction::locate);
						}
						if (can_copy)
						{
							search("Copy item", OfferAction::copy_item);
							if (has_type)
							{
								search("Copy type", OfferAction::copy_type);
							}
							else
							{
								caption(type_known ? "Type unavailable" : "Looking up...", dim, 11)
									.width(can_locate ? 100 : 152);
							}
						}
					}
					.height(26);
				}
				if (layout.expanded)
				{
					HStack({.spacing = 4})
					{
						key(outgoing ? "Visit" : "Invite", outgoing ? OfferAction::visit : OfferAction::invite);
						key("Whisper", OfferAction::whisper).hoverSource(host().whisper, id, has_replies);
						key("Trade", OfferAction::request);
						key("Done", OfferAction::done);
						key("Dismiss", OfferAction::dismiss);
					}
					.height(29);
					rule(322);
				}
			}
			.frame({.width = 322, .height = layout.height()})
				.background(layout.expanded ? (selected_row ? Color{0xff181715} : Color{0xff121210}) : Color{});
		}
	};
} // namespace retinue::poe2::companion::views
