module;
#include <algorithm>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.companion.workspace;

namespace retinue::poe2::companion
{
	bool Library::valid() const
	{
		if (folders.size() > 1024 || entries.size() > 1024) return false;
		std::set<std::string_view> names;
		for (auto& name : folders)
			if (name.empty() || name.size() > 256 || name.contains('\0') || !names.emplace(name).second) return false;
		for (auto& [child, parent] : parents)
			if (!names.contains(child) || !names.contains(parent)) return false;
		for (auto& [folder, color] : colors)
			if (!names.contains(folder)) return false;
		for (auto& name : folders)
		{
			auto parent = parents.find(name);
			for (unsigned depth = 1; parent != parents.end(); parent = parents.find(parent->second))
				if (++depth > 64) return false;
		}
		return std::ranges::all_of(
			entries, [&](auto& row) { return row.folder.empty() || names.contains(row.folder); });
	}

	std::string Library::path(std::string const& folder) const
	{
		if (folder.empty()) return "Unfiled";
		auto label = folder;
		auto parent = parents.find(folder);
		for (unsigned depth = 1; parent != parents.end() && depth < 64; ++depth)
		{
			label = parent->second + " / " + label;
			parent = parents.find(parent->second);
		}
		return label;
	}

	void Library::change_folder(unsigned index, std::string replacement)
	{
		auto& old = folders[index];
		if (old == replacement) return;
		auto parent = parents.extract(old);
		auto color = colors.extract(old);
		// Deletion unfiles direct searches and promotes the children one level.
		for (auto& entry : entries)
			if (entry.folder == old) entry.folder = replacement;
		for (auto it = parents.begin(); it != parents.end();)
		{
			if (it->second == old)
			{
				if (!replacement.empty()) it->second = replacement;
				else if (parent) it->second = parent.mapped();
				else
				{
					it = parents.erase(it);
					continue;
				}
			}
			++it;
		}
		if (replacement.empty()) folders.erase(folders.begin() + index);
		else
		{
			old = std::move(replacement);
			if (parent) parents.emplace(old, std::move(parent.mapped()));
			if (color) colors.emplace(old, std::move(color.mapped()));
		}
	}

	Result<trade::Collection> Library::subtree(unsigned index) const
	{
		if (index >= folders.size() || !valid()) return fail(Errc::invalid, "Invalid folder");
		trade::Collection tree;
		std::optional<bool> exchange;
		// The wire format needs parent-before-child indices, not local IDs.
		auto append = [&](std::string const& name, std::optional<unsigned> parent)
		{
			auto color = colors.find(name);
			tree.push_back({name, color == colors.end() ? "" : color->second, parent, {}});
		};
		append(folders[index], {});
		unsigned children = 1, searches = 0;
		for (unsigned i = 0; i < tree.size(); ++i)
		{
			if (tree[i].draft) continue;
			for (auto& child : folders)
			{
				auto parent = parents.find(child);
				if (parent == parents.end() || parent->second != tree[i].name) continue;
				if (++children > 128) return fail(Errc::invalid, "Share up to 128 folders");
				append(child, i);
			}
			for (auto& row : entries)
			{
				if (row.folder != tree[i].name) continue;
				if (++searches > 128) return fail(Errc::invalid, "Share up to 128 saved searches");
				if (!row.draft || !row.draft->copied_item.empty())
					return fail(Errc::invalid, "Folder contains unsupported searches");
				bool currency = !row.draft->want.empty();
				if (exchange && *exchange != currency)
					return fail(Errc::invalid, "Share searches and exchanges separately");
				exchange = currency;
				tree.push_back({row.name, row.color, i, row.draft});
			}
		}
		return tree;
	}
} // namespace retinue::poe2::companion
