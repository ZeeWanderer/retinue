module;
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:replies_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :entry_order_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ReplyEditor : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto group = m.preferences.reply;
			auto& entries = m.files.settings.replies.entries(group);
			return VStack({.spacing = 6})
			{
				caption("Trade replies", pale, 17, 1).height(30);
				if (m.preferences.reply_row)
				{
					auto i = *m.preferences.reply_row;
					bool existing = i < entries.size();
					auto draft = host().field(reply_text, existing ? entries[i] : "");
					auto* example = m.reply_example(group, i);
					auto preview = example ? "@" + example->player + " " + m.expand_reply(*example, draft()) : draft();
					caption(group == ReplyGroup::quick    ? quick_labels[i] :
							group == ReplyGroup::incoming ? "Incoming reply" :
															"Outgoing reply",
						gold);
					input(draft, 390, "Message");
					caption("{trader}   {itemname}   {price}   {area}   {player}").height(24);
					caption(example ? "Preview" : "Message", pale);
					caption(preview, ink, 13).multiline().width(374).padding(8).background(stone);
					EntryMoves{.list = EntryList::replies};
					HStack({.spacing = 6})
					{
						Button("Cancel", perform(&Model::save_reply, ReplyChange::cancel))
							.buttonStyle(PanelButton{126});
						if (group == ReplyGroup::quick)
						{
							Button("Restore", perform(&Model::save_reply, ReplyChange::restore))
								.buttonStyle(PanelButton{126});
						}
						else if (existing)
						{
							Button(m.preferences.confirm_remove ? "Confirm delete" : "Delete",
								perform(&Model::save_reply, ReplyChange::remove))
								.buttonStyle(PanelButton{126, warning});
						}
						Button(m.preferences.committing ? "Saving..." : "Save",
							perform(&Model::save_reply, ReplyChange::save))
							.buttonStyle(PanelButton{126, selected});
					};
				}
				else
				{
					HStack({.spacing = 6})
					{
						ui::Picker(host().model.project<&Model::preferences, &PreferenceEditor::reply>(),
							selectPreference(&Model::select_replies))
						{
							Text("Quick").tag(ReplyGroup::quick);
							Text("Incoming").tag(ReplyGroup::incoming);
							Text("Outgoing").tag(ReplyGroup::outgoing);
						}
						.pickerStyle(PanelTab{126});
					};
					rows(entries,
						[&](auto& text, unsigned i)
						{
							return Button(perform(&Model::edit_reply, group, i))
							{
								HStack()
								{
									if (group == ReplyGroup::quick)
									{
										section(quick_labels[i], 82, gold);
									}
									section(text, group == ReplyGroup::quick ? 298 : 380, ink);
								}
								.padding(5);
							}
							.buttonStyle(RowButton{{0xff1d1b16}}).id(unsigned(group));
						});
					if (group != ReplyGroup::quick && entries.size() < 8)
					{
						Button("Add reply", perform(&Model::edit_reply, group, unsigned(entries.size())))
							.buttonStyle(PanelButton{390});
					}
					Button("Back", perform(&Model::settings_screen, SettingsPage::offers))
						.buttonStyle(PanelButton{126});
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
