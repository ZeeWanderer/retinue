module;
#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:search_editor_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct SearchEditor : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& e = m.editor;
			auto& lib = m.files.market;
			bool removing = e.confirm == Confirmation::remove;
			bool replacing = m.replacing_search();
			auto* row = e.entry ? &lib.entries[*e.entry] : nullptr;
			return VStack({.spacing = 8})
			{
				HStack()
				{
					section("Search name", 284, pale);
					if (row && row->draft && row->draft->copied_item.empty())
					{
						Button("Share favorite", perform(&Model::share_search, *e.entry + 1))
							.buttonStyle(PanelButton{144});
					}
				}
				.frame({.width = 428, .alignment = Alignment::leading});
				input(save_name, 428, e.name, "Name");
				HStack()
				{
					section(lib.path(e.destination), 264, pale);
					Button("Change folder", perform(&Model::show_folders)).buttonStyle(PanelButton{164});
				};
				if (row)
				{
					HStack({.spacing = 8})
					{
						if (m.has_filters())
						{
							Button(replacing ? "Confirm replacing filters" : "Use current filters",
								perform(&Model::replace_search))
								.buttonStyle(PanelButton{280, replacing ? warning : ink});
						}
						else
						{
							Button("Open filters", perform(&Model::load_search, *e.entry, SearchMode::edit))
								.buttonStyle(PanelButton{280});
						}
						Button(removing ? "Confirm delete" : "Delete", perform(&Model::delete_search))
							.buttonStyle(PanelButton{140, removing ? warning : ink});
					};
				}
				HStack({.spacing = 8})
				{
					Button("Cancel", perform(&Model::back)).buttonStyle(PanelButton{210});
					Button("Save", perform(&Model::commit_search)).buttonStyle(PanelButton{210});
				};
			};
		}
	};
} // namespace retinue::poe2::companion::views
