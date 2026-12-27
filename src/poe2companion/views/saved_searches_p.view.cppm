module;
#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:saved_searches_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :folder_picker_p;
import :search_editor_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct SavedSearches : View
	{
		static std::string summary(Saved const& entry, bool all)
		{
			auto line = all && !entry.folder.empty() ? entry.folder + " / " : std::string{};
			if (!entry.draft) return line + "Unavailable criteria";
			auto& d = *entry.draft;
			line += entry.item       ? entry.item->base :
			        entry.exchange() ? "Exchange" :
			        !d.base.empty()  ? d.base :
			        !d.name.empty()  ? d.name :
			                           "Item";
			std::size_t count{};
			for (auto& g : d.groups) count += g.filters.size();
			if (count) line += std::format(" / {} filter{}", count, count == 1 ? "" : "s");
			return line;
		}

		static auto row(Saved const& entry, unsigned i, bool all)
		{
			bool live = entry.draft && !entry.exchange();
			auto width = live ? 218 : 268;
			return VStack({.spacing = 3})
			{
				rule(428);
				HStack({.spacing = 6})
				{
					Rectangle{}.fill(marker(entry.color)).frame({.width = 3, .height = 34});
					Button(perform(&Model::load_search, i, SearchMode::edit))
					{
						VStack({.alignment = HorizontalAlignment::leading})
						{
							caption(entry.name, ink, 13)
								.frame({.width = width, .height = 20, .alignment = Alignment::leading})
								.clipped();
							caption(summary(entry, all), dim, 11)
								.frame({.width = width, .height = 18, .alignment = Alignment::leading})
								.clipped();
						};
					}
					.buttonStyle(RowButton{});
					Button("Edit", perform(&Model::edit_search, i)).buttonStyle(PanelButton{live ? 60 : 66});
					Button("Run", perform(&Model::load_search, i, SearchMode::run))
						.buttonStyle(PanelButton{live ? 60 : 72});
					if (live)
					{
						Button("Live", perform(&Model::load_search, i, SearchMode::live)).buttonStyle(PanelButton{62});
					}
				};
			};
		}

		static auto library(Model const& m)
		{
			auto& lib = m.files.market;
			auto current = m.has_filters();
			auto matches = [&](Saved const& entry)
			{
				return !m.folder || *m.folder == entry.folder;
			};
			return VStack({.spacing = 6})
			{
				HStack({.spacing = 6})
				{
					Button("Folders", perform(&Model::show_folders)).buttonStyle(PanelButton{current ? 76 : 128});
					Button("New search", perform(&Model::new_search)).buttonStyle(PanelButton{current ? 96 : 144});
					Button("Exchange", perform(&Model::toggle_exchange)).buttonStyle(PanelButton{current ? 94 : 144});
					if (current)
					{
						Button("Save current filters", perform(&Model::save_search)).buttonStyle(PanelButton{144});
					}
				};
				HStack({.spacing = 6})
				{
					section(m.folder ? lib.path(*m.folder) : "All searches", 166, pale);
					Button("Alerts: " + m.files.settings.alerts, perform(&Model::cycle_alerts))
						.buttonStyle(PanelButton{110});
					Button("Links / import", perform(&Model::share_links)).buttonStyle(PanelButton{140});
				};
				if (std::ranges::none_of(lib.entries, matches))
				{
					caption("No saved searches").height(36);
				}
				rows(lib.entries,
					[&](auto& entry, unsigned i)
					{
						return Group()
						{
							if (matches(entry))
							{
								row(entry, i, !m.folder);
							}
						};
					});
			};
		}

		static auto links(Model const& m)
		{
			auto& t = m.library_source().trade_view;
			auto& share = t.preview;
			bool shareable = m.has_filters() && t.draft.copied_item.empty();
			auto count = std::ranges::count_if(share, [](auto& entry) { return !entry.draft; });
			return VStack({.spacing = 8})
			{
				if (!share.empty())
				{
					section(share.front().name, 428, pale, 15);
					section(std::format("Folders: {}     Favorites: {}", count, share.size() - count), 428);
					section("Destination: " + (m.folder && !m.folder->empty() ?
													  m.files.market.path(*m.folder) :
													  std::string(count ? "Top level" : "Unfiled")),
						428, dim);
					Button("Import", perform(&Model::accept_search)).buttonStyle(PanelButton{428});
				}
				else
				{
					section("Trade URL or Market share code", 428, pale);
					input(import_text, 428, {}, "Paste a link or favorite code");
					if (t.busy(Interest::share) || t.busy(Interest::link))
					{
						caption("Checking filters...").height(24);
					}
					else
					{
						HStack({.spacing = 8})
						{
							Button("Load filters", perform(&Model::import_search))
								.buttonStyle(PanelButton{shareable ? 210 : 428});
							if (shareable)
							{
								Button("Create link", perform(&Model::share_search, 0)).buttonStyle(PanelButton{210});
							}
						};
					}
					section("Load into " + (t.draft.league.empty() ? "current league" : t.draft.league), 428, dim);
				}
				Button("Back", perform(&Model::back)).buttonStyle(PanelButton{428});
			};
		}

		auto body() const
		{
			auto& m = host().model();
			return Group()
			{
				if (!m.library_source().trade_view.preview.empty() || m.market_page == MarketPage::links)
				{
					links(m);
				}
				else if (m.market_page == MarketPage::saved)
				{
					library(m);
				}
				else if (m.market_page == MarketPage::folders || m.market_page == MarketPage::folder_edit)
				{
					FolderPicker{};
				}
				else if (m.market_page == MarketPage::edit)
				{
					SearchEditor{};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
