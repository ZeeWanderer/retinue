module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wf.overlay;
import retinue.launch;

namespace retinue::wf
{
	Result<Assets> open_art(std::filesystem::path root)
	{
		if (root.empty())
		{
			auto const& executable = session::installed_executable();
			if (!executable) return std::unexpected(executable.error());
			root = std::filesystem::path(*executable).parent_path().parent_path() / "share/retinue";
		}
		auto assets = std::make_shared<Art>();
		assets->root = root / "warframe";
		auto fonts = std::make_shared<std::vector<std::vector<paint::Face>>>();
		for (auto name : {"Roboto-Regular.ttf", "Roboto-Medium.ttf"})
		{
			auto face = paint::Face::open((root / "fonts" / name).c_str());
			if (!face) return std::unexpected(face.error());
			fonts->push_back({std::move(*face)});
		}
		assets->fonts = std::move(fonts);
		static constexpr std::array names{
			"platinum", "ducats", "trace", "vaulted", "close", "owned", "mastered", "helminth"};
		static_assert(names.size() == std::size_t(Icon::subsumed) + 1);
		auto icons = session::load_icons(root, "warframe/icons.txt");
		if (!icons) return std::unexpected(icons.error());
		for (auto name : names)
		{
			auto icon = icons->find(name);
			if (icon == icons->end()) return fail(Errc::io, "missing overlay icon");
			assets->icons.push_back(std::move(icon->second));
		}
		return assets;
	}

	Panel project(Recommendations const& data)
	{
		auto panel = std::make_shared<RelicPanel>();
		panel->kind = RelicPanel::Kind::suggestions;
		panel->traces = std::to_string(data.traces);
		auto items = std::make_shared<std::vector<Suggestion>>();
		for (auto const& row : data.items)
		{
			items->push_back({std::hash<std::string>{}(row.name), row.name, std::format("{}x", row.owned),
				row.platinum ? std::to_string(*row.platinum) : "--", row.ducats ? std::to_string(*row.ducats) : "--",
				row.vaulted, false});
		}
		panel->suggestions = std::move(items);
		return panel;
	}

	std::vector<session::PictureRequest> artwork(Panel const& panel, Relics const& relics)
	{
		std::vector<session::PictureRequest> result;
		if (!panel) return result;
		for (auto const& reward : panel->rewards)
		{
			for (auto const& part : reward.parts)
			{
				auto location = relics.art().find(part.source);
				if (location == relics.art().end()) continue;
				auto& file = location->second;
				if (!file.digest.empty())
					result.push_back({file.digest, file.path, file.size, part.picture, 0,
						service::ReadImage{service::ImageSource::wf_market, part.source}});
			}
		}
		return result;
	}

	Panel project(std::span<RewardSlot const> slots, RewardContext const* context)
	{
		auto panel = std::make_shared<RelicPanel>();
		if (slots.empty()) return panel;
		panel->kind = RelicPanel::Kind::rewards;
		if (context && context->platinum) panel->platinum = std::to_string(*context->platinum);
		if (context && context->ducats) panel->ducats = std::to_string(*context->ducats);
		unsigned highest{};
		for (auto& slot : slots)
		{
			auto& card = panel->rewards.emplace_back();
			card.name = slot.label;
			card.ducats = slot.ducats;
			if (slot.forma)
			{
				card.platinum = 2;
				card.ducats = 0;
				card.crafted = true;
				if (context && context->forma_blueprints) card.stock = std::format("{}/1", *context->forma_blueprints);
				continue;
			}
			if (!context || slot.slug.empty()) continue;
			for (auto& row : context->items)
			{
				if (row.slug != slot.slug) continue;
				if (!row.name.empty()) card.name = row.name;
				if (row.part) card.platinum = row.part->platinum;
				if (row.set_price) card.set_price = row.set_price->platinum;
				card.crafted = row.crafted;
				card.vaulted = row.vaulted;
				for (auto& part : row.components)
				{
					bool current = part.slug == slot.slug;
					if (current) card.stock = std::format("{}/{}", part.owned, part.required);
					card.parts.push_back({part.name, part.owned, part.required, current, part.image});
				}
				break;
			}
		}
		for (auto& card : panel->rewards) highest = std::max(highest, card.platinum.value_or(0));
		for (auto& card : panel->rewards) card.best = highest && card.platinum == highest;
		return panel;
	}

	Panel project(Relics const& data)
	{
		if (data.awaiting_labels()) return std::make_shared<RelicPanel>();
		if (data.error())
		{
			if (!data.opening() || data.opening()->type != warframe::Signal::rewards) return {};
			auto panel = std::make_shared<RelicPanel>();
			panel->kind = RelicPanel::Kind::message;
			panel->message = data.error()->operation;
			return panel;
		}
		if (auto* rows = data.suggestions()) return project(*rows);
		if (!data.slots().empty()) return project(data.slots(), data.context());
		return {};
	}
} // namespace retinue::wf
