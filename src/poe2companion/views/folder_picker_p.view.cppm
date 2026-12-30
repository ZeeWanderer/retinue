module;
#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:folder_picker_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct FolderPicker : View
	{
		static auto row(Library const& lib, std::string const& name, unsigned i, bool assigning)
		{
			auto tag = lib.colors.find(name);
			auto color = tag == lib.colors.end() ? Color{} : marker(tag->second);
			return HStack({.spacing = 8})
			{
				ZStack(Alignment::leading)
				{
					Button(lib.path(name), perform(&Model::choose_folder, i + 1))
						.buttonStyle(PanelButton{assigning ? 428 : 340});
					Rectangle{}.fill(color).frame({.width = 3, .height = 24}).allowsHitTesting(false);
				};
				if (!assigning)
				{
					Button("Edit", perform(&Model::edit_folder, i + 1)).buttonStyle(PanelButton{80});
				}
			};
		}

		auto body() const
		{
			auto& m = host().model();
			auto& lib = m.files.market;
			auto& e = m.editor;
			bool removing = e.confirm == Confirmation::remove_folder;
			VStack({.spacing = 8})
			{
				if (m.market_page == MarketPage::folder_edit)
				{
					HStack()
					{
						section("Folder name", 284, pale);
						if (e.folder)
						{
							Button("Share folder", perform(&Model::share_folder)).buttonStyle(PanelButton{144});
						}
					}
					.frame({.width = 428, .alignment = Alignment::leading});
					input(folder_name, 428, e.folder ? lib.folders[*e.folder] : "", "Name");
					if (e.folder)
					{
						Button(removing ? "Confirm removal (keep searches in Unfiled)" : "Remove folder",
							perform(&Model::delete_folder))
							.buttonStyle(PanelButton{428, removing ? warning : ink});
					}
					HStack({.spacing = 8})
					{
						Button("Cancel", perform(&Model::back)).buttonStyle(PanelButton{210});
						Button(e.folder ? "Save" : "Create folder", perform(&Model::save_folder))
							.buttonStyle(PanelButton{210});
					};
				}
				else
				{
					HStack()
					{
						Button("Back", perform(&Model::back)).buttonStyle(PanelButton{138});
						Spacer();
						Button("New folder", perform(&Model::edit_folder, 0)).buttonStyle(PanelButton{156});
					}
					.width(428);
					HStack({.spacing = 8})
					{
						if (!e.assigning)
						{
							Button("All searches", perform(&Model::choose_folder, 0)).buttonStyle(PanelButton{210});
						}
						Button("Unfiled", perform(&Model::unfiled)).buttonStyle(PanelButton{e.assigning ? 428 : 210});
					};
					ForEach(lib.folders, \.self)
					{
						name, i in
						row(lib, name, i, e.assigning);
					};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
