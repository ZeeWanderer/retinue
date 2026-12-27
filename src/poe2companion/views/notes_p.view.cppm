module;
#include <cstdint>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:notes_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :entry_order_p;
import :note_content_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Notes : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& entries = m.files.notes;
			auto& error = m.files.issues[unsigned(Document::notes)];
			return Group()
			{
				if (!error.empty())
				{
					section(error, 512, warning);
				}
				else if (m.editing)
				{
					auto& note = *m.editing;
					auto page = m.content.page;
					VStack({.spacing = 8})
					{
						if (page == NotePage::edit)
						{
							HStack({.spacing = 8})
							{
								input(note_title, 302, note.title, "Title")
									.focused(m.utility_focus, note_title)
									.onSubmit([focus = m.utility_focus] { focus.set(note_icon); });
								input(note_icon, 64, note.icon, "Icon")
									.focused(m.utility_focus, note_icon)
									.onSubmit([focus = m.utility_focus] { focus.set(note_text); });
								Button(note.image ? "Image" : "Markdown", perform(&Model::update_note, NoteEdit::kind))
									.buttonStyle(PanelButton{130});
							};
							if (note.image)
							{
								section("Local image", 508, pale);
								input(note_text, 512, document(note), "Absolute file path")
									.focused(m.utility_focus, note_text);
							}
							else
							{
								VStack({.spacing = 4})
								{
									section("Markdown", 508, pale);
									TextEditor(host().field(note_text, document(note)), {13, ink, 3})
										.focused(m.utility_focus, note_text)
										.frame({.width = 500, .height = 266})
										.padding(6)
										.background({0xff171512});
								};
							}
						}
						else
						{
							NoteContentView{};
						}
						if (m.pending_notes)
						{
							caption("Saving...").height(24);
						}
						else
						{
							if (page == NotePage::read)
							{
								EntryMoves{.list = EntryList::notes};
							}
							HStack({.spacing = 8})
							{
								Button(page == NotePage::read    ? "All notes" :
									   page == NotePage::preview ? "Back" :
																   "Cancel",
									perform(&Model::back_note))
									.buttonStyle(PanelButton{144});
								Spacer();
								if (page == NotePage::edit)
								{
									Button("Preview", perform(&Model::update_note, NoteEdit::preview))
										.buttonStyle(PanelButton{144});
								}
								else if (page == NotePage::read)
								{
									Button("Edit", perform(&Model::update_note, NoteEdit::edit))
										.buttonStyle(PanelButton{144});
								}
								Spacer();
								if (page == NotePage::read)
								{
									Button(m.confirm ? "Confirm delete" : "Delete",
										perform(&Model::update_note, NoteEdit::remove))
										.buttonStyle(PanelButton{144, warning});
								}
								else
								{
									Button("Save", perform(&Model::update_note, NoteEdit::save))
										.buttonStyle(PanelButton{144});
								}
							}
							.width(512);
						}
					}
					.disabled(m.pending_notes.has_value());
				}
				else
				{
					auto& s = m.files.settings;
					VStack({.spacing = 4})
					{
						HStack()
						{
							Button(
								key_name(s.keys[unsigned(Shortcut::notes)]) + (s.wheel ? " wheel: on" : " wheel: off"),
								perform(&Model::toggle_setting, Setting::note_wheel))
								.buttonStyle(PanelButton{270});
							Spacer();
							Button("Add note", perform(&Model::edit_note, 0)).buttonStyle(PanelButton{138});
						}
						.width(512);
						rows(entries,
							[&](auto& note, unsigned i)
							{
								return Button(perform(&Model::read_note, i))
								{
									HStack()
									{
										caption(note.icon, pale, 13).frame({.width = 48, .height = 26}).clipped();
										section(note.title, 370, ink, 14);
										section(note.image ? "Image" : "Markdown", 94, dim);
									};
								}
								.buttonStyle(RowButton{});
							});
						caption(std::format("{} note{}", entries.size(), entries.size() == 1 ? "" : "s")).height(48);
					};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
