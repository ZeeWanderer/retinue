module;
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:member_p;
import :model;
import :style_p;
import :upgrade_slot_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct NoteLink
	{
		std::string title, url;
	};

	inline std::optional<std::string> note_destination(std::string_view target)
	{
		constexpr std::string_view site = "https://overframe.gg";
		constexpr std::string_view punctuation = "-._~!$&'()*+,;=:@/?#";
		if (target.starts_with(site)) target.remove_prefix(site.size());
		if (!target.starts_with('/') || target.starts_with("//") || std::ranges::count(target, '#') > 1) return {};

		for (std::size_t i = 0; i < target.size(); ++i)
		{
			unsigned char c = target[i];
			if ((c < 128 && std::isalnum(c)) || punctuation.contains(target[i])) continue;
			if (c != '%' || target.size() - i < 3) return {};
			auto end = target.data() + i + 3;
			auto result = std::from_chars(end - 2, end, c, 16);
			if (result.ec != std::errc{} || result.ptr != end) return {};
			if (c < 32 || c == 127 || c == '\\' || (i == 1 && c == '/')) return {};
			i += 2;
		}
		return std::format("{}{}", site, target);
	}

	// Keep the source intact. Only explicit Markdown links and URI autolinks offer actions.
	inline std::vector<NoteLink> note_links(std::string_view source)
	{
		std::vector<NoteLink> links;
		std::set<std::string> seen;
		std::size_t code = 0;
		for (std::size_t i = 0; i < source.size(); ++i)
		{
			if (source[i] == '`')
			{
				auto start = i;
				while (i + 1 < source.size() && source[i + 1] == '`') ++i;
				auto ticks = i - start + 1;
				if (!code) code = ticks;
				else if (code == ticks) code = 0;
				continue;
			}
			if (code) continue;
			if (source[i] == '\\')
			{
				++i;
				continue;
			}
			std::string_view title, target;
			if (source[i] == '[')
			{
				auto close = source.find_first_of("[]<`\r\n", i + 1);
				if (close == source.npos || !source.substr(close).starts_with("](")) continue;
				auto end = source.find_first_of("()[\r\n", close + 2);
				if (end == source.npos || source[end] != ')') continue;
				bool image = i && source[i - 1] == '!';
				title = source.substr(i + 1, close - i - 1);
				target = source.substr(close + 2, end - close - 2);
				i = end;
				if (image) continue;
			}
			else if (source.substr(i).starts_with("<https://"))
			{
				auto end = source.find_first_of("<>[\r\n", i + 1);
				if (end == source.npos || source[end] != '>') continue;
				title = target = source.substr(i + 1, end - i - 1);
				i = end;
			}
			else continue;
			auto url = note_destination(target);
			if (url && seen.insert(*url).second)
				links.push_back({std::string(title.empty() ? target : title), std::move(*url)});
		}
		return links;
	}

	inline std::string upgrade_name(std::string const& path)
	{
		auto leaf = path.substr(path.find_last_of('/') + 1);
		if (leaf.starts_with("ArchonCrystalUpgrade")) leaf.erase(0, std::string_view("ArchonCrystalUpgrade").size());
		std::string text;
		for (unsigned char c : leaf)
		{
			if (std::isupper(c) && !text.empty() && std::islower(static_cast<unsigned char>(text.back()))) text += ' ';
			text += c == '_' ? ' ' : char(c);
		}
		return text;
	}

	struct Member : View
	{
		SavedMember entry;
		std::vector<service::GearDetail::Slot> slots;
		double width;
		std::shared_ptr<service::FormaPlan const> plan{};
		bool titled = true;

		auto body() const
		{
			auto links = note_links(entry.notes);
			auto regions = slot_regions(entry, slots, plan.get());
			auto columns = std::clamp(unsigned(width / 142.), 2u, 4u);
			auto cell_width = std::min(204., (width - 8. * (columns - 1)) / columns);
			return VStack({.spacing = 9})
			{
				if (titled)
				{
					label(entry.name.empty() ? entry.id : entry.name, 17, gold).multiline().width(width);
				}
				if (!titled && !entry.author.empty())
				{
					label("By " + entry.author, 14, muted).width(width);
				}
				if (regions.empty())
				{
					label("No recorded mods", 14, muted);
				}
				ForEach(
					regions, [](auto& section) { return std::hash<std::string>{}(section.title); },
					[width = width, cell_width](SlotRegion const& section)
					{
						return VStack({.spacing = 6})
						{
							label(section.title, 15, muted).frame({.width = width, .alignment = Alignment::leading});
							HFlow({.spacing = 8, .lineSpacing = 8})
							{
								ForEach(
									std::views::iota(0u, unsigned(section.cells.size())), [](auto i) { return i; },
									[&section, cell_width](unsigned i)
									{
										auto& cell = section.cells[i];
										return UpgradeSlot{.mod = app()->planner.decorate(cell.mod),
											.polarity = cell.polarity,
											.role = cell.role,
											.width = cell_width,
											.locked = cell.locked};
									});
							}
							.width(width);
						};
					});
				if (!entry.shards.empty())
				{
					label("Archon shards", 15, muted).frame({.width = width, .alignment = Alignment::leading});
					HFlow({.spacing = 6, .lineSpacing = 6})
					{
						ForEach(
							std::views::iota(0u, unsigned(entry.shards.size())), [](auto i) { return i; },
							[this](unsigned i)
							{
								auto& path = entry.shards[i];
								auto span = std::min(150., (width - 6 * 4) / 5);
								return VStack({.spacing = 4})
								{
									label(std::format("Shard {}", i + 1), 13, muted);
									label(path.empty() ? "Empty" : upgrade_name(path), 13, path.empty() ? muted : ink)
										.multiline()
										.width(span - 8);
								}
								.padding(4).background(tile, {.cornerRadius = 6}).help(path);
							});
					}
					.width(width);
				}
				ForEach(
					std::views::iota(0u, unsigned(entry.abilities.size())), [](auto i) { return i; },
					[this](unsigned i)
					{
						auto& path = entry.abilities[i];
						return label("Ability override: " + upgrade_name(path), 14).multiline().width(width).help(path);
					});
				if (!entry.notes.empty())
				{
					label("Build notes", 16, muted);
					label(entry.notes, 14)
						.multiline()
						.frame({.width = width, .alignment = Alignment::leading})
						.inspectionID<"build.notes">();
					if (!links.empty())
					{
						HFlow({.spacing = 6, .lineSpacing = 6})
						{
							ForEach(
								links, [](auto const& link) { return std::hash<std::string>{}(link.url); },
								[w = app()](NoteLink const& link)
								{
									return Button([w, url = link.url] { w->website = url; })
									{
										label("Overframe: " + link.title, 14, gold).padding(6);
									}
									.buttonStyle(Tint{tile}).help(link.url).inspectionID<"build.note.link">();
								});
						}
						.frame({.width = width, .alignment = Alignment::leading});
					}
				}
			};
		}
	};
} // namespace retinue::wfgui::views
