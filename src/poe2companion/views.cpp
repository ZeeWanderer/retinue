module;
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay;
import retinue.launch;
import :form_p;
import :root_p;

namespace retinue::poe2::companion
{
	Result<Assets> open_art(std::filesystem::path root)
	{
		if (root.empty())
		{
			auto const& executable = session::installed_executable();
			if (!executable) return std::unexpected(executable.error());
			root = std::filesystem::path(*executable).parent_path().parent_path() / "share/retinue/poe2";
		}
		auto art = std::make_shared<Artwork>();
		auto fonts = std::make_shared<std::vector<std::vector<paint::Face>>>();
		for (auto name : {"Lato-Semibold.ttf", "Fontin-SmallCaps.ttf", "Lato-Bold.ttf", "Lato-Regular.ttf"})
		{
			auto face = paint::Face::open((root / name).c_str());
			if (!face) return std::unexpected(face.error());
			fonts->push_back({std::move(*face)});
		}
		art->fonts = std::move(fonts);
		auto icons = session::load_icons(root.parent_path(), "poe2/frames/icons.txt");
		if (!icons) return std::unexpected(icons.error());
		art->frames = std::move(*icons);
		return art;
	}

	ui::ViewTree overlay(Panels& owner, Assets assets, int width, int height, bool returning_hud)
	{
		return views::Root{.width = double(width), .height = double(height), .returning_hud = returning_hud}
		    .environment<ui::FontFamilies>(assets->fonts)
		    .environment<views::Art>(std::move(assets))
		    .environment<views::Host>(&owner)
		    .mount();
	}
} // namespace retinue::poe2::companion
