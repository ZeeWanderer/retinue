module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	namespace
	{
		std::string trimmed(std::string value)
		{
			auto first = value.find_first_not_of(" \t\r\n");
			if (first == value.npos) return {};
			return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
		}
	} // namespace

	bool Model::has_filters() const
	{
		auto& source = library_source();
		auto& t = source.trade_view;
		auto& d = t.draft;
		if (source.invalid || t.picker == Picker::base) return false;
		if (!d.copied_item.empty()) return t.item && !t.choosing_variant();
		if (t.exchange && !t.item) return !d.have.empty() && !d.want.empty();
		return !d.base.empty() || !d.name.empty();
	}

	void Model::library_page(MarketPage page)
	{
		if (!library_visible())
		{
			if (item_menu()) dismiss_layer();
			library_owner_ = foreground;
			raise(Panel::library);
		}
		if (page == MarketPage::closed) std::erase(windows_, Panel::library);
		library_source().trade_view.cancel_transfer();
		market_page = page;
		if (page == MarketPage::saved || page == MarketPage::closed) editor = {};
		if (page == MarketPage::edit) editor.assigning = false;
		editor.committing.reset();
		editor.confirm = Confirmation::none;
		library_fields_.clear();
		status.clear();
		++generation;
		library_scroll.jump(0, 0);
	}

	void Model::dismiss_library()
	{
		if (library_visible()) library_page(MarketPage::closed);
	}

	void Model::back_to_library()
	{
		if (!library_source().trade_view.preview.empty()) return library_page(MarketPage::links);
		switch (market_page)
		{
		case MarketPage::folder_edit: return library_page(MarketPage::folders);
		case MarketPage::folders:
			if (editor.assigning) return library_page(MarketPage::edit);
			break;
		case MarketPage::saved: return dismiss_library();
		default: break;
		}
		library_page(MarketPage::saved);
	}

	void Model::store_library(Library next, std::optional<std::string> destination)
	{
		if (!next.valid())
		{
			status = "Invalid folder or library limit reached";
			return;
		}
		editor.committing.emplace(std::move(destination));
		pending_library = std::move(next);
		write(Document::market);
	}

	void Model::finish_library(bool saved)
	{
		// The editor owns the return path, not the write. Leaving the page drops
		// that path; a failed write keeps the fields and preview available for retry.
		auto commit = std::exchange(editor.committing, std::nullopt);
		if (saved && commit) select_folder(std::move(commit->destination));
	}

	void Model::save_item(bool replace)
	{
		auto& t = library_source().trade_view;
		auto& d = t.draft;
		std::string name = trimmed(text(save_name));
		if (name.empty() || name.size() > 256)
		{
			status = "Choose a name";
			return;
		}
		if ((!editor.entry || replace) && (!has_filters() || !service::search_document(d)))
		{
			status = "Choose valid filters";
			return;
		}
		auto next = files.market;
		auto destination = editor.destination;
		std::optional<SavedItem> identity;
		if (!d.copied_item.empty() && t.item)
			identity.emplace(t.item->base, t.item->category, t.item->instrument, t.profile);
		if (editor.entry)
		{
			if (*editor.entry >= next.entries.size()) return;
			auto& row = next.entries[*editor.entry];
			row.name = std::move(name);
			row.folder = destination;
			if (replace)
			{
				row.draft = d;
				row.item = std::move(identity);
				row.original.reset();
			}
		}
		else
		{
			next.entries.emplace_back(std::move(name), destination, "", d, std::nullopt, std::move(identity));
		}
		store_library(std::move(next), folder ? std::optional{destination} : std::nullopt);
	}

	void Model::accept_import()
	{
		auto& t = library_source().trade_view;
		if (t.preview.empty()) return;
		auto copy = files.market;
		std::vector<std::string> names;
		for (auto& entry : t.preview)
		{
			if (entry.parent && (*entry.parent >= names.size() || names[*entry.parent].empty()))
			{
				status = "Invalid parent folder";
				return;
			}
			auto parent = entry.parent ? names[*entry.parent] : folder.value_or("");
			if (entry.draft)
			{
				copy.entries.emplace_back(entry.name, parent, entry.color, entry.draft, std::nullopt);
				names.emplace_back();
			}
			else
			{
				auto name = entry.name;
				for (unsigned i = 2; std::ranges::find(copy.folders, name) != copy.folders.end(); ++i)
					name = std::format("{} ({})", entry.name, i);
				names.push_back(name);
				copy.folders.push_back(name);
				if (!parent.empty()) copy.parents[name] = std::move(parent);
				if (!entry.color.empty()) copy.colors[name] = entry.color;
			}
		}
		store_library(std::move(copy), names.front().empty() ? folder : std::optional{names.front()});
	}

	void Model::show_market()
	{
		if (top() == Panel::library) return dismiss_library();
		if (library_visible()) return activate(Panel::library);
		if (copying || editing || preset || preferences.reply_row) return;
		if (front().panel == Panel::evaluate || front().panel == Panel::inspect || front().panel == Panel::market)
			return saved_searches();
		open(settings_visible() ? Panel::library : Panel::market);
	}

	bool Model::can_edit(Confirmation request)
	{
		if (save || saving)
		{
			status = "Saving";
			return false;
		}
		bool confirmed = request == Confirmation::replace ? replacing_search() : request == editor.confirm;
		editor.confirm = Confirmation::none;
		if (request == Confirmation::none || confirmed) return true;
		if (request == Confirmation::replace) editor.replace_revision = library_source().trade_view.draft_revision;
		editor.confirm = request;
		return false;
	}

	void Model::saved_searches()
	{
		if (library_visible()) return activate(Panel::library);
		if (can_edit()) library_page(MarketPage::saved);
	}

	void Model::share_links()
	{
		if (can_edit()) library_page(MarketPage::links);
	}

	void Model::edit_search(unsigned n)
	{
		if (!can_edit() || n >= files.market.entries.size()) return;
		auto& row = files.market.entries[n];
		editor = {};
		editor.entry = n;
		editor.name = row.name;
		editor.destination = row.folder;
		library_page(MarketPage::edit);
	}

	void Model::save_search()
	{
		if (!trade_active() && top() != Panel::library) return;
		// A peer's Save must never commit or discard the open editor, even after a failed write.
		if (library_visible() && (market_page != MarketPage::saved || !library_source().trade_view.preview.empty()))
		{
			activate(Panel::library);
			status = "Finish the current Market action first";
			return;
		}
		if (!can_edit()) return;
		if (library_visible() && trade_active())
		{
			library_owner_ = foreground;
			activate(Panel::library);
		}
		if (!has_filters())
		{
			status = "Choose an item first";
			return;
		}
		auto& t = library_source().trade_view;
		auto& d = t.draft;
		editor = {};
		editor.name = !d.name.empty() ? d.name : !d.base.empty() ? d.base : !d.want.empty() ? d.want.front() : "";
		if (t.item) editor.name = t.item_name().empty() ? t.item->base : t.item_name();
		editor.destination = folder.value_or("");
		library_page(MarketPage::edit);
	}

	void Model::commit_search()
	{
		if (top() == Panel::library && market_page == MarketPage::edit && can_edit()) save_item(false);
	}

	void Model::replace_search()
	{
		if (!editor.entry || *editor.entry >= files.market.entries.size()) return;
		if (can_edit(Confirmation::replace)) save_item(true);
	}

	void Model::delete_search()
	{
		if (!editor.entry || *editor.entry >= files.market.entries.size() || !can_edit(Confirmation::remove)) return;
		auto next = files.market;
		next.entries.erase(next.entries.begin() + *editor.entry);
		store_library(std::move(next), folder);
	}

	void Model::load_search(unsigned n, SearchMode mode)
	{
		if (!can_edit() || n >= files.market.entries.size()) return;
		auto& entry = files.market.entries[n];
		if (!entry.draft)
		{
			status = "These saved criteria cannot be represented";
			return;
		}
		if (mode == SearchMode::live && entry.exchange()) return;
		auto now = Clock::now();
		auto& origin = library_source().trade_view;
		if (mode != SearchMode::edit && budget->retry_at() > now)
		{
			status = "Search on cooldown";
			return;
		}
		auto league = origin.draft.league.empty() ? files.settings.league : origin.draft.league;
		show(Panel::market);
		market.trade_view.restore(entry, std::move(league), files.settings, mode, now);
	}

	void Model::show_folders()
	{
		if (!can_edit()) return;
		editor.assigning = market_page == MarketPage::edit;
		if (editor.assigning && library_fields_.contains(save_name)) editor.name = text(save_name);
		library_page(MarketPage::folders);
	}

	void Model::select_folder(std::optional<std::string> chosen)
	{
		if (editor.assigning)
		{
			editor.destination = chosen.value_or("");
			library_page(MarketPage::edit);
		}
		else
		{
			folder = std::move(chosen);
			library_page(MarketPage::saved);
		}
	}

	void Model::choose_folder(unsigned n)
	{
		if (!can_edit()) return;
		if (!n && !editor.assigning) select_folder({});
		else if (n && n <= files.market.folders.size()) select_folder(files.market.folders[n - 1]);
	}

	void Model::unfiled()
	{
		if (can_edit()) select_folder(std::string{});
	}

	void Model::edit_folder(unsigned n)
	{
		if (!can_edit() || (n && (n > files.market.folders.size() || editor.assigning))) return;
		editor.folder = n ? std::optional<unsigned>{n - 1} : std::nullopt;
		library_page(MarketPage::folder_edit);
	}

	void Model::save_folder()
	{
		if (!can_edit()) return;
		auto& lib = files.market;
		auto name = trimmed(text(folder_name));
		auto found = std::ranges::find(lib.folders, name);
		if (name.empty() || name.size() > 256 ||
			(found != lib.folders.end() && editor.folder != unsigned(found - lib.folders.begin())))
		{
			status = "Choose a unique folder name";
			return;
		}
		auto next = lib;
		if (editor.folder) next.change_folder(*editor.folder, name);
		else
		{
			next.folders.push_back(name);
			if (folder && !folder->empty()) next.parents[name] = *folder;
		}
		store_library(std::move(next), std::move(name));
	}

	void Model::delete_folder()
	{
		if (!editor.folder || !can_edit(Confirmation::remove_folder)) return;
		auto next = files.market;
		next.change_folder(*editor.folder, {});
		store_library(std::move(next), std::string{});
	}

	void Model::share_folder()
	{
		if (!can_edit() || !editor.folder) return;
		auto tree = files.market.subtree(*editor.folder);
		if (!tree)
		{
			status = tree.error().operation;
			return;
		}
		library_source().trade_view.share(std::move(*tree));
	}

	void Model::share_search(unsigned n)
	{
		if (!can_edit()) return;
		if (!n)
		{
			if (!library_source().trade_view.draft.copied_item.empty())
			{
				status = "Only Market filters can be shared";
				return;
			}
			library_source().trade_view.url();
		}
		else if (n <= files.market.entries.size())
		{
			auto& entry = files.market.entries[n - 1];
			if (!entry.draft || !entry.draft->copied_item.empty())
			{
				status = "Only Market filters can be shared";
				return;
			}
			library_source().trade_view.share({{entry.name, entry.color, {}, entry.draft}});
		}
	}

	void Model::import_search()
	{
		if (!can_edit()) return;
		if (auto code = trimmed(text(import_text)); !code.empty())
		{
			library_source().trade_view.receive(std::move(code));
		}
	}

	void Model::accept_search()
	{
		if (can_edit()) accept_import();
	}

	void Model::cycle_alerts()
	{
		if (!can_edit()) return;
		auto next = files.settings;
		auto& mode = next.alerts;
		mode = mode == "off" ? "silent" : mode == "silent" ? "sound" : "off";
		store_settings(std::move(next));
	}

	void Model::copy_preset(unsigned n)
	{
		if (n >= files.settings.presets.size()) return;
		auto& preset = files.settings.presets[n];
		copy = preset.value;
		feedback.emplace("Copied: " + preset.name, Clock::now() + std::chrono::seconds(2));
	}

	void Model::set_language(unsigned n)
	{
		if (!can_edit() || n >= languages.size()) return;
		auto next = files.settings;
		next.language = languages[n];
		settings_screen(SettingsPage::main);
		store_settings(std::move(next));
	}
} // namespace retinue::poe2::companion
