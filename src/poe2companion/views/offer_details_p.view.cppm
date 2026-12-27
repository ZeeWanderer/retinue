module;
#include <algorithm>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:offer_details_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct OfferDetails : View
	{
		unsigned offer_id;
		auto body() const
		{
			auto id = offer_id;
			auto& m = host().model();
			auto row = std::ranges::find(m.offers, id, &InboxEntry::id);
			auto cmd = [&](std::string text, OfferAction action)
			{
				return Button(std::move(text), perform(&Model::respond, action, id)).buttonStyle(PanelButton{95});
			};
			auto field = [](std::string title, std::string text)
			{
				return HStack()
				{
					section(std::move(title), 78);
					section(std::move(text), 299, ink);
				};
			};
			return Group()
			{
				if (row != m.offers.end())
				{
					auto& o = row->offer;
					auto outgoing = row->outgoing();
					auto group = outgoing ? ReplyGroup::outgoing : ReplyGroup::incoming;
					VStack({.spacing = 4})
					{
						HStack()
						{
							caption((outgoing ? "To " : "From ") + o.player + (o.here ? " - Here" : ""),
								o.here ? selected : pale, 14)
								.frame({.width = 231, .height = 24})
								.clipped();
							Button("Older", perform(&Model::shortcut, Shortcut::previous)).buttonStyle(PanelButton{78});
							Button("Newer", perform(&Model::shortcut, Shortcut::next)).buttonStyle(PanelButton{78});
						};
						field("Item", o.item);
						field("Price", o.price.empty() ? "N/A" : o.price);
						field("League", o.league);
						if (!o.tab.empty())
						{
							field("Stash", std::format("{}   Column {} / Row {}", o.tab, o.column, o.row));
						}
						HStack({.spacing = 3})
						{
							if (outgoing)
							{
								cmd("Visit", OfferAction::visit);
							}
							else
							{
								cmd("Invite", OfferAction::invite);
							}
							cmd("Trade", OfferAction::request);
							cmd("Whisper", OfferAction::whisper);
							cmd("Whois", OfferAction::who);
						};
						HStack({.spacing = 3})
						{
							if (outgoing)
							{
								cmd("Resend", OfferAction::resend);
								cmd("Ignore", OfferAction::ignore);
							}
							else
							{
								cmd("Wait", OfferAction::wait);
								cmd("Interested?", OfferAction::interested);
								cmd("Sold", OfferAction::sold);
							}
							cmd("Thanks", OfferAction::thanks);
						};
						rows(m.files.settings.replies.entries(group),
							[&](auto& text, unsigned i)
							{
								return Button(text, perform(&Model::send_reply, id, group, i))
								    .buttonStyle(PanelButton{390});
							});
						HStack({.spacing = 3})
						{
							section("Copies to clipboard", 193, dim);
							cmd("Mark done", OfferAction::done);
							cmd("Dismiss", OfferAction::dismiss);
						};
					};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
